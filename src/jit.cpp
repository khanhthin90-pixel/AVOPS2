// EE recompiler: straight-line blocks of R5900 code in main RAM are turned into x64 code.
// Kept deliberately simple so that it behaves like the interpreter:
//  - guest registers stay in the Ee struct (no register allocation);
//  - anything unusual (I/O, TLB miss, unaligned access, COP0, syscall...) calls Ee::step() for that instruction;
//  - every block compares its source words on entry, so code overwritten by DMA or stores is recompiled;
//  - blocks are linked: an exit jumps straight to the next block through its lookup slot while the slice has
//    cycles left, and every block entry checks its own address translation and source words;
//  - the common COP1, MMI and divide instructions are emitted as x64 / SSE2 with the interpreter's results;
//  - so are the VU0 macro-mode add / sub / mul / madd / msub / max / min forms and QMFC2 / QMTC2 (flags included);
//  - the rare side of a load or store (kernel segments, scratchpad, I/O) is placed after the block, out of the way.
#include "ps2.hpp"
#if defined(_M_X64) || defined(__x86_64__)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

// AVOPS2_TEST_MSABI runs the Windows calling convention on Linux, so that path can be tested there
#if defined(_WIN32) || defined(AVOPS2_TEST_MSABI)
#define JIT_WIN64 1
#endif
#if defined(AVOPS2_TEST_MSABI) && !defined(_WIN32)
#define JIT_ABI __attribute__((ms_abi))
#else
#define JIT_ABI
#endif

namespace ps2 {
namespace {
constexpr size_t CODE_SIZE = 64u << 20, BLOCK_ROOM = 32u << 10;
constexpr u32 SLOTS = 1u << 20, MAX_INS = 32, RAM = 0x02000000;
enum Kind { PLAIN, STOP_AFTER, BRANCH, OTHER_BRANCH };

Kind kind(u32 i) {
    const u32 op = i >> 26, rs = (i >> 21) & 31, rt = (i >> 16) & 31, fn = i & 63;
    if (op == 0) return fn == 8 || fn == 9 ? BRANCH : fn == 0x0C || fn == 0x0D ? STOP_AFTER : PLAIN;
    if (op == 1) return rt == 0x18 || rt == 0x19 || (rt & 8) ? PLAIN : BRANCH;
    if ((op >= 2 && op <= 7) || (op >= 0x14 && op <= 0x17)) return BRANCH;
    if (op == 0x10) return rs == 8 ? OTHER_BRANCH : STOP_AFTER;
    if (op == 0x11) return rs == 8 ? BRANCH : PLAIN;
    if (op == 0x12) return rs == 8 ? OTHER_BRANCH : PLAIN;
    return PLAIN;
}
}

struct Jit {
    // Entry stub: sets up the fixed registers and jumps into a block; returns the cycles left in the slice
    using Enter = s32 (JIT_ABI *)(Ee*, u8* ram, const u32* vmap, const u8* block);
    struct Slot { u32 va{1}, pa{}; u8* fn{}; };   // 16 bytes: generated code reads va and fn
    static_assert(sizeof(Slot) == 16, "layout used by the generated code");
    std::vector<Slot> slots = std::vector<Slot>(SLOTS);
    u8* code{}; u8* p{};
    u8* first{};                               // first byte after the stubs
    Enter enter{};
    u8* leave_pc{}; u8* leave_raw{}; u8* stale{};
    // 16-byte constants for the SSE code, at the start of the buffer and addressed RIP-relative
    struct Pool { u32 abs[4], exp[4], mant[4], bit23[4], fmax[4], lanes[16][4]; };
    const Pool* k{};
    // A load or store that left the fast path: where it jumps from and where it comes back to
    struct Cold { u8* high; u8* notram; const u8* have; const u8* access; u8* done; u8* unmapped; u32 a; bool slot; s32 count; };
    std::vector<Cold> cold;

