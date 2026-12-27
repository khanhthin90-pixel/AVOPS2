#include "gs_jit.hpp"
#include <cstddef>
#if defined(_M_X64) || defined(__x86_64__)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#else
#include <sys/mman.h>
#endif
#if defined(_WIN32) || defined(AVOPS2_TEST_MSABI)
#define GSJIT_WIN64 1
#endif

namespace ps2 {
namespace {
constexpr size_t CODE_SIZE = 16u << 20, ROOM = 32u << 10;

bool has_avx2() {
#ifdef _MSC_VER
    int r[4];
    __cpuid(r, 1);
    if (!(r[2] & (1 << 27)) || !(r[2] & (1 << 28)) || (_xgetbv(0) & 6) != 6) return false;   // OSXSAVE, AVX, YMM state
    __cpuidex(r, 7, 0);
    return (r[1] & (1 << 5)) != 0;
#else
    return __builtin_cpu_supports("avx2");
#endif
}

enum { RAX = 0, RSI = 6, R8 = 8, R9 = 9, R10 = 10, R11 = 11 };
enum { M1 = 1, M2 = 2, M3 = 3 };          // opcode map: 0F, 0F38, 0F3A
enum { NP = 0, P66 = 1, PF3 = 2, PF2 = 3 };
#define F(member) ((int)offsetof(GsSpan, member))

// Generated code uses only ymm0-5 (volatile in both calling conventions) and keeps its values in GsSpan::tmp
struct Emit {
    u8* p;
    void b(std::initializer_list<int> l) { for (int x : l) *p++ = (u8)x; }
    void d32(u32 v) { std::memcpy(p, &v, 4); p += 4; }
    void vex(int map, int pp, int reg, int vvvv, int index, int base, int L) {
        b({0xC4, ((reg < 8) << 7) | ((index < 8) << 6) | ((base < 8) << 5) | map, ((~vvvv & 15) << 3) | (L << 2) | pp});
    }
    // register form: op reg, vvvv, rm
    void rr(int map, int pp, int opc, int reg, int vvvv, int rm, int L = 1) { vex(map, pp, reg, vvvv, 0, rm, L); b({opc, 0xC0 | (reg & 7) << 3 | (rm & 7)}); }
    // memory form: op reg, vvvv, [base + disp]
    void rm(int map, int pp, int opc, int reg, int vvvv, int base, int disp, int L = 1) {
        vex(map, pp, reg, vvvv, 0, base, L);
        b({opc, 0x80 | (reg & 7) << 3 | (base & 7)});
        d32((u32)disp);
    }
    // memory operand in the context (r8)
    void m(int map, int pp, int opc, int reg, int vvvv, int disp, int L = 1) { rm(map, pp, opc, reg, vvvv, R8, disp, L); }