    Jit() {
#ifdef _WIN32
        code = (u8*)VirtualAlloc(nullptr, CODE_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
        void* m = mmap(nullptr, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        code = m == MAP_FAILED ? nullptr : (u8*)m;
#endif
        p = code;
    }
    ~Jit() {
        if (!code) return;
#ifdef _WIN32
        VirtualFree(code, 0, MEM_RELEASE);
#else
        munmap(code, CODE_SIZE);
#endif
    }
    Jit(const Jit&) = delete;

    static void JIT_ABI step(Ee* e) { e->step(); }
    static void JIT_ABI cop1(Ee* e, u32 i) { e->cop1_op(i); }
    static void JIT_ABI cop2(Ee* e, u32 i) { e->cop2_op(i); }
    static void JIT_ABI mmi(Ee* e, u32 i) { e->mmi(i); }

    // ---- encoder ----
    void b(std::initializer_list<int> l) { for (int x : l) *p++ = (u8)x; }
    void d32(u32 v) { std::memcpy(p, &v, 4); p += 4; }
    void d64(u64 v) { std::memcpy(p, &v, 8); p += 8; }
    void m(std::initializer_list<int> op, int reg, s32 disp) { b(op); b({0x83 | (reg << 3)}); d32((u32)disp); }   // op reg,[rbx+disp]
    u8* jcc(int cc) { b({0x0F, 0x80 | cc}); d32(0); return p - 4; }
    u8* jmp() { b({0xE9}); d32(0); return p - 4; }
    void here(u8* at) { const s32 rel = (s32)(p - (at + 4)); std::memcpy(at, &rel, 4); }

    Ee* e{};
    s32 off(const void* field) const { return (s32)((const u8*)field - (const u8*)e); }
    s32 R(u32 n) const { return off(&e->r[n]); }

    void load(u32 n) { m({0x48, 0x8B}, 0, R(n)); }                   // rax = r[n]
    void store(u32 n) { if (n) m({0x48, 0x89}, 0, R(n)); }           // r[n] = rax
    void sx_store(u32 n) { b({0x48, 0x63, 0xC0}); store(n); }        // r[n] = sign-extended eax
    void imm32(const void* field, u32 v) { m({0xC7}, 0, off(field)); d32(v); }
    void flag(const bool* field, int v) { m({0xC6}, 0, off(field)); b({v}); }
    void jmp_to(const u8* to) { b({0xE9}); d32((u32)(s32)(to - (p + 4))); }
    void jcc_to(int cc, const u8* to) { b({0x0F, 0x80 | cc}); d32((u32)(s32)(to - (p + 4))); }
    void spend(s32 count) { b({0x41, 0x83, 0xEF, (int)count}); }      // sub r15d,count
    // Leave after the interpreter ran: it has already set pc / npc / branch
    void leave(s32 count) { spend(count); jmp_to(leave_raw); }

    void stubs() {
        enter = (Enter)p;
        b({0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 32});   // push rbx r12-r15
#ifdef JIT_WIN64
        b({0x48, 0x89, 0xCB, 0x49, 0x89, 0xD5, 0x4D, 0x89, 0xC6});
        m({0x44, 0x8B}, 7, off(&e->jit_left)); b({0x41, 0xFF, 0xE1});  // jmp r9
#else
        b({0x48, 0x89, 0xFB, 0x49, 0x89, 0xF5, 0x49, 0x89, 0xD6});
        m({0x44, 0x8B}, 7, off(&e->jit_left)); b({0xFF, 0xE1});        // jmp rcx
#endif
        u8* const to_stale = p;
        flag(reinterpret_cast<const bool*>(&e->jit_stale), 1);
        leave_pc = p;                                                  // only pc is set: finish the state
        m({0x8B}, 0, off(&e->pc)); b({0x83, 0xC0, 4}); m({0x89}, 0, off(&e->npc)); flag(&e->branch, 0);
        leave_raw = p;
        b({0x44, 0x89, 0xF8, 0x48, 0x83, 0xC4, 32, 0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5B, 0xC3});
        stale = to_stale;
        p = code + ((size_t)(p - code + 15) & ~(size_t)15);
        Pool pool{};
        for (int c = 0; c < 4; c++) {
            pool.abs[c] = 0x7FFFFFFF; pool.exp[c] = 0x7F800000; pool.mant[c] = 0x007FFFFF; pool.bit23[c] = 0x00800000; pool.fmax[c] = 0x7F7FFFFF;
            for (u32 dest = 0; dest < 16; dest++) pool.lanes[dest][c] = (dest & (8 >> c)) ? 0xFFFFFFFF : 0;
        }
        std::memcpy(p, &pool, sizeof pool); k = reinterpret_cast<const Pool*>(p); p += sizeof pool;
        first = p;
        flush();
    }
    void flush() { p = first; std::fill(slots.begin(), slots.end(), Slot{1, 0, leave_pc}); }

    // Flight recorder (Ee::trace) for jumps taken inside generated code; r12d / `to` is the target
    void record(bool in_r12, u32 to) {
        const s32 hops = off(&e->hops[0]);
        m({0x8B}, 0, off(&e->nhops));
        b({0x8D, 0x48, 0xFF, 0x81, 0xE1}); d32(511); b({0xC1, 0xE1, 4});   // ecx = (nhops - 1 & 511) * 16
        if (in_r12) { b({0x44, 0x39, 0xA4, 0x0B}); d32(hops); }
        else { b({0x81, 0xBC, 0x0B}); d32(hops); d32(to); }
        u8* same = jcc(0x4);
        b({0x25}); d32(511); b({0xC1, 0xE0, 4});
        if (in_r12) { b({0x44, 0x89, 0xA4, 0x03}); d32(hops); }
        else { b({0xC7, 0x84, 0x03}); d32(hops); d32(to); }
        const u32 regs[] = {31, 3, 29};
        for (int k = 0; k < 3; k++) { m({0x8B}, 1, R(regs[k])); b({0x89, 0x8C, 0x03}); d32(hops + 4 + 4 * k); }
        m({0xFF}, 0, off(&e->nhops));
        here(same);
    }
    // Block exit to a fixed address: jump straight into its block if there is one and time is left
    void exit_to(u32 va, s32 count) {
        imm32(&e->pc, va);
        spend(count);
        jcc_to(0xE, leave_pc);                                        // jle
        if (va == 0x00082000 || System::tower_address(va)) { jmp_to(leave_pc); return; }   // the dispatcher has work there
        const Slot* s = &slots[(va >> 2) & (SLOTS - 1)];
        b({0x48, 0xB8}); d64((u64)s); b({0x81, 0x38}); d32(va);
        jcc_to(0x5, leave_pc);
        b({0xFF, 0x60, 0x08});                                        // jmp [rax+8]
    }
    // The same for jr / jalr, with the target in r12d
    void exit_indirect(s32 count) {
        m({0x44, 0x89}, 4, off(&e->pc));
        spend(count);
        jcc_to(0xE, leave_pc);
        b({0x44, 0x89, 0xE0, 0xC1, 0xE8, 2, 0x25}); d32(SLOTS - 1); b({0xC1, 0xE0, 4});
        b({0x48, 0xB9}); d64((u64)slots.data()); b({0x48, 0x01, 0xC8, 0x44, 0x39, 0x20});
        jcc_to(0x5, leave_pc);
        b({0xFF, 0x60, 0x08});
    }

    // ---- VU0 macro mode (cop2_op in ee.cpp) ----  Only xmm0-xmm5: the others belong to the caller on Windows.
    void rip(std::initializer_list<int> op, int reg, const void* at) { b(op); b({0x05 | (reg << 3)}); d32((u32)(s32)((const u8*)at - (p + 4))); }
    void num4() {   // xmm0 = num(xmm0) in all four lanes, uses xmm1 and xmm2
        b({0x66, 0x0F, 0x6F, 0xC8}); rip({0x66, 0x0F, 0xDB}, 1, k->exp);                          // xmm1 = exponents
        b({0x66, 0x0F, 0xEF, 0xD2, 0x66, 0x0F, 0x76, 0xD1}); rip({0x66, 0x0F, 0x76}, 1, k->exp);  // xmm2 = zero / denormal, xmm1 = Inf / NaN
        rip({0x66, 0x0F, 0xDB}, 2, k->abs); b({0x66, 0x0F, 0xDF, 0xD0});                          // xmm2 = x without denormals
        b({0x66, 0x0F, 0x6F, 0xC1}); rip({0x66, 0x0F, 0xDB}, 0, k->mant); b({0x66, 0x0F, 0xEB, 0xC2});
        rip({0x66, 0x0F, 0xDB}, 1, k->bit23); b({0x66, 0x0F, 0xDF, 0xC8, 0x66, 0x0F, 0x6F, 0xC1});
    }
    // MAC and status flags of the result in xmm0 (macro_flags in ee.cpp); xmm0 is kept
    void flags(u32 dest) {
        b({0x66, 0x0F, 0x70, 0xC8, 0x1B, 0x0F, 0x50, 0xC1});                  // xmm1 = lanes reversed = dest order; eax = sign
        b({0x0F, 0x57, 0xD2, 0x0F, 0xC2, 0xD1, 0x00, 0x0F, 0x50, 0xCA});      // ecx = equal to zero
        b({0x66, 0x0F, 0x6F, 0xE1}); rip({0x66, 0x0F, 0xDB}, 4, k->abs);      // xmm4 = |z|
        b({0x66, 0x0F, 0x6F, 0xDC}); rip({0x66, 0x0F, 0x6F}, 5, k->bit23);    // bit23 is also FLT_MIN
        b({0x0F, 0xC2, 0xDD, 0x01, 0x0F, 0x55, 0xD3, 0x0F, 0x50, 0xD2});      // edx = underflow: |z| < FLT_MIN, not zero
        rip({0x66, 0x0F, 0x6F}, 5, k->fmax); b({0x0F, 0xC2, 0xEC, 0x01, 0x44, 0x0F, 0x50, 0xC5});   // r8d = overflow
        b({0x83, 0xE0, (int)dest, 0x83, 0xE1, (int)dest, 0x83, 0xE2, (int)dest, 0x41, 0x83, 0xE0, (int)dest});
        b({0x09, 0xD1, 0xC1, 0xE0, 4, 0xC1, 0xE2, 8, 0x41, 0xC1, 0xE0, 12, 0x09, 0xC8, 0x09, 0xD0, 0x44, 0x09, 0xC0});
        m({0x89}, 0, off(&e->vctl[17]));                                      // MAC
        b({0x89, 0xC1, 0x81, 0xE1}); d32(0x7777); b({0x81, 0xC1}); d32(0x7777); b({0x09, 0xC1, 0x81, 0xE1}); d32(0x8888);
        b({0x69, 0xC9}); d32(0x249); b({0xC1, 0xE9, 12, 0x83, 0xE1, 15, 0x6B, 0xC9, 65});   // one bit per nibble, now and sticky
        m({0x8B}, 2, off(&e->vctl[16])); b({0x81, 0xE2}); d32(0xFF0); b({0x09, 0xCA}); m({0x89}, 2, off(&e->vctl[16]));
    }
    bool macro(u32 i) {
        const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31, fd = (i >> 6) & 31, fn = i & 63;
        if (rs == 1) { if (rt) { m({0xF3, 0x0F, 0x6F}, 0, off(&e->vf[rd])); m({0xF3, 0x0F, 0x7F}, 0, R(rt)); } return true; }   // qmfc2
        if (rs == 5) { if (rd) { m({0xF3, 0x0F, 0x6F}, 0, R(rt)); m({0xF3, 0x0F, 0x7F}, 0, off(&e->vf[rd])); } return true; }   // qmtc2
        if (!(rs & 16)) return false;
        const u32 dest = (i >> 21) & 15;
        const bool special2 = fn >= 0x3C;
        const u32 code = special2 ? (i & 3) | (((i >> 6) & 31) << 2) : fn;
        if (special2 && (code == 0x2F || code == 0x3B)) return true;            // vnop, vwaitq
        enum { ADD, SUB, MADD, MSUB, MAX, MIN, MUL, NONE };
        enum { BC, VEC, QREG, IREG };
        int op = NONE, src = BC;
        static const int low[4] = {ADD, SUB, MADD, MSUB}, qi[8] = {ADD, MADD, ADD, MADD, SUB, MSUB, SUB, MSUB};
        if (code < 0x10) op = low[code >> 2];
        else if (!special2 && code < 0x18) op = code < 0x14 ? MAX : MIN;
        else if (code >= 0x18 && code < 0x1C) op = MUL;
        else if (code == 0x1C) { op = MUL; src = QREG; }
        else if (code == 0x1E) { op = MUL; src = IREG; }
        else if (!special2 && (code == 0x1D || code == 0x1F)) { op = code == 0x1D ? MAX : MIN; src = IREG; }
        else if (code >= 0x20 && code < 0x28) { op = qi[code - 0x20]; src = (code & 2) ? IREG : QREG; }
        else if (code >= 0x28 && code < 0x30) {
            const int vec[8] = {ADD, MADD, MUL, special2 ? NONE : MAX, SUB, MSUB, NONE, special2 ? NONE : MIN};
            op = vec[code - 0x28]; src = VEC;
        }
        if (op == NONE) return false;
        if (src == VEC) m({0xF3, 0x0F, 0x6F}, 0, off(&e->vf[rt]));
        else {   // one value in all four lanes
            m({0x66, 0x0F, 0x6E}, 0, src == BC ? off(&e->vf[rt].w[code & 3]) : off(&e->vctl[src == QREG ? 22 : 21]));
            b({0x66, 0x0F, 0x70, 0xC0, 0x00});
        }
        num4(); b({0x66, 0x0F, 0x6F, 0xD8});                                   // xmm3 = y
        m({0xF3, 0x0F, 0x6F}, 0, off(&e->vf[rd])); num4();                     // xmm0 = x
        switch (op) {
        case ADD: b({0x0F, 0x58, 0xC3}); break;
        case SUB: b({0x0F, 0x5C, 0xC3}); break;
        case MUL: b({0x0F, 0x59, 0xC3}); break;
        case MADD: case MSUB:
            b({0x0F, 0x59, 0xC3}); m({0x0F, 0x10}, 1, off(&e->acc));
            b({0x0F, op == MADD ? 0x58 : 0x5C, 0xC8, 0x0F, 0x28, 0xC1}); break;
        case MAX: b({0x0F, 0x5F, 0xD8, 0x0F, 0x28, 0xC3}); break;
        default: b({0x0F, 0x5D, 0xD8, 0x0F, 0x28, 0xC3}); break;
        }
        if (op != MAX && op != MIN) flags(dest);
        if (!dest || (!special2 && !fd)) return true;
        const s32 to = special2 ? off(&e->acc) : off(&e->vf[fd]);
        num4();
        if (dest != 15) {
            rip({0x66, 0x0F, 0x6F}, 1, k->lanes[dest]); b({0x66, 0x0F, 0xDB, 0xC1});
            m({0xF3, 0x0F, 0x6F}, 2, to); b({0x66, 0x0F, 0xDF, 0xCA, 0x66, 0x0F, 0xEB, 0xC1});
        }
        m({0xF3, 0x0F, 0x7F}, 0, to);
        return true;
    }

    // ---- COP1: PS2 floats have no NaN / Inf / denormals (num() in ee.cpp) ----
    void clamp() {   // eax = num(eax), uses edx
        b({0x89, 0xC2, 0x81, 0xE2}); d32(0x7F800000); b({0x74, 20, 0x81, 0xFA}); d32(0x7F800000); b({0x75, 17});
        b({0x25}); d32(0x80000000); b({0x0D}); d32(0x7F7FFFFF); b({0xEB, 5});
        b({0x25}); d32(0x80000000);
    }
    void fload(u32 n) { m({0x8B}, 0, off(&e->f[n])); clamp(); }          // eax = num(f[n])
    bool fpu(u32 i) {
        const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, fs = (i >> 11) & 31, fd = (i >> 6) & 31, fn = i & 63;
        if (rs == 0) { if (rt) { m({0x48, 0x63}, 0, off(&e->f[fs])); store(rt); } return true; }   // mfc1
        if (rs == 4) { m({0x8B}, 0, R(rt)); m({0x89}, 0, off(&e->f[fs])); return true; }           // mtc1
        if (rs == 20 && fn == 0x20) { m({0xF3, 0x0F, 0x2A}, 0, off(&e->f[fs])); m({0x66, 0x0F, 0x7E}, 0, off(&e->f[fd])); return true; }
        if (rs != 16) return false;
        const float* const out = (fn >= 0x18 && fn <= 0x1A) || fn == 0x1E || fn == 0x1F ? &e->facc : &e->f[fd];
        auto ab = [&] { fload(rt); b({0x66, 0x0F, 0x6E, 0xC8}); fload(fs); b({0x66, 0x0F, 0x6E, 0xC0}); };   // xmm0 = a, xmm1 = b
        auto put = [&] { b({0x66, 0x0F, 0x7E, 0xC0}); clamp(); m({0x89}, 0, off(out)); };                    // out = num(xmm0)
        switch (fn) {
        case 0x00: case 0x18: ab(); b({0xF3, 0x0F, 0x58, 0xC1}); put(); return true;
        case 0x01: case 0x19: ab(); b({0xF3, 0x0F, 0x5C, 0xC1}); put(); return true;
        case 0x02: case 0x1A: ab(); b({0xF3, 0x0F, 0x59, 0xC1}); put(); return true;
        case 0x03: {
            ab(); b({0x66, 0x0F, 0x7E, 0xC9, 0xF7, 0xC1}); d32(0x7FFFFFFF);
            u8* normal = jcc(0x5);
            b({0x31, 0xC8, 0x25}); d32(0x80000000); b({0x0D}); d32(0x7F7FFFFF); m({0x89}, 0, off(out));
            u8* done = jmp();
            here(normal); b({0xF3, 0x0F, 0x5E, 0xC1}); put();
            here(done);
        } return true;
        case 0x04: fload(rt); b({0x25}); d32(0x7FFFFFFF); b({0x66, 0x0F, 0x6E, 0xC8, 0xF3, 0x0F, 0x51, 0xC1}); put(); return true;
        case 0x05: fload(fs); b({0x25}); d32(0x7FFFFFFF); m({0x89}, 0, off(out)); return true;
        case 0x06: m({0x8B}, 0, off(&e->f[fs])); m({0x89}, 0, off(out)); return true;
        case 0x07: fload(fs); b({0x35}); d32(0x80000000); m({0x89}, 0, off(out)); return true;
        case 0x16:
            ab(); b({0x66, 0x0F, 0x7E, 0xC8, 0x25}); d32(0x7FFFFFFF); b({0x66, 0x0F, 0x6E, 0xC8, 0xF3, 0x0F, 0x51, 0xC9, 0xF3, 0x0F, 0x5E, 0xC1}); put(); return true;
        case 0x1C: case 0x1D: case 0x1E: case 0x1F:
            ab(); b({0xF3, 0x0F, 0x59, 0xC1}); m({0xF3, 0x0F, 0x10}, 1, off(&e->facc));
            b({0xF3, 0x0F, (fn & 1) ? 0x5C : 0x58, 0xC8, 0xF3, 0x0F, 0x10, 0xC1}); put(); return true;
        case 0x24:                                                    // cvt.w, saturating
            ab(); b({0x66, 0x0F, 0x7E, 0xC1, 0xF3, 0x0F, 0x2C, 0xC0, 0x81, 0xF9}); d32(0x4EFFFFFF);
            b({0x7C, 5, 0xB8}); d32(0x7FFFFFFF); m({0x89}, 0, off(out)); return true;
        case 0x28: case 0x29:   // max / min = std::max(a, b) / std::min(a, b)
            ab(); b({0xF3, 0x0F, fn == 0x28 ? 0x5F : 0x5D, 0xC8, 0x66, 0x0F, 0x7E, 0xC8}); m({0x89}, 0, off(out)); return true;
        case 0x30: m({0x81}, 4, off(&e->fcr31)); d32(~0x800000u); return true;
        case 0x32: case 0x34: case 0x36:
            ab(); b({0x0F, 0x2F, 0xC1, 0x0F, fn == 0x32 ? 0x94 : fn == 0x34 ? 0x92 : 0x96, 0xC0, 0x0F, 0xB6, 0xC0, 0xC1, 0xE0, 23});
            m({0x81}, 4, off(&e->fcr31)); d32(~0x800000u); m({0x09}, 0, off(&e->fcr31)); return true;
        }
        return false;
    }

    // ---- MMI: the 128-bit operations that map onto one SSE2 instruction ----
    bool simd(u32 i) {
        const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31, sh = (i >> 6) & 31, fn = i & 63;
        if (fn == 0x10 || fn == 0x12) { if (rd) { m({0x48, 0x8B}, 0, off(fn == 0x10 ? &e->hi.d[1] : &e->lo.d[1])); store(rd); } return true; }
        int opc = 0; bool swapped = false, invert = false;
        auto set = [&](int o, bool s = false) { opc = o; swapped = s; };
        if (fn == 0x08) switch (sh) {
            case 0x00: set(0xFE); break;  case 0x01: set(0xFA); break;  case 0x02: set(0x66); break;
            case 0x04: set(0xFD); break;  case 0x05: set(0xF9); break;  case 0x06: set(0x65); break;  case 0x07: set(0xEE); break;
            case 0x08: set(0xFC); break;  case 0x09: set(0xF8); break;  case 0x0A: set(0x64); break;
            case 0x12: set(0x62, true); break;  case 0x14: set(0xED); break;  case 0x15: set(0xE9); break;  case 0x16: set(0x61, true); break;
            case 0x18: set(0xEC); break;  case 0x19: set(0xE8); break;  case 0x1A: set(0x60, true); break;
        }
        else if (fn == 0x28) switch (sh) {
            case 0x02: set(0x76); break;  case 0x06: set(0x75); break;  case 0x07: set(0xEA); break;  case 0x0A: set(0x74); break;
            case 0x12: set(0x6A, true); break;  case 0x14: set(0xDD); break;  case 0x15: set(0xD9); break;  case 0x16: set(0x69, true); break;
            case 0x18: set(0xDC); break;  case 0x19: set(0xD8); break;  case 0x1A: set(0x68, true); break;
        }
        else if (fn == 0x09) switch (sh) { case 0x0E: set(0x6C, true); break;  case 0x12: set(0xDB); break;  case 0x13: set(0xEF); break; }
        else if (fn == 0x29) switch (sh) { case 0x0E: set(0x6D); break;  case 0x12: set(0xEB); break;  case 0x13: set(0xEB); invert = true; break; }
        if (!opc) return false;
        if (!rd) return true;
        m({0xF3, 0x0F, 0x6F}, 0, R(rs)); m({0xF3, 0x0F, 0x6F}, 1, R(rt));
        b({0x66, 0x0F, opc, swapped ? 0xC8 : 0xC1});
        if (invert) b({0x66, 0x0F, 0x76, 0xC9, 0x66, 0x0F, 0xEF, 0xC1});
        m({0xF3, 0x0F, 0x7F}, swapped ? 1 : 0, R(rd));
        return true;
    }

    // div / divu, including the R5900 results for a zero divisor and INT_MIN / -1
    void divide(u32 rs, u32 rt, bool sign) {
        m({0x8B}, 0, R(rs)); m({0x8B}, 1, R(rt)); b({0x85, 0xC9});
        u8* zero = jcc(0x4);
        u8* neg = nullptr;
        if (sign) { b({0x83, 0xF9, 0xFF}); neg = jcc(0x4); b({0x99, 0xF7, 0xF9}); }
        else b({0x31, 0xD2, 0xF7, 0xF1});
        u8* out1 = jmp();
        here(zero); b({0x89, 0xC2, 0xB8}); d32(0xFFFFFFFF);
        if (sign) { b({0x85, 0xD2, 0x79, 5, 0xB8}); d32(1); }
        u8* out2 = jmp();
        if (neg) { here(neg); b({0xF7, 0xD8, 0x31, 0xD2}); }
        here(out1); here(out2);
        b({0x48, 0x63, 0xC0, 0x48, 0x63, 0xD2});
        m({0x48, 0x89}, 0, off(&e->lo)); m({0x48, 0x89}, 2, off(&e->hi));
    }
    void call(const void* fn, u32 arg) {
#ifdef JIT_WIN64
        b({0x48, 0x89, 0xD9, 0xBA}); d32(arg);                        // mov rcx,rbx; mov edx,arg
#else
        b({0x48, 0x89, 0xDF, 0xBE}); d32(arg);                        // mov rdi,rbx; mov esi,arg
#endif
        b({0x48, 0xB8}); d64((u64)fn); b({0xFF, 0xD0});
    }

    // Run one instruction in the interpreter. In a delay slot r12d holds where execution goes next.
    void interpret(u32 a, bool slot, s32 count) {
        imm32(&e->pc, a);
        if (slot) { m({0x44, 0x89}, 4, off(&e->npc)); flag(&e->branch, 1); }
        else { imm32(&e->npc, a + 4); flag(&e->branch, 0); }
        call((const void*)&Jit::step, 0);
        if (slot) { leave(count); return; }                           // step() left a consistent state
        m({0x81}, 7, off(&e->pc)); d32(a + 4);
        u8* on = jcc(0x4);                                            // je: carry on in this block
        leave(count);
        here(on);
    }

    void memory(u32 i, u32 a, bool slot, s32 count) {
        const u32 op = i >> 26, rs = (i >> 21) & 31, rt = (i >> 16) & 31;
        Cold c{};
        c.a = a; c.slot = slot; c.count = count;
        m({0x8B}, 0, R(rs)); if (i & 0xFFFF) { b({0x05}); d32((u32)(s32)(s16)i); }   // eax = effective address
        b({0x85, 0xC0}); c.high = jcc(0x8);                           // js: kernel segments and up
        b({0x89, 0xC1, 0xC1, 0xE9, 12, 0x41, 0x8B, 0x14, 0x8E, 0x83, 0xFA, 0xFF});   // edx = vmap[ea >> 12]
        c.unmapped = jcc(0x4);
        b({0x25}); d32(0xFFF); b({0x01, 0xC2});                       // edx = physical address
        c.have = p;
        if (op == 0x1E || op == 0x1F || op == 0x36 || op == 0x3E) b({0x83, 0xE2, 0xF0});   // quadwords are forced into line
        b({0x81, 0xFA}); d32(RAM - 16);
        c.notram = jcc(0x7);                                          // ja
        b({0x4D, 0x8D, 0x44, 0x15, 0x00});                            // lea r8,[ram + pa]
        c.access = p;
        auto value = [&] { m({0x48, 0x8B}, 1, R(rt)); };              // rcx = r[rt]
        switch (op) {
        case 0x20: b({0x49, 0x0F, 0xBE, 0x00}); store(rt); break;
        case 0x21: b({0x49, 0x0F, 0xBF, 0x00}); store(rt); break;
        case 0x23: b({0x49, 0x63, 0x00}); store(rt); break;
        case 0x24: b({0x41, 0x0F, 0xB6, 0x00}); store(rt); break;
        case 0x25: b({0x41, 0x0F, 0xB7, 0x00}); store(rt); break;
        case 0x27: b({0x41, 0x8B, 0x00}); store(rt); break;
        case 0x37: b({0x49, 0x8B, 0x00}); store(rt); break;
        case 0x28: value(); b({0x41, 0x88, 0x08}); break;
        case 0x29: value(); b({0x66, 0x41, 0x89, 0x08}); break;
        case 0x2B: value(); b({0x41, 0x89, 0x08}); break;
        case 0x3F: value(); b({0x49, 0x89, 0x08}); break;
        case 0x31: b({0x41, 0x8B, 0x00}); m({0x89}, 0, off(&e->f[rt])); break;
        case 0x39: m({0x8B}, 1, off(&e->f[rt])); b({0x41, 0x89, 0x08}); break;
        case 0x1E: b({0xF3, 0x41, 0x0F, 0x6F, 0x00}); if (rt) m({0xF3, 0x0F, 0x7F}, 0, R(rt)); break;
        case 0x36: b({0xF3, 0x41, 0x0F, 0x6F, 0x00}); if (rt) m({0xF3, 0x0F, 0x7F}, 0, off(&e->vf[rt])); break;
        case 0x1F: m({0xF3, 0x0F, 0x6F}, 0, R(rt)); b({0xF3, 0x41, 0x0F, 0x7F, 0x00}); break;
        case 0x3E: m({0xF3, 0x0F, 0x6F}, 0, off(&e->vf[rt])); b({0xF3, 0x41, 0x0F, 0x7F, 0x00}); break;
        }
        c.done = p;
        cold.push_back(c);
    }
    // The rare side of memory(), after the block
    void out_of_line(const Cold& c) {
        here(c.high);
        b({0x89, 0xC1, 0x81, 0xE9}); d32(0x80000000); b({0x81, 0xF9}); d32(0x40000000);
        u8* mapped = jcc(0x3);                                        // jae
        b({0x89, 0xC2, 0x81, 0xE2}); d32(0x1FFFFFFF); jmp_to(c.have);
        here(mapped);
        b({0x89, 0xC1, 0xC1, 0xE9, 12, 0x41, 0x8B, 0x14, 0x8E, 0x83, 0xFA, 0xFF});
        u8* none = jcc(0x4);
        b({0x25}); d32(0xFFF); b({0x01, 0xC2}); jmp_to(c.have);
        here(c.notram);
        b({0xF7, 0xC2}); d32(0x80000000);
        u8* io = jcc(0x4);                                            // not scratchpad: I/O
        b({0x81, 0xE2}); d32(0x3FFF); b({0x49, 0xB8}); d64((u64)e->sys->spr); b({0x49, 0x01, 0xD0}); jmp_to(c.access);
        here(c.unmapped); here(none); here(io);
        interpret(c.a, c.slot, c.count);
        if (!c.slot) jmp_to(c.done);                                  // (a delay slot has left the block)
    }

    // One instruction that is not a branch. count = instructions executed once this one has run.
    void plain(u32 i, u32 a, bool slot, s32 count) {
        const u32 op = i >> 26, rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31, sh = (i >> 6) & 31;
        const u32 uimm = i & 0xFFFF, simm = (u32)(s32)(s16)i;
        auto alu = [&](int opc) { load(rs); m({0x48, opc}, 0, R(rt)); };
        auto less = [&](int cc) { b({0x0F, cc, 0xC0, 0x0F, 0xB6, 0xC0}); };
        if (i == 0) return;
        switch (op) {
        case 0x00: {
            const u32 fn = i & 63;
            switch (fn) {
            case 0x00: case 0x02: case 0x03:
                if (rd) { m({0x8B}, 0, R(rt)); b({0xC1, fn == 0 ? 0xE0 : fn == 2 ? 0xE8 : 0xF8, (int)sh}); sx_store(rd); }
                return;
            case 0x04: case 0x06: case 0x07:
                if (rd) { m({0x8B}, 1, R(rs)); m({0x8B}, 0, R(rt)); b({0xD3, fn == 4 ? 0xE0 : fn == 6 ? 0xE8 : 0xF8}); sx_store(rd); }
                return;
            case 0x14: case 0x16: case 0x17:
                if (rd) { m({0x8B}, 1, R(rs)); load(rt); b({0x48, 0xD3, fn == 0x14 ? 0xE0 : fn == 0x16 ? 0xE8 : 0xF8}); store(rd); }
                return;
            case 0x38: case 0x3A: case 0x3B: case 0x3C: case 0x3E: case 0x3F:
                if (rd) {
                    const int how = fn & 3;
                    load(rt); b({0x48, 0xC1, how == 0 ? 0xE0 : how == 2 ? 0xE8 : 0xF8, (int)(fn >= 0x3C ? sh + 32 : sh)}); store(rd);
                }
                return;
            case 0x0A: case 0x0B: {
                if (!rd) return;
                m({0x48, 0x83}, 7, R(rt)); b({0});
                u8* no = jcc(fn == 0x0A ? 0x5 : 0x4);
                load(rs); store(rd);
                here(no);
            } return;
            case 0x0F: return;
            case 0x10: if (rd) { m({0x48, 0x8B}, 0, off(&e->hi)); store(rd); } return;
            case 0x12: if (rd) { m({0x48, 0x8B}, 0, off(&e->lo)); store(rd); } return;
            case 0x11: load(rs); m({0x48, 0x89}, 0, off(&e->hi)); return;
            case 0x13: load(rs); m({0x48, 0x89}, 0, off(&e->lo)); return;
            case 0x18: case 0x19:
                m({0x8B}, 0, R(rs)); m({0xF7}, fn == 0x18 ? 5 : 4, R(rt));
                b({0x48, 0x63, 0xC0, 0x48, 0x63, 0xD2});
                m({0x48, 0x89}, 0, off(&e->lo)); m({0x48, 0x89}, 2, off(&e->hi)); store(rd);
                return;
            case 0x1A: case 0x1B: divide(rs, rt, fn == 0x1A); return;
            case 0x20: case 0x21: case 0x22: case 0x23:
                if (rd) { m({0x8B}, 0, R(rs)); m({fn < 0x22 ? 0x03 : 0x2B}, 0, R(rt)); sx_store(rd); }
                return;
            case 0x24: if (rd) { alu(0x23); store(rd); } return;
            case 0x25: if (rd) { alu(0x0B); store(rd); } return;
            case 0x26: if (rd) { alu(0x33); store(rd); } return;
            case 0x27: if (rd) { alu(0x0B); b({0x48, 0xF7, 0xD0}); store(rd); } return;
            case 0x2A: case 0x2B: if (rd) { alu(0x3B); less(fn == 0x2A ? 0x9C : 0x92); store(rd); } return;
            case 0x2C: case 0x2D: if (rd) { alu(0x03); store(rd); } return;
            case 0x2E: case 0x2F: if (rd) { alu(0x2B); store(rd); } return;
            }
        } break;
        case 0x08: case 0x09: if (rt) { m({0x8B}, 0, R(rs)); b({0x05}); d32(simm); sx_store(rt); } return;
        case 0x0A: case 0x0B:
            if (rt) { load(rs); b({0x48, 0x3D}); d32(simm); less(op == 0x0A ? 0x9C : 0x92); store(rt); }
            return;
        case 0x0C: if (rt) { m({0x8B}, 0, R(rs)); b({0x25}); d32(uimm); store(rt); } return;
        case 0x0D: case 0x0E:
            if (rt) { load(rs); b({0x48, op == 0x0D ? 0x0D : 0x35}); d32(uimm); store(rt); }
            return;
        case 0x0F: if (rt) { m({0x48, 0xC7}, 0, R(rt)); d32(uimm << 16); } return;
        case 0x18: case 0x19: if (rt) { load(rs); b({0x48, 0x05}); d32(simm); store(rt); } return;
        case 0x11: if (fpu(i)) return; imm32(&e->cur, a); call((const void*)&Jit::cop1, i); return;
        case 0x12: if (macro(i)) return; imm32(&e->cur, a); call((const void*)&Jit::cop2, i); return;
        case 0x1C: if (simd(i)) return; imm32(&e->cur, a); call((const void*)&Jit::mmi, i); return;
        case 0x2F: case 0x33: return;
        case 0x23: if ((i & 0xFFE0FFFF) == 0x8C800040) break;         // the skip-video hook lives in step()
            [[fallthrough]];
        case 0x20: case 0x21: case 0x24: case 0x25: case 0x27: case 0x37:
            if (!rt) break;
            [[fallthrough]];
        case 0x28: case 0x29: case 0x2B: case 0x3F: case 0x31: case 0x39: case 0x1E: case 0x1F: case 0x36: case 0x3E:
            memory(i, a, slot, count);
            return;
        }
        interpret(a, slot, count);
    }

    // The branch at a and its delay slot: the end of a block. n = instructions up to and including the slot.
    void branch(u32 i, u32 slot_word, u32 a, s32 n) {
        const u32 op = i >> 26, rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31;
        const u32 next = a + 8, target = a + 4 + ((u32)(s32)(s16)i << 2), region = (a & 0xF0000000) | ((i & 0x03FFFFFF) << 2);
        int cc = -1; u32 link = 0; bool likely = false;
        auto r12 = [&](u32 v) { b({0x41, 0xBC}); d32(v); };
        if (op == 0) { m({0x44, 0x8B}, 4, R(rs)); if ((i & 63) == 9) link = rd; }
        else if (op == 2 || op == 3) { r12(region); if (op == 3) link = 31; }
        else if (op == 0x11) { m({0xF7}, 0, off(&e->fcr31)); d32(0x800000); cc = (rt & 1) ? 0x5 : 0x4; likely = rt & 2; }
        else if (op == 1) { m({0x48, 0x83}, 7, R(rs)); b({0}); cc = (rt & 1) ? 0xD : 0xC; likely = rt & 2; if (rt & 16) link = 31; }
        else {
            likely = op >= 0x14;
            const u32 base = likely ? op - 0x10 : op;
            if (base <= 5) { load(rs); m({0x48, 0x3B}, 0, R(rt)); cc = base == 4 ? 0x4 : 0x5; }
            else { m({0x48, 0x83}, 7, R(rs)); b({0}); cc = base == 6 ? 0xE : 0xF; }
        }
        if (cc >= 0) b({0x0F, 0x90 | cc, 0xC2});                      // dl = taken (flags survive until here)
        if (link) { b({0xB8}); d32(next); store(link); }
        u8* skip = nullptr;
        if (cc >= 0) {
            r12(next); b({0xB9}); d32(target);                        // mov ecx,target
            b({0x84, 0xD2});                                          // test dl,dl
            if (likely) skip = jcc(0x4);
            b({0x44, 0x0F, 0x45, 0xE1});                              // cmovnz r12d,ecx
        }
        plain(slot_word, a + 4, true, n);
        if (cc >= 0) {
            b({0x41, 0x81, 0xFC}); d32(next);                         // cmp r12d,next
            u8* fall = jcc(0x4);
            record(false, target); exit_to(target, n);
            here(fall); exit_to(next, n);
        } else if (op == 0) { record(true, 0); exit_indirect(n); }
        else { record(false, region); exit_to(region, n); }
        if (skip) { here(skip); exit_to(next, n - 1); }
    }

    u8* compile(u32 va, u32 pa) {
        const u8* ram = e->sys->ram.data();
        auto word = [&](u32 k) { u32 w; std::memcpy(&w, ram + pa + k * 4, 4); return w; };
        const u32 room = std::min<u32>(MAX_INS, (0x1000 - (va & 0xFFF)) / 4);   // one page: one translation
        u32 n = 0; bool ends_in_branch = false;
        while (n < room) {
            if (n && va + n * 4 == 0x00082000) break;                 // EELOAD entry: the dispatcher patches there
            if (n && System::tower_address(va + n * 4)) break;        // the dispatcher calls tower_hook() there
            const Kind k = kind(word(n));
            if (k == OTHER_BRANCH) break;
            if (k == BRANCH) {
                if (n + 1 < room && kind(word(n + 1)) == PLAIN) { n += 2; ends_in_branch = true; }
                break;
            }
            n++;
            if (k == STOP_AFTER) break;
        }
        if (!n) return nullptr;
        if ((size_t)(p - code) + BLOCK_ROOM > CODE_SIZE) flush();
        u8* const start = p;
        cold.clear();
        if (va - 0x80000000u >= 0x40000000u) {                        // mapped address: still the same page?
            b({0x41, 0x81, 0xBE}); d32((va >> 12) * 4); d32(pa & ~0xFFFu);
            jcc_to(0x5, stale);
        }
        for (u32 k = 0; k < n; k += 2) {                              // is the source still what was compiled?
            if (k + 1 < n) { u64 v; std::memcpy(&v, ram + pa + k * 4, 8); b({0x48, 0xB8}); d64(v); b({0x49, 0x39, 0x85}); d32(pa + k * 4); }
            else { b({0x41, 0x81, 0xBD}); d32(pa + k * 4); d32(word(k)); }
            jcc_to(0x5, stale);
        }
        const u32 straight = ends_in_branch ? n - 2 : n;
        for (u32 k = 0; k < straight; k++) plain(word(k), va + k * 4, false, (s32)k + 1);
        if (ends_in_branch) branch(word(n - 2), word(n - 1), va + (n - 2) * 4, (s32)n);
        else exit_to(va + n * 4, (s32)n);
        for (const Cold& c : cold) out_of_line(c);
        return start;
    }
};


void Ee::run_jit(u32 n) {
    if (!jit) {
        jit = std::make_shared<Jit>();
        if (!jit->code) { use_jit = false; return; }
        jit->e = this;
        jit->stubs();
    }
    Jit& j = *jit;
    j.e = this;
    u32 done = debt;
    debt = 0;
    while (done < n) {
        if (pc == 0x00082000 && !sys->boot_patched) sys->patch_boot();
        if (!branch && System::tower_address(pc)) sys->tower_hook(pc);
        trace();
        if (branch || npc != pc + 4 || (pc & 3)) { step(); done++; continue; }
        if (nop_loop_at(pc)) return;
        u32 pa = RAM;
        if (pc - 0x80000000u < 0x40000000u) pa = pc & 0x1FFFFFFF; else if (vmap[pc >> 12] != 0xFFFFFFFF) pa = vmap[pc >> 12] + (pc & 0xFFF);
        if (pa >= RAM) { step(); done++; continue; }
        const u32 start = pc;
        Jit::Slot& s = j.slots[(pc >> 2) & (SLOTS - 1)];
        if (s.va != pc || s.pa != pa) { u8* const fn = j.compile(pc, pa); s = {pc, pa, fn ? fn : j.leave_pc}; }
        if (s.fn == j.leave_pc) { step(); done++; if (!branch) s.va = 1; continue; }
        jit_left = (s32)(n - done);
        jit_stale = 0;
        const s32 left = j.enter(this, sys->ram.data(), vmap.data(), s.fn);   // runs linked blocks until time is up
        done = n - (u32)left;
        if (start == 0x00082000 || System::tower_address(start)) s.va = 1;   // never linked to: the dispatcher comes first
        if (jit_stale) {                                              // the block at pc has to be compiled again
            Jit::Slot& old = j.slots[(pc >> 2) & (SLOTS - 1)];
            if (old.va == pc) old.va = 1;
        }
    }
    debt = done - n;             // a block that ran past the slice shortens the next one
}
} // namespace ps2
#else
namespace ps2 {
void Ee::run_jit(u32) { use_jit = false; }
}
#endif