    static int T(int slot) { return F(tmp) + slot * 32; }
    void load(int y, int disp) { m(M1, PF3, 0x6F, y, 0, disp); }
    void store(int y, int disp) { m(M1, PF3, 0x7F, y, 0, disp); }
    void get(int y, int slot) { load(y, T(slot)); }
    void put(int y, int slot) { store(y, T(slot)); }
    void mov(int d, int s) { rr(M1, P66, 0x6F, d, 0, s); }
    // integer
    void paddd(int d, int a, int bb) { rr(M1, P66, 0xFE, d, a, bb); }
    void psubd(int d, int a, int bb) { rr(M1, P66, 0xFA, d, a, bb); }
    void pmulld(int d, int a, int bb) { rr(M2, P66, 0x40, d, a, bb); }
    void pmullw(int d, int a, int bb) { rr(M1, P66, 0xD5, d, a, bb); }
    void paddw(int d, int a, int bb) { rr(M1, P66, 0xFD, d, a, bb); }
    void pand(int d, int a, int bb) { rr(M1, P66, 0xDB, d, a, bb); }
    void pandn(int d, int a, int bb) { rr(M1, P66, 0xDF, d, a, bb); }   // ~a & b
    void por(int d, int a, int bb) { rr(M1, P66, 0xEB, d, a, bb); }
    void pxor(int d, int a, int bb) { rr(M1, P66, 0xEF, d, a, bb); }
    void pcmpgtd(int d, int a, int bb) { rr(M1, P66, 0x66, d, a, bb); }
    void pcmpeqd(int d, int a, int bb) { rr(M1, P66, 0x76, d, a, bb); }
    void pminsd(int d, int a, int bb) { rr(M2, P66, 0x39, d, a, bb); }
    void pmaxsd(int d, int a, int bb) { rr(M2, P66, 0x3D, d, a, bb); }
    void pminud(int d, int a, int bb) { rr(M2, P66, 0x3B, d, a, bb); }
    void pslld(int d, int s, int n) { rr(M1, P66, 0x72, 6, d, s); b({n}); }
    void psrld(int d, int s, int n) { rr(M1, P66, 0x72, 2, d, s); b({n}); }
    void psrad(int d, int s, int n) { rr(M1, P66, 0x72, 4, d, s); b({n}); }
    // float and double
    void addps(int d, int a, int bb) { rr(M1, NP, 0x58, d, a, bb); }
    void mulps_m(int d, int a, int disp) { m(M1, NP, 0x59, d, a, disp); }
    void addps_m(int d, int a, int disp) { m(M1, NP, 0x58, d, a, disp); }
    void subps_m(int d, int a, int disp) { m(M1, NP, 0x5C, d, a, disp); }
    void cvttps2dq(int d, int s) { rr(M1, PF3, 0x5B, d, 0, s); }
    void cvtdq2ps(int d, int s) { rr(M1, NP, 0x5B, d, 0, s); }
    void floorps(int d, int s) { rr(M3, P66, 0x08, d, 0, s); b({9}); }
    void clamp255(int y) { pxor(5, 5, 5); pmaxsd(y, y, 5); m(M2, P66, 0x39, y, y, F(k255)); }
    // y = vram-style lookup: base[idx]. Destroys mask.
    void gather(int d, int base, int idx, int mask) {
        pcmpeqd(mask, mask, mask);
        pxor(d, d, d);
        vex(M2, P66, d, mask, idx, base, 1);
        b({0x90, 0x04 | (d & 7) << 3, 0x80 | (idx & 7) << 3 | (base & 7)});   // scale 4
    }
    void ptr(int reg, int disp) { b({0x48 | ((reg >> 3) << 2) | 1, 0x8B, 0x80 | (reg & 7) << 3}); d32((u32)disp); }   // mov reg,[r8+disp]
    void movmsk(int y) { rr(M1, NP, 0x50, RAX, 0, y); }
    u8* jz() { b({0x85, 0xC0, 0x0F, 0x84}); d32(0); return p - 4; }   // test eax,eax ; jz
    u8* jnz() { b({0x0F, 0x85}); d32(0); return p - 4; }
    u8* jmp() { b({0xE9}); d32(0); return p - 4; }
    void here(u8* at) { const s32 rel = (s32)(p - (at + 4)); std::memcpy(at, &rel, 4); }
    // store tmp[val][lane] to vram[tmp[idx][lane]] for every lane set in tmp[mask]
    void scatter(int mask, int idx, int val) {
        get(0, mask); movmsk(0); b({0x89, 0xC1});   // ecx = lanes
        u8* const none = jz();
        for (int i = 0; i < 8; i++) {
            b({0xF7, 0xC1}); d32(1u << i);                 // test ecx, bit
            b({0x74, 18});                                 // jz over the three moves
            b({0x41, 0x8B, 0x80}); d32((u32)(T(idx) + 4 * i));   // mov eax,[idx]
            b({0x41, 0x8B, 0x98}); d32((u32)(T(val) + 4 * i));   // mov ebx,[val]
            b({0x41, 0x89, 0x1C, 0x81});                   // mov [r9+rax*4],ebx
        }
        here(none);
    }
};

// scratch slots
enum { MASK, L0, L1, L2, Z, DST, IDX, ZIDX, ZOLD, CR, CG, CB, CA, U, V, X0, X1, Y0, Y1, FU, FV, WA, WB, WC, WD,
       T00, T10, T01, T11, TEXEL, ZM, KEEP, RESULT, ZWORD, RB, GA };

void build(Emit& e, GsKey k) {
    const bool tri = !k.sprite;
    e.b({0x53, 0x56});                                   // push rbx, rsi
#ifdef GSJIT_WIN64
    e.b({0x49, 0x89, 0xC8});                             // mov r8, rcx
#else
    e.b({0x49, 0x89, 0xF8});                             // mov r8, rdi
#endif
    e.ptr(R9, F(vram));
    e.ptr(R10, F(fcol));
    e.ptr(R11, F(zcol));
    if (k.sprite && k.tme) e.ptr(RSI, F(uline));
    e.b({0x41, 0x8B, 0x90}); e.d32((u32)F(count));       // mov edx, count
    u8* const loop = e.p;

    e.b({0x41, 0x89, 0x90}); e.d32((u32)F(spill));       // mov spill, edx
    e.m(M2, P66, 0x58, 0, 0, F(spill));                  // vpbroadcastd
    e.m(M1, P66, 0x66, 0, 0, F(iota));                   // count > lane
    e.put(0, MASK);

    if (tri) {   // barycentric weights: exact integers in doubles, rounded once to float as the C++ code does
        for (int n = 0; n < 2; n++) {
            e.m(M1, P66, 0x5A, 0, 0, F(w) + n * 64);       // vcvtpd2ps xmm0, [w lo]
            e.m(M1, P66, 0x5A, 1, 0, F(w) + n * 64 + 32);  // vcvtpd2ps xmm1, [w hi]
            e.rr(M3, P66, 0x18, 0, 0, 1); e.b({1});        // vinsertf128 ymm0, ymm0, xmm1, 1
            e.mulps_m(0, 0, F(inv));
            e.put(0, L0 + n);
        }
        e.load(0, F(one)); e.subps_m(0, 0, Emit::T(L0)); e.subps_m(0, 0, Emit::T(L1)); e.put(0, L2);
    }

    const bool zaccess = k.ztest || k.zwrite;
    if (zaccess) {
        if (tri) {   // z = a.z + w1 * dzb + w2 * dzc in double, clamped, truncated to u32
            for (int half = 0; half < 2; half++) {
                const int y = half;   // ymm0, ymm1
                e.load(y, F(w) + 64 + half * 32);
                e.m(M1, P66, 0x59, y, y, F(dzb));
                e.m(M1, P66, 0x58, y, y, F(za));
                e.load(2, F(w) + 128 + half * 32);
                e.m(M1, P66, 0x59, 2, 2, F(dzc));
                e.rr(M1, P66, 0x58, y, y, 2);
                e.m(M1, P66, 0x5F, y, y, F(dzero));
                e.m(M1, P66, 0x5D, y, y, F(dmax));
                e.rr(M3, P66, 0x09, y, 0, y); e.b({9});   // vroundpd floor
                e.m(M1, P66, 0x5C, y, y, F(d2p31));
                e.rr(M1, PF2, 0xE6, y, 0, y);             // vcvtpd2dq xmm, ymm
            }
            e.rr(M3, P66, 0x38, 0, 0, 1); e.b({1});       // vinserti128
            e.m(M1, P66, 0xEF, 0, 0, F(k80000000));
        } else e.load(0, F(z));
        e.m(M2, P66, 0x3B, 0, 0, F(zmax));                // vpminud
        e.put(0, Z);
    }

    // destination
    e.rm(M1, PF3, 0x6F, 0, 0, R10, 0);                    // column offsets
    e.m(M1, P66, 0xFE, 0, 0, F(frow));
    e.m(M1, P66, 0xDB, 0, 0, F(kfffff));
    e.put(0, IDX);
    if (!k.nodst) {   // a gather is costly: skip it for plain opaque drawing
        e.gather(1, R9, 0, 2);
        e.put(1, DST);
    }
    if (k.date) {
        e.psrad(1, 1, 31);
        e.get(0, MASK);
        if (k.datm) e.pand(0, 0, 1); else e.pandn(0, 1, 0);
        e.put(0, MASK);
    }

    if (zaccess) {
        e.rm(M1, PF3, 0x6F, 0, 0, R11, 0);
        e.m(M1, P66, 0xFE, 0, 0, F(zrow));
        e.m(M1, P66, 0xDB, 0, 0, F(kfffff));
        e.put(0, ZIDX);
        e.gather(1, R9, 0, 2);
        e.put(1, ZOLD);
        if (k.ztest) {
            e.m(M1, P66, 0xDB, 1, 1, F(zmax));
            e.m(M1, P66, 0xEF, 1, 1, F(k80000000));       // old, biased for an unsigned compare
            e.get(2, Z);
            e.m(M1, P66, 0xEF, 2, 2, F(k80000000));
            e.get(0, MASK);
            if (k.zgreater) { e.pcmpgtd(3, 2, 1); e.pand(0, 0, 3); }
            else { e.pcmpgtd(3, 1, 2); e.pandn(0, 3, 0); }   // pass unless old > z
            e.put(0, MASK);
        }
    }
    e.get(0, MASK); e.movmsk(0);
    u8* const skip = e.jz();

    // vertex colour, one channel per register
    if (tri && k.gouraud) {
        for (int ch = 0; ch < 4; ch++) {
            e.get(0, L0); e.mulps_m(0, 0, F(ca) + ch * 32);
            e.get(1, L1); e.mulps_m(1, 1, F(cb) + ch * 32);
            e.addps(0, 0, 1);
            e.get(1, L2); e.mulps_m(1, 1, F(cc) + ch * 32);
            e.addps(0, 0, 1);
            e.addps_m(0, 0, F(half));
            e.cvttps2dq(0, 0);
            e.clamp255(0);
            e.put(0, CR + ch);
        }
    } else for (int ch = 0; ch < 4; ch++) { e.load(0, F(flat) + ch * 32); e.put(0, CR + ch); }

    if (k.tme) {
        auto weigh = [&](int y, int base) {   // l0 * [base] + l1 * [base+32] + l2 * [base+64]
            e.get(y, L0); e.mulps_m(y, y, base);
            e.get(3, L1); e.mulps_m(3, 3, base + 32);
            e.addps(y, y, 3);
            e.get(3, L2); e.mulps_m(3, 3, base + 64);
            e.addps(y, y, 3);
        };
        if (tri) {
            weigh(0, F(s));
            weigh(1, F(t));
            if (!k.fst) { weigh(2, F(q)); e.rr(M1, NP, 0x5E, 0, 0, 2); e.rr(M1, NP, 0x5E, 1, 1, 2); }
        } else {
            e.rm(M1, PF3, 0x6F, 0, 0, RSI, 0);   // u of the 8 pixels
            e.load(1, F(v));
        }
        auto wrap = [&](int y, int axis) {
            e.m(M2, P66, 0x3D, y, y, F(wrap) + axis * 128);        // max lo
            e.m(M2, P66, 0x39, y, y, F(wrap) + axis * 128 + 32);   // min hi
            e.m(M1, P66, 0xDB, y, y, F(wrap) + axis * 128 + 64);
            e.m(M1, P66, 0xEB, y, y, F(wrap) + axis * 128 + 96);
        };
        e.ptr(RAX, F(lin));
        if (!k.linear) {
            e.floorps(0, 0); e.cvttps2dq(0, 0); wrap(0, 0);
            e.floorps(1, 1); e.cvttps2dq(1, 1); wrap(1, 1);
            e.m(M2, P66, 0x40, 1, 1, F(lw));
            e.paddd(0, 0, 1);
            e.gather(2, RAX, 0, 3);
            e.put(2, TEXEL);
        } else {
            for (int axis = 0; axis < 2; axis++) {
                const int y = axis;
                e.subps_m(y, y, F(half));
                e.floorps(2, y); e.cvttps2dq(2, 2);          // integer part
                e.cvtdq2ps(3, 2);
                e.rr(M1, NP, 0x5C, 3, y, 3);                 // u - iu
                e.mulps_m(3, 3, F(sixteen));
                e.cvttps2dq(3, 3);
                e.put(3, FU + axis);
                e.m(M1, P66, 0xFE, 4, 2, F(k1));
                wrap(2, axis); wrap(4, axis);
                if (axis) { e.m(M2, P66, 0x40, 2, 2, F(lw)); e.m(M2, P66, 0x40, 4, 4, F(lw)); }
                e.put(2, axis ? Y0 : X0);
                e.put(4, axis ? Y1 : X1);
            }
            // All 8 pixels on texel centres (1:1 copies are): the filter returns the first texel, so fetch only that
            e.get(0, FU);
            e.m(M1, P66, 0xEB, 0, 0, Emit::T(FV));           // fu | fv
            e.rr(M2, P66, 0x17, 0, 0, 0);                    // vptest ymm0, ymm0
            u8* const blend = e.jnz();
            e.get(0, X0);
            e.m(M1, P66, 0xFE, 0, 0, Emit::T(Y0));
            e.gather(1, RAX, 0, 2);
            e.put(1, TEXEL);
            u8* const filtered = e.jmp();
            e.here(blend);
            for (int n = 0; n < 4; n++) {
                e.get(0, n & 1 ? X1 : X0);
                e.m(M1, P66, 0xFE, 0, 0, Emit::T(n & 2 ? Y1 : Y0));
                e.gather(1, RAX, 0, 2);
                e.put(1, T00 + n);
            }
            e.get(0, FU); e.get(1, FV);
            e.load(2, F(k16)); e.psubd(2, 2, 0);             // 16 - fu
            e.load(3, F(k16)); e.psubd(3, 3, 1);             // 16 - fv
            auto weight = [&](int a, int bb, int slot) {     // product, repeated in both halves of each lane
                e.pmulld(4, a, bb); e.pslld(5, 4, 16); e.por(4, 4, 5); e.put(4, slot);
            };
            weight(2, 3, WA); weight(0, 3, WB); weight(2, 1, WC); weight(0, 1, WD);
            e.pxor(2, 2, 2); e.pxor(3, 3, 3);                // rb and ga sums
            for (int n = 0; n < 4; n++) {
                e.get(0, T00 + n);
                e.m(M1, P66, 0xDB, 1, 0, F(k00ff00ff));
                e.psrld(0, 0, 8);
                e.m(M1, P66, 0xDB, 0, 0, F(k00ff00ff));
                e.m(M1, P66, 0xD5, 1, 1, Emit::T(WA + n)); e.paddw(2, 2, 1);
                e.m(M1, P66, 0xD5, 0, 0, Emit::T(WA + n)); e.paddw(3, 3, 0);
            }
            e.psrld(2, 2, 8);
            e.m(M1, P66, 0xDB, 2, 2, F(k00ff00ff));
            e.m(M1, P66, 0xDB, 3, 3, F(kff00ff00));
            e.por(2, 2, 3);
            e.put(2, TEXEL);
            e.here(filtered);
        }
        // texture function; alpha last because it replaces the vertex alpha the colours use
        for (int ch = 0; ch < 3; ch++) {
            e.get(0, TEXEL);
            if (ch) e.psrld(0, 0, 8 * ch);
            e.m(M1, P66, 0xDB, 0, 0, F(k255));
            if (k.tfx != 1) {
                e.m(M2, P66, 0x40, 0, 0, Emit::T(CR + ch));
                e.psrld(0, 0, 7);
                if (k.tfx >= 2) e.m(M1, P66, 0xFE, 0, 0, Emit::T(CA));
                e.m(M2, P66, 0x39, 0, 0, F(k255));
            }
            e.put(0, CR + ch);
        }
        if (k.tcc) {
            e.get(0, TEXEL); e.psrld(0, 0, 24);
            if (k.tfx == 0) { e.m(M2, P66, 0x40, 0, 0, Emit::T(CA)); e.psrld(0, 0, 7); }
            else if (k.tfx == 2) e.m(M1, P66, 0xFE, 0, 0, Emit::T(CA));
            e.m(M2, P66, 0x39, 0, 0, F(k255));
            e.put(0, CA);
        }
    }

    if (k.fog) {
        if (tri) {
            e.get(0, L0); e.mulps_m(0, 0, F(ff));
            e.get(1, L1); e.mulps_m(1, 1, F(ff) + 32); e.addps(0, 0, 1);
            e.get(1, L2); e.mulps_m(1, 1, F(ff) + 64); e.addps(0, 0, 1);
            e.addps_m(0, 0, F(half));
            e.cvttps2dq(0, 0);
            e.clamp255(0);
        } else e.load(0, F(fog));
        e.load(1, F(k255)); e.psubd(1, 1, 0);   // 255 - F
        for (int ch = 0; ch < 3; ch++) {
            e.get(2, CR + ch); e.pmulld(2, 2, 0);
            e.m(M2, P66, 0x40, 3, 1, F(fogc) + ch * 32);
            e.paddd(2, 2, 3);
            e.m(M1, P66, 0xFE, 2, 2, F(k255));
            e.psrld(2, 2, 8);
            e.put(2, CR + ch);
        }
    }

    // alpha test: MASK stays the lanes that write colour, ZM those that write depth
    e.get(0, MASK); e.put(0, ZM);
    if (k.ate && k.atst != 1) {
        e.get(1, CA);
        e.load(2, F(aref));
        const int m = k.atst;
        bool negate = false;   // ymm3 = pass, or its complement when negate
        if (m == 0) e.pxor(3, 3, 3);
        else if (m == 2) e.pcmpgtd(3, 2, 1);
        else if (m == 3) { e.pcmpgtd(3, 1, 2); negate = true; }
        else if (m == 4) e.pcmpeqd(3, 1, 2);
        else if (m == 5) { e.pcmpgtd(3, 2, 1); negate = true; }
        else if (m == 6) e.pcmpgtd(3, 1, 2);
        else { e.pcmpeqd(3, 1, 2); negate = true; }
        if (negate) { e.pcmpeqd(4, 4, 4); e.pxor(3, 3, 4); }
        e.pand(1, 0, 3);   // mask & pass
        if (k.afail == 0) { e.put(1, MASK); e.put(1, ZM); }
        else if (k.afail == 1) e.put(1, ZM);
        else if (k.afail == 2) e.put(1, MASK);
        else {
            e.put(1, ZM);
            e.pandn(3, 3, 0);                        // failed lanes keep destination alpha
            e.m(M1, P66, 0xDB, 3, 3, F(kff000000));
            e.put(3, KEEP);
        }
    }

    if (k.zwrite) {
        e.load(0, F(zmax));
        e.m(M1, P66, 0xDF, 0, 0, Emit::T(ZOLD));   // old & ~zmax
        e.m(M1, P66, 0xEB, 0, 0, Emit::T(Z));
        e.put(0, ZWORD);
        e.scatter(ZM, ZIDX, ZWORD);
    }

    if (k.abe) {   // ((A - B) * C >> 7) + D
        if (k.pabe) { e.get(5, CA); e.m(M1, P66, 0x66, 5, 5, F(k127)); e.put(5, GA); }   // lanes that blend
        if (k.c == 0) e.get(4, CA);
        else if (k.c == 2) e.load(4, F(fix));
        else if (k.f24) { e.load(4, F(k127)); e.m(M1, P66, 0xFE, 4, 4, F(k1)); }   // a 24-bit target's alpha reads as 1.0 (128)
        else { e.get(4, DST); e.psrld(4, 4, 24); }
        for (int ch = 0; ch < 3; ch++) {
            e.get(0, CR + ch);                                        // Cs
            e.get(1, DST); if (ch) e.psrld(1, 1, 8 * ch); e.m(M1, P66, 0xDB, 1, 1, F(k255));   // Cd
            e.pxor(2, 2, 2);
            auto term = [](u32 s) { return s == 0 ? 0 : s == 1 ? 1 : 2; };
            e.psubd(3, term(k.a), term(k.b));
            e.pmulld(3, 3, 4);
            e.psrad(3, 3, 7);
            e.paddd(3, 3, term(k.d));
            if (!k.clamp) e.m(M1, P66, 0xDB, 3, 3, F(k255));
            else { e.pmaxsd(3, 3, 2); e.m(M2, P66, 0x39, 3, 3, F(k255)); }
            if (k.pabe) { e.get(5, GA); e.rr(M3, P66, 0x4C, 3, 0, 3); e.b({5 << 4}); }   // vpblendvb: source unless blending
            e.put(3, CR + ch);
        }
    }

    // pack and merge with the destination
    e.get(0, CR);
    for (int ch = 1; ch < 4; ch++) { e.get(1, CR + ch); e.pslld(1, 1, 8 * ch); e.por(0, 0, 1); }
    if (k.fba) e.m(M1, P66, 0xEB, 0, 0, F(k80000000));
    e.load(1, F(fbmsk));
    if (k.f24) e.m(M1, P66, 0xEB, 1, 1, F(kff000000));
    else if (k.ate && k.atst != 1 && k.afail == 3) e.m(M1, P66, 0xEB, 1, 1, Emit::T(KEEP));
    if (!k.nodst) {
        e.pandn(0, 1, 0);                           // c & ~m
        e.m(M1, P66, 0xDB, 2, 1, Emit::T(DST));     // dst & m
        e.por(0, 0, 2);
    }
    e.put(0, RESULT);
    e.scatter(MASK, IDX, RESULT);

    e.here(skip);
    if (tri) for (int n = 0; n < 3; n++) for (int half = 0; half < 2; half++) {
        e.load(0, F(w) + n * 64 + half * 32);
        e.m(M1, P66, 0x58, 0, 0, F(wstep) + n * 32);
        e.store(0, F(w) + n * 64 + half * 32);
    }
    e.b({0x49, 0x83, 0xC2, 32, 0x49, 0x83, 0xC3, 32});   // add r10,32 ; add r11,32
    if (k.sprite && k.tme) e.b({0x48, 0x83, 0xC6, 32});  // add rsi,32
    e.b({0x83, 0xEA, 8, 0x0F, 0x8F});                    // sub edx,8 ; jg loop
    e.d32((u32)(s32)(loop - (e.p + 4)));
    e.b({0xC5, 0xF8, 0x77, 0x5E, 0x5B, 0xC3});           // vzeroupper ; pop rsi, rbx ; ret
}
#undef F
}

void GsSpan::constants() {
    for (int i = 0; i < 8; i++) {
        k1[i] = 1; k16[i] = 16; k127[i] = 127; k255[i] = 255; kffffff[i] = 0xFFFFFF; k80000000[i] = 0x80000000u;
        kff000000[i] = 0xFF000000u; k00ff00ff[i] = 0x00FF00FFu; kff00ff00[i] = 0xFF00FF00u; kfffff[i] = 0xFFFFF; iota[i] = i;
        half[i] = 0.5f; one[i] = 1.0f; sixteen[i] = 16.0f; f255[i] = 255.0f;
    }
    for (int i = 0; i < 4; i++) { dmax[i] = 4294967295.0; dzero[i] = 0; d2p31[i] = 2147483648.0; }
}

GsJit::GsJit() {
    if (!has_avx2()) return;
#ifdef _WIN32
    code = (u8*)VirtualAlloc(nullptr, CODE_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
    void* mem = mmap(nullptr, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    code = mem == MAP_FAILED ? nullptr : (u8*)mem;
#endif
}
GsJit::~GsJit() {
    if (!code) return;
#ifdef _WIN32
    VirtualFree(code, 0, MEM_RELEASE);
#else
    munmap(code, CODE_SIZE);
#endif
}
bool GsJit::full() const { return used + ROOM > CODE_SIZE; }
void GsJit::flush() { used = 0; map.clear(); }
GsSpanFn GsJit::get(GsKey key) {
    if (!code) return nullptr;
    const auto found = map.find(key.bits);
    if (found != map.end()) return found->second;
    if (full()) return nullptr;
    Emit e{code + used};
    build(e, key);
    const GsSpanFn fn = reinterpret_cast<GsSpanFn>(code + used);
    used = ((size_t)(e.p - code) + 63) & ~(size_t)63;
    map.emplace(key.bits, fn);
    return fn;
}
}
#else
namespace ps2 {
void GsSpan::constants() {}
GsJit::GsJit() {}
GsJit::~GsJit() {}
bool GsJit::full() const { return false; }
void GsJit::flush() {}
GsSpanFn GsJit::get(GsKey) { return nullptr; }
}
#endif
