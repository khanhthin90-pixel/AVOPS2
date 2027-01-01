// Emotion Engine: R5900 interpreter, COP0/TLB, FPU, MMI and a small VU0 macro subset.
#include "ps2.hpp"
#include <emmintrin.h>
namespace ps2 {
namespace {
constexpr u32 NOMAP = 0xFFFFFFFF, SPR = 0x80000000;
u64 sx(u32 v) { return (u64)(s64)(s32)v; }
float num(float v) {   // PS2 floats have no NaN/Inf/denormals
    u32 b; std::memcpy(&b, &v, 4);
    const u32 e = b & 0x7F800000;
    if (e == 0x7F800000) b = (b & 0x80000000) | 0x7F7FFFFF; else if (!e) b &= 0x80000000;
    std::memcpy(&v, &b, 4); return v;
}
}

// RAM and scratchpad are nearly every access a game makes: handle them here, leave the rest to the bus
namespace {
inline u8* direct(System* s, u32 pa) {
    if (pa <= 0x02000000 - 16) return s->ram.data() + pa;
    if (pa & SPR) return s->spr + (pa & 0x3FFF);
    return nullptr;
}
template <class T> inline T mread(System* s, u32 pa) {
    T v;
    if (const u8* p = direct(s, pa)) { std::memcpy(&v, p, sizeof v); return v; }
    if constexpr (sizeof(T) == 16) s->ee_read128(pa, v);
    else if constexpr (sizeof(T) == 8) v = s->ee_read64(pa);
    else v = (T)s->ee_read(pa, (int)sizeof(T));
    return v;
}
template <class T> inline void mwrite(System* s, u32 pa, const T& v) {
    if (u8* p = direct(s, pa)) { std::memcpy(p, &v, sizeof v); return; }
    if constexpr (sizeof(T) == 16) s->ee_write128(pa, v);
    else if constexpr (sizeof(T) == 8) s->ee_write64(pa, v);
    else s->ee_write(pa, (u32)v, (int)sizeof(T));
}
}

void Ee::bad(u32 i) {
    unknown[i & 0xFC00003F]++;
    // keep every field that selects the operation, drop register numbers
    const u32 op = i >> 26;
    const u32 key = op == 0 ? i & 0xFC00003F : op == 0x1C ? i & 0xFC0007FF : op == 1 ? i & 0xFC1F0000 : i & 0xFFE0003F;
    char msg[96];
    std::snprintf(msg, sizeof msg, "lenh EE chua ho tro: %08X", key);
    if (!sys->noted.count(msg)) {
        sys->note(msg);
        std::snprintf(msg, sizeof msg, "  lan dau tai PC=%08X, ma lenh=%08X", cur, i);
        sys->note(msg);
    }
}

void Ee::reset() {
    System* s = sys; const bool j = use_jit; *this = Ee{}; sys = s; use_jit = j;
    cop0[12] = 0x70400004; cop0[15] = 0x2E20;
    vmap.assign(1u << 20, NOMAP);
    for (u32 p = 0; p < 0x20000000; p += 0x1000) vmap[p >> 12] = p;   // low identity map until the kernel sets the TLB
    vf[0].f[3] = 1.0f;
}

// Deci2Call kputs (syscall 0x7C, a0 = 0x10) is the SDK's print to a development host. There is no
// host here, so show the text and return. PCSX2 (R5900OpcodeImpl.cpp) picks the same call out to log it.
void Ee::syscall_op() {
    const s32 v = (s32)r[3].w[0];
    const u32 no = (u32)(v < 0 ? -v : v) & 0xFF;
    calls[ncalls++ & 7] = {no, r[4].w[0], cur, r[31].w[0]};
    // A number far past the kernel table (games patch in up to 12Ch) means the program already went wrong.
    // Dump now: once the kernel takes over, the caller's registers and stack are gone.
    if ((v < 0 ? 0u - (u32)v : (u32)v) >= 0x140 && !bad_syscall) {
        bad_syscall = true;
        char m[128];
        std::snprintf(m, sizeof m, "syscall bat thuong v1=%08X tai %08X ra=%08X sp=%08X", r[3].w[0], cur, r[31].w[0], r[29].w[0]);
        sys->note(m);
        for (u32 k = ncalls > 8 ? ncalls - 8 : 0; k < ncalls; k++) {
            const Syscall& c = calls[k & 7];
            std::snprintf(m, sizeof m, "syscall %02X a0=%08X tai %08X ra=%08X", c.no, c.a0, c.pc, c.ra);
            sys->note(m);
        }
        fault_dump();
    }
    if (no != 0x7C || r[4].w[0] != 0x10) { exception(8, 0x180); return; }
    auto read = [&](u32 va, int size, u32& x) { u32 pa; if (!xlat(va, pa, false)) return false; x = sys->ee_read(pa, size); return true; };
    u32 p = 0, c = 0;
    std::string line;
    if (!read(r[5].w[0], 4, p)) return;
    for (int k = 0; k < 1024 && read(p + k, 1, c) && c; k++) sys->print(line, (char)c, "[EE]  ");
    if (!line.empty()) sys->print(line, '\n', "[EE]  ");
}

// Everything needed to trace a bad pointer back to its source, written once at the first fault
void Ee::fault_dump() {
    char b[200];
    auto line = [&](auto... args) { std::snprintf(b, sizeof b, args...); sys->tty += "[EMU] "; sys->tty += b; sys->tty += "\n"; };
    auto word = [&](u32 a) { u32 v = 0; const u32 p = a & 0x1FFFFFFF; if (p <= sys->ram.size() - 4) std::memcpy(&v, &sys->ram[p], 4); return v; };
    auto dump = [&](const char* name, u32 from, u32 words) {
        for (u32 a = from & ~15u, end = a + words * 4; a != end; a += 16)
            line("%s %08X: %08X %08X %08X %08X", name, a, word(a), word(a + 4), word(a + 8), word(a + 12));
    };
    line("===== THONG TIN LOI EE (hay gui toan bo) =====");
    line("JIT=%d SR=%08X Cause=%08X EPC=%08X (truoc ngoai le nay)", (int)use_jit, cop0[12], cop0[13], cop0[14]);
    for (u32 k = nexcs > 16 ? nexcs - 16 : 0; k < nexcs; k++) {
        const Exc& x = excs[k & 15];
        line("ngat/ngoai le code=%u tai %08X EPC cu=%08X SR=%08X v1=%08X", x.code, x.at, x.epc, x.status, x.v1);
    }
    for (u32 k = nhops > 512 ? nhops - 512 : 0; k < nhops; k++) {
        const Hop& h = hops[k & 511];
        line("nhay toi %08X ra=%08X v1=%08X sp=%08X", h.pc, h.ra, h.v1, h.sp);
    }
    for (int i = 0; i < 32; i += 4) line("r%02d=%08X %08X %08X %08X", i, r[i].w[0], r[i + 1].w[0], r[i + 2].w[0], r[i + 3].w[0]);
    for (int i = 0; i < 32; i += 4) {
        u32 v[4]; std::memcpy(v, &f[i], 16);
        line("f%02d=%08X %08X %08X %08X", i, v[0], v[1], v[2], v[3]);
    }
    dump("code", cur - 0x100, 80);
    dump("goi", r[31].w[0] - 0x80, 40);
    dump("stack", r[29].w[0], 48);
    for (int i = 2; i < 24; i++) {   // what the pointer-like registers point at
        const u32 a = r[i].w[0];
        if (a < 0x00100000 || a >= 0x02000000) continue;
        char name[8]; std::snprintf(name, sizeof name, "@r%02d", i);
        dump(name, a, 8);
    }
    if (sys->cd.disc.type) {   // the whole of RAM, so the fault can be traced without another run
        std::error_code ec;
        const auto path = std::filesystem::absolute("avops2_ram.bin", ec);
        std::ofstream out(path, std::ios::binary);
        out.write((const char*)sys->ram.data(), (std::streamsize)sys->ram.size());
        line(out ? "da ghi RAM: %s" : "khong ghi duoc RAM: %s", path.u8string().c_str());
    }
    line("===== HET THONG TIN LOI =====");
}

void Ee::exception(u32 code, u32 off) {
    excs[nexcs++ & 15] = {code, cur, cop0[14], cop0[12], r[3].w[0]};
    if (code != 0 && code != 8 && fault_count < 3) {
        char m[160];
        std::snprintf(m, sizeof m, "EE ngoai le code=%u pc=%08X bad=%08X ma lenh=%08X ra=%08X sp=%08X", code, cur, cop0[8], sys->ee_read(cur & 0x1FFFFFFF, 4), r[31].w[0], r[29].w[0]);
        sys->note(m);
        if (!fault_count) fault_dump();
    }
    if (code != 0 && code != 8) { fault_count++; if (first_fault.empty()) { char b[96]; std::snprintf(b, sizeof b, "code=%u pc=%08X bad=%08X ins=%08X", code, cur, cop0[8], sys->ee_read(cur & 0x1FFFFFFF, 4)); first_fault = b; } }
    u32& st = cop0[12];
    if (!(st & 2)) {
        cop0[14] = delay ? cur - 4 : cur;
        cop0[13] = (cop0[13] & ~0x80000000u) | (delay ? 0x80000000u : 0);
    } else if (off == 0) off = 0x180;
    cop0[13] = (cop0[13] & ~0x7Cu) | (code << 2);
    st |= 2;
    pc = ((st & 0x400000) ? 0xBFC00200 : 0x80000000) + off;
    npc = pc + 4;
    branch = false;
}

void Ee::check_irq() {
    u32& c = cop0[13];
    c &= ~0x0C00u;
    if (sys->intc_stat & sys->intc_mask) c |= 0x400;
    if ((sys->d_stat & (sys->d_stat >> 16) & 0x63FF) || (sys->d_stat & 0x8000)) c |= 0x800;
    const u32 st = cop0[12];
    if ((st & 0x10007) == 0x10001 && (st & c & 0x8C00)) {
        cur = pc; delay = branch;
        exception(0, 0x200);
    }
}

bool Ee::xlat(u32 va, u32& pa, bool store) {
    if (va - 0x80000000u < 0x40000000u) { pa = va & 0x1FFFFFFF; return true; }
    const u32 e = vmap[va >> 12];
    if (e != NOMAP) { pa = e + (va & 0xFFF); return true; }
    if (cop0[12] & 4) { pa = va & 0x1FFFFFFF; return true; }        // ERL: unmapped
    if ((va >> 14) == (0x70000000u >> 14)) { pa = SPR | (va & 0x3FFF); return true; }
    cop0[8] = va;
    cop0[10] = (va & 0xFFFFE000) | (cop0[10] & 0xFF);
    cop0[4] = (cop0[4] & 0xFF800000) | ((va >> 9) & 0x007FFFF0);
    // No matching entry is a refill (vector 000h); a matching entry without V is "invalid" (vector 180h)
    u32 off = 0;
    for (const Tlb& t : tlb)
        if ((t.hi | t.mask | t.lo0 | t.lo1) && !((t.hi ^ va) & ~(t.mask | 0x1FFF))) { off = 0x180; break; }
    exception(store ? 3 : 2, off);
    return false;
}

void Ee::map_tlb(int n, bool add) {
    const Tlb& t = tlb[n];
    const u32 full = t.mask | 0x1FFF, va = t.hi & ~full, size = (full + 1) / 2;
    auto set = [&](u32 v, bool valid, u32 pa) { vmap[v >> 12] = (add && valid) ? pa : (v < 0x20000000 ? v : NOMAP); };
    if (t.lo0 & SPR) {
        for (u32 o = 0; o < 0x4000; o += 0x1000) set(va + o, t.lo0 & 2, SPR | o);
        return;
    }
    for (int half = 0; half < 2; half++) {
        const u32 lo = half ? t.lo1 : t.lo0;
        if (!(lo & 2)) continue;
        const u32 pa = ((lo >> 6) << 12) & ~(size - 1) & 0x1FFFFFFF, v = va + half * size;
        for (u32 o = 0; o < size; o += 0x1000) set(v + o, true, pa + o);
    }
    if (add) return;
    for (int k = 0; k < 48; k++) {   // put back what other entries map in the range just cleared
        const Tlb& u = tlb[k];
        const u32 uf = u.mask | 0x1FFF;
        if (k != n && ((u.lo0 | u.lo1) & 2) && (u.hi & ~uf) <= (va | full) && va <= (u.hi | uf)) map_tlb(k, true);
    }
}

// A game's own idle thread: nothing but NOPs closed by "b" back to the first of them. Running it changes
// no register or memory, so only time needs to pass; interrupts are checked between calls to run().
static bool in_nop_loop(const u8* ram, u32 pc) {
    if (pc >= 0x02000000 - 64 || (pc & 3)) return false;   // kuseg addresses of main RAM only
    auto word = [&](u32 a) { u32 w; std::memcpy(&w, ram + a, 4); return w; };
    u32 at = pc;
    for (int k = 0; k < 8 && !word(at); k++) at += 4;
    u32 b = word(at);
    if (!b && at >= 4) return false;
    if ((b >> 16) != 0x1000 || (s16)b >= 0 || word(at + 4)) return false;   // at + 4 is the delay slot
    const u32 first = at + 4 + (u32)((s32)(s16)b * 4);
    if (first > pc || at - first > 32 || first >= at) return false;
    for (u32 a = first; a < at; a += 4) if (word(a)) return false;
    return true;
}

bool Ee::nop_loop_at(u32 at) const {
    if (at >= 0x02000000 - 64) return false;
    u32 w; std::memcpy(&w, sys->ram.data() + (at & ~3u), 4);
    return (!w || (w >> 16) == 0x1000) && in_nop_loop(sys->ram.data(), at);   // only a NOP or "b" can belong to that loop
}

void Ee::run(u32 n) {
    const u32 old = cop0[9];
    // The kernel idle thread is a do-nothing loop: let time pass without interpreting it
    u32 back = 0;
    std::memcpy(&back, &sys->ram[0x81FD8], 4);
    const bool idle = !branch && pc >= 0x00081FC0 && pc < 0x00081FE0 && back == 0x1000FFF9;
    if (!idle && use_jit) run_jit(n);
    else if (!idle) for (u32 k = 0; k < n; k++) {
        if (pc == 0x00082000 && !sys->boot_patched) sys->patch_boot();   // EELOAD entry
        if (!branch && System::tower_address(pc)) sys->tower_hook(pc);
        if (!branch && nop_loop_at(pc)) break;
        trace();
        step();
    }
    cop0[9] += n;
    if (cop0[11] - old - 1 < n) cop0[13] |= 0x8000;
}

void Ee::step() {
    cur = pc; delay = branch; branch = false;
    u32 pa;
    if (!xlat(cur, pa, false)) return;
    u32 i;
    if (pa < 0x02000000) std::memcpy(&i, &sys->ram[pa], 4); else i = sys->ee_read(pa, 4);
    pc = npc; npc += 4;

    const u32 op = i >> 26, rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31, sh = (i >> 6) & 31;
    const u32 uimm = i & 0xFFFF;
    const s64 simm = (s16)i;
    const u64 a = r[rs].d[0], b = r[rt].d[0];
    const u32 wa = (u32)a, wb = (u32)b, ea = wa + (u32)simm, btarget = cur + 4 + ((u32)simm << 2);
    auto set = [&](u32 n, u64 v) { if (n) r[n].d[0] = v; };
    auto set32 = [&](u32 n, u32 v) { set(n, sx(v)); };
    auto load = [&](int size) -> bool {
        if (!xlat(ea, pa, false)) return false;
        return (void)size, true;
    };

    switch (op) {
    case 0x00:
        switch (i & 63) {
        case 0x00: set32(rd, wb << sh); break;
        case 0x02: set32(rd, wb >> sh); break;
        case 0x03: set32(rd, (u32)((s32)wb >> sh)); break;
        case 0x04: set32(rd, wb << (wa & 31)); break;
        case 0x06: set32(rd, wb >> (wa & 31)); break;
        case 0x07: set32(rd, (u32)((s32)wb >> (wa & 31))); break;
        case 0x08: jump(wa, true); break;
        case 0x09: set(rd, cur + 8); jump(wa, true); break;
        case 0x0A: if (!b) set(rd, a); break;
        case 0x0B: if (b) set(rd, a); break;
        case 0x0C: syscall_op(); break;
        case 0x0D: exception(9, 0x180); break;
        case 0x0F: break;
        case 0x10: set(rd, hi.d[0]); break;
        case 0x11: hi.d[0] = a; break;
        case 0x12: set(rd, lo.d[0]); break;
        case 0x13: lo.d[0] = a; break;
        case 0x14: set(rd, b << (wa & 63)); break;
        case 0x16: set(rd, b >> (wa & 63)); break;
        case 0x17: set(rd, (u64)((s64)b >> (wa & 63))); break;
        case 0x18: case 0x19: {
            const u64 p = (i & 1) ? (u64)wa * wb : (u64)((s64)(s32)wa * (s32)wb);
            lo.d[0] = sx((u32)p); hi.d[0] = sx((u32)(p >> 32)); set(rd, lo.d[0]);
        } break;
        case 0x1A: {
            const s32 x = (s32)wa, y = (s32)wb;
            if (!y) { lo.d[0] = sx(x >= 0 ? 0xFFFFFFFF : 1); hi.d[0] = sx(x); }
            else if (wa == 0x80000000u && y == -1) { lo.d[0] = sx(wa); hi.d[0] = 0; }
            else { lo.d[0] = sx(x / y); hi.d[0] = sx(x % y); }
        } break;
        case 0x1B:
            if (wb) { lo.d[0] = sx(wa / wb); hi.d[0] = sx(wa % wb); }
            else { lo.d[0] = sx(0xFFFFFFFF); hi.d[0] = sx(wa); }
            break;
        case 0x20: case 0x21: set32(rd, wa + wb); break;
        case 0x22: case 0x23: set32(rd, wa - wb); break;
        case 0x24: set(rd, a & b); break;
        case 0x25: set(rd, a | b); break;
        case 0x26: set(rd, a ^ b); break;
        case 0x27: set(rd, ~(a | b)); break;
        case 0x28: set(rd, sa); break;
        case 0x29: sa = wa; break;
        case 0x2A: set(rd, (s64)a < (s64)b); break;
        case 0x2B: set(rd, a < b); break;
        case 0x2C: case 0x2D: set(rd, a + b); break;
        case 0x2E: case 0x2F: set(rd, a - b); break;
        case 0x30: if ((s64)a >= (s64)b) exception(13, 0x180); break;
        case 0x31: if (a >= b) exception(13, 0x180); break;
        case 0x32: if ((s64)a < (s64)b) exception(13, 0x180); break;
        case 0x33: if (a < b) exception(13, 0x180); break;
        case 0x34: if (a == b) exception(13, 0x180); break;
        case 0x36: if (a != b) exception(13, 0x180); break;
        case 0x38: set(rd, b << sh); break;
        case 0x3A: set(rd, b >> sh); break;
        case 0x3B: set(rd, (u64)((s64)b >> sh)); break;
        case 0x3C: set(rd, b << (sh + 32)); break;
        case 0x3E: set(rd, b >> (sh + 32)); break;
        case 0x3F: set(rd, (u64)((s64)b >> (sh + 32))); break;
        default: bad(i);
        }
        break;
    case 0x01: {
        const bool ge = (rt & 1), taken = ge ? (s64)a >= 0 : (s64)a < 0;
        if (rt == 0x18) sa = (wa ^ uimm) & 15;
        else if (rt == 0x19) sa = ((wa ^ uimm) & 7) * 2;
        else if (rt & 8) {   // TGEI TGEIU TLTI TLTIU TEQI - TNEI
            const u64 v = (u64)simm;
            bool trap = false;
            switch (rt) {
            case 0x08: trap = (s64)a >= simm; break;
            case 0x09: trap = a >= v; break;
            case 0x0A: trap = (s64)a < simm; break;
            case 0x0B: trap = a < v; break;
            case 0x0C: trap = a == v; break;
            case 0x0E: trap = a != v; break;
            default: bad(i);
            }
            if (trap) exception(13, 0x180);
        }
        else {
            if (rt & 16) set(31, cur + 8);
            if (rt & 2) likely(btarget, taken); else jump(btarget, taken);
        }
    } break;
    case 0x02: jump((cur & 0xF0000000) | ((i & 0x03FFFFFF) << 2), true); break;
    case 0x03: set(31, cur + 8); jump((cur & 0xF0000000) | ((i & 0x03FFFFFF) << 2), true); break;
    case 0x04: jump(btarget, a == b); break;
    case 0x05: jump(btarget, a != b); break;
    case 0x06: jump(btarget, (s64)a <= 0); break;
    case 0x07: jump(btarget, (s64)a > 0); break;
    case 0x08: case 0x09: set32(rt, ea); break;
    case 0x0A: set(rt, (s64)a < simm); break;
    case 0x0B: set(rt, a < (u64)simm); break;
    case 0x0C: set(rt, a & uimm); break;
    case 0x0D: set(rt, a | uimm); break;
    case 0x0E: set(rt, a ^ uimm); break;
    case 0x0F: set32(rt, uimm << 16); break;
    case 0x10: cop0_op(i); break;
    case 0x11: cop1_op(i); break;
    case 0x12: cop2_op(i); break;
    case 0x14: likely(btarget, a == b); break;
    case 0x15: likely(btarget, a != b); break;
    case 0x16: likely(btarget, (s64)a <= 0); break;
    case 0x17: likely(btarget, (s64)a > 0); break;
    case 0x18: case 0x19: set(rt, a + (u64)simm); break;
    case 0x1A: case 0x1B: {   // LDL / LDR
        if (!load(8)) break;
        const u64 w = mread<u64>(sys, pa & ~7u); const u32 n = (ea & 7) * 8;
        if (op == 0x1A) set(rt, (b & (0x00FFFFFFFFFFFFFFull >> n)) | (w << (56 - n)));
        else set(rt, n ? (b & (~0ull << (64 - n))) | (w >> n) : w);
    } break;
    case 0x1C: mmi(i); break;
    case 0x1E: if (load(16)) { Q q; q = mread<Q>(sys, pa & ~15u); if (rt) r[rt] = q; } break;
    case 0x1F: if (xlat(ea, pa, true)) mwrite<Q>(sys, pa & ~15u, r[rt]); break;
    case 0x20: if (load(1)) set(rt, (u64)(s64)(s8)mread<u8>(sys, pa)); break;
    case 0x21: if (load(2)) set(rt, (u64)(s64)(s16)mread<u16>(sys, pa)); break;
    case 0x23:
        if ((i & 0xFFE0FFFF) == 0x8C800040 && sys->skip_fmv && !delay && (cur & 0x1FFFFFFF) < 0x02000000 - 12) {
            u32 n1, n2;
            std::memcpy(&n1, &sys->ram[(cur & 0x01FFFFFC) + 4], 4); std::memcpy(&n2, &sys->ram[(cur & 0x01FFFFFC) + 8], 4);
            if (n1 == 0x03E00008 && n2 == (0x8C020000 | (rt << 21))) {
                sys->note("bo qua video: sceMpegIsEnd tra ve 1 (chua co IPU)");
                set(2, 1); pc = r[31].w[0]; npc = pc + 4;
                break;
            }
        }
        if (load(4)) set32(rt, mread<u32>(sys, pa));
        break;
    case 0x24: if (load(1)) set(rt, (u8)mread<u8>(sys, pa)); break;
    case 0x25: if (load(2)) set(rt, (u16)mread<u16>(sys, pa)); break;
    case 0x27: if (load(4)) set(rt, (u32)mread<u32>(sys, pa)); break;
    case 0x22: case 0x26: {
        if (!load(4)) break;
        const u32 w = mread<u32>(sys, pa & ~3u), n = (ea & 3) * 8;
        if (op == 0x22) set32(rt, (wb & (0x00FFFFFFu >> n)) | (w << (24 - n)));
        else if (!n) set32(rt, w);
        else set(rt, (r[rt].d[0] & 0xFFFFFFFF00000000ull) | ((wb & (0xFFFFFFFFu << (32 - n))) | (w >> n)));
    } break;
    case 0x28: if (xlat(ea, pa, true)) mwrite<u8>(sys, pa, (u8)wb); break;
    case 0x29: if (xlat(ea, pa, true)) mwrite<u16>(sys, pa, (u16)wb); break;
    case 0x2B: if (xlat(ea, pa, true)) mwrite<u32>(sys, pa, wb); break;
    case 0x2A: case 0x2E: {
        if (!xlat(ea, pa, true)) break;
        const u32 w = mread<u32>(sys, pa & ~3u), n = (ea & 3) * 8;
        const u32 v = op == 0x2A ? (w & (n == 24 ? 0 : 0xFFFFFF00u << n)) | (wb >> (24 - n))
                                 : (w & (n ? 0xFFFFFFFFu >> (32 - n) : 0)) | (wb << n);
        mwrite<u32>(sys, pa & ~3u, v);
    } break;
    case 0x2C: case 0x2D: {   // SDL / SDR
        if (!xlat(ea, pa, true)) break;
        const u64 w = mread<u64>(sys, pa & ~7u); const u32 n = (ea & 7) * 8;
        const u64 v = op == 0x2C ? (w & (n == 56 ? 0 : ~0ull << (n + 8))) | (b >> (56 - n))
                                 : (w & (n ? ~0ull >> (64 - n) : 0)) | (b << n);
        mwrite<u64>(sys, pa & ~7u, v);
    } break;
    case 0x2F: case 0x33: break;   // CACHE, PREF
    case 0x31: if (load(4)) { const u32 v = mread<u32>(sys, pa); std::memcpy(&f[rt], &v, 4); } break;
    case 0x39: if (xlat(ea, pa, true)) { u32 v; std::memcpy(&v, &f[rt], 4); mwrite<u32>(sys, pa, v); } break;
    case 0x36: if (load(16)) { Q q; q = mread<Q>(sys, pa & ~15u); if (rt) vf[rt] = q; } break;
    case 0x3E: if (xlat(ea, pa, true)) mwrite<Q>(sys, pa & ~15u, vf[rt]); break;
    case 0x37: if (load(8)) set(rt, mread<u64>(sys, pa)); break;
    case 0x3F: if (xlat(ea, pa, true)) mwrite<u64>(sys, pa, b); break;
    default: bad(i);
    }
}

void Ee::cop0_op(u32 i) {
    const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31;
    if (rd == 25 && (rs == 0 || rs == 4)) {
        // Games time their frames with these (GTA Vice City: CTimer). Both count EE cycles here, whatever event is selected.
        if (!(i & 1)) { if (rs == 4) pccr = r[rt].w[0]; else if (rt) r[rt].d[0] = sx(pccr); }
        else {
            u32& base = pcr_base[(i >> 1) & 1];
            if (rs == 4) base = cop0[9] - r[rt].w[0]; else if (rt) r[rt].d[0] = sx(cop0[9] - base);
        }
    }
    else if (rs == 0) {
        u32 v = cop0[rd];
        if (rd == 12) { if (cur == di_shadow) v |= 0x10000; di_shadow = 1; }
        if (rt) r[rt].d[0] = sx(v);
    }
    else if (rs == 4) {
        const u32 v = r[rt].w[0];
        if (rd == 11) cop0[13] &= ~0x8000u;
        if (rd != 15) cop0[rd] = v;
    } else if (rs == 8) {
        const bool cond = ((~sys->d_pcr | sys->d_stat) & 0x3FF) == 0x3FF;
        const bool taken = (rt & 1) ? cond : !cond;
        const u32 t = cur + 4 + ((u32)(s32)(s16)i << 2);
        if (rt & 2) likely(t, taken); else jump(t, taken);
    } else if (rs == 16) {
        switch (i & 63) {
        case 0x01: { const Tlb& t = tlb[cop0[0] % 48]; cop0[5] = t.mask; cop0[10] = t.hi; cop0[2] = t.lo0; cop0[3] = t.lo1; } break;
        case 0x02: case 0x06: {
            const u32 n = (i & 63) == 2 ? cop0[0] % 48 : cop0[6] + (u32)(sys->frames + cop0[9]) % (48 - cop0[6] % 48);
            const u32 k = n % 48;
            map_tlb(k, false);
            tlb[k] = {cop0[5], cop0[10], cop0[2], cop0[3]};
            map_tlb(k, true);
        } break;
        case 0x08:
            cop0[0] = 0x80000000;
            for (u32 n = 0; n < 48; n++)
                if (!((tlb[n].hi ^ cop0[10]) & ~(tlb[n].mask | 0x1FFF))) { cop0[0] = n; break; }
            break;
        case 0x18: {
            u32& st = cop0[12];
            if (st & 4) { pc = cop0[30]; st &= ~4u; } else { pc = cop0[14]; st &= ~2u; }
            npc = pc + 4; branch = false;
        } break;
        case 0x38: if ((cop0[12] & 0x20006) || !(cop0[12] & 0x18)) cop0[12] |= 0x10000; break;
        case 0x39:   // DI takes effect one instruction late. ExecPS2 in the kernel does "di; mfc0 k0, Status;
                     // ori; mtc0 k0, Status", so EIE survives and the new program starts with interrupts on.
            if ((cop0[12] & 0x20006) || !(cop0[12] & 0x18)) {
                if ((cop0[12] & 0x10000) && !delay) di_shadow = cur + 4;
                cop0[12] &= ~0x10000u;
            }
            break;
        default: bad(i);
        }
    } else bad(i);
}

void Ee::cop1_op(u32 i) {
    const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, fs = (i >> 11) & 31, fd = (i >> 6) & 31;
    u32 v;
    switch (rs) {
    case 0: std::memcpy(&v, &f[fs], 4); if (rt) r[rt].d[0] = sx(v); break;
    case 2: if (rt) r[rt].d[0] = fs == 31 ? fcr31 : fs == 0 ? 0x2E00 : 0; break;
    case 4: v = r[rt].w[0]; std::memcpy(&f[fs], &v, 4); break;
    case 6: if (fs == 31) fcr31 = r[rt].w[0]; break;
    case 8: {
        const bool cond = fcr31 & 0x800000, taken = (rt & 1) ? cond : !cond;
        const u32 t = cur + 4 + ((u32)(s32)(s16)i << 2);
        if (rt & 2) likely(t, taken); else jump(t, taken);
    } break;
    case 16: {
        const float a = num(f[fs]), b = num(f[rt]);
        auto cmp = [&](bool c) { fcr31 = c ? fcr31 | 0x800000 : fcr31 & ~0x800000u; };
        switch (i & 63) {
        case 0x00: f[fd] = num(a + b); break;
        case 0x01: f[fd] = num(a - b); break;
        case 0x02: f[fd] = num(a * b); break;
        case 0x03: f[fd] = b != 0 ? num(a / b) : num(std::copysign(3.4028235e38f, a * (std::signbit(b) ? -1 : 1))); break;
        case 0x04: f[fd] = num(std::sqrt(std::fabs(b))); break;
        case 0x05: f[fd] = std::fabs(a); break;
        case 0x06: f[fd] = f[fs]; break;
        case 0x07: f[fd] = -a; break;
        case 0x16: f[fd] = num(a / std::sqrt(std::fabs(b))); break;
        case 0x18: facc = num(a + b); break;
        case 0x19: facc = num(a - b); break;
        case 0x1A: facc = num(a * b); break;
        case 0x1C: f[fd] = num(facc + a * b); break;
        case 0x1D: f[fd] = num(facc - a * b); break;
        case 0x1E: facc = num(facc + a * b); break;
        case 0x1F: facc = num(facc - a * b); break;
        case 0x24: { const s32 n = a >= 2147483520.f ? 0x7FFFFFFF : a <= -2147483648.f ? INT32_MIN : (s32)a; std::memcpy(&f[fd], &n, 4); } break;
        case 0x28: f[fd] = std::max(a, b); break;
        case 0x29: f[fd] = std::min(a, b); break;
        case 0x30: cmp(false); break;
        case 0x32: cmp(a == b); break;
        case 0x34: cmp(a < b); break;
        case 0x36: cmp(a <= b); break;
        default: bad(i);
        }
    } break;
    case 20: if ((i & 63) == 0x20) { s32 n; std::memcpy(&n, &f[fs], 4); f[fd] = (float)n; } else bad(i); break;
    default: bad(i);
    }
}

// VU0 macro FMAC, four lanes at once (lane 0 = x)
static const u8 MACRO_REV4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};   // lane order <-> dest (x = 8)
static __m128 num4(__m128i b) {   // num() for four lanes
    const __m128i e = _mm_and_si128(b, _mm_set1_epi32(0x7F800000));
    const __m128i zero = _mm_cmpeq_epi32(e, _mm_setzero_si128()), top = _mm_cmpeq_epi32(e, _mm_set1_epi32(0x7F800000));
    b = _mm_andnot_si128(_mm_and_si128(zero, _mm_set1_epi32(0x7FFFFFFF)), b);
    b = _mm_or_si128(b, _mm_and_si128(top, _mm_set1_epi32(0x007FFFFF)));
    b = _mm_andnot_si128(_mm_and_si128(top, _mm_set1_epi32(0x00800000)), b);
    return _mm_castsi128_ps(b);
}
static __m128i dest_lanes(u32 dest) {
    return _mm_cmpgt_epi32(_mm_and_si128(_mm_set1_epi32((int)dest), _mm_set_epi32(1, 2, 4, 8)), _mm_setzero_si128());
}
// MAC flags of a result, same layout as in vu.cpp, and the status flags that follow from them
static void macro_flags(u32* vctl, __m128 z, u32 dest) {
    const __m128 zero = _mm_setzero_ps(), m = _mm_and_ps(z, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)));
    const u32 sign = MACRO_REV4[_mm_movemask_ps(z)] & dest;
    const u32 zer = MACRO_REV4[_mm_movemask_ps(_mm_cmpeq_ps(z, zero))] & dest;
    const u32 und = MACRO_REV4[_mm_movemask_ps(_mm_and_ps(_mm_cmplt_ps(m, _mm_set1_ps(1.1754943508222875e-38f)), _mm_cmpneq_ps(z, zero)))] & dest;
    const u32 ovf = MACRO_REV4[_mm_movemask_ps(_mm_cmpgt_ps(m, _mm_set1_ps(3.4028234663852886e38f)))] & dest;
    const u32 zz = zer | und, mac = zz | sign << 4 | und << 8 | ovf << 12;
    const u32 st = (zz ? 1 : 0) | (sign ? 2 : 0) | (und ? 4 : 0) | (ovf ? 8 : 0);
    vctl[17] = mac;
    vctl[16] = (vctl[16] & 0xFF0) | st | (st << 6);
}

// VU0 macro mode
void Ee::cop2_op(u32 i) {
    const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31, fd = (i >> 6) & 31;
    if (rs == 1) { if (rt) r[rt] = vf[rd]; return; }
    if (rs == 5) { if (rd) vf[rd] = r[rt]; return; }
    if (rs == 2) { if (rt) r[rt].d[0] = sx(rd < 16 ? vi[rd] : vctl[rd]); return; }
    if (rs == 6) {
        if (rd && rd < 16) vi[rd] = (u16)r[rt].w[0];
        else if (rd == 16) vctl[16] = (vctl[16] & 0x3F) | (r[rt].w[0] & 0xFC0);   // only the sticky bits
        else if (rd && rd != 17) vctl[rd] = r[rt].w[0];                            // MAC is read only
        if (rd == 31) sys->vu_run(1, (s32)((r[rt].w[0] & 0x7FF) * 8));   // CMSAR1 starts VU1
        return;
    }
    if (rs == 8) { const u32 t = cur + 4 + ((u32)(s32)(s16)i << 2); if (rt & 2) likely(t, !(rt & 1)); else jump(t, !(rt & 1)); return; }
    if (!(rs & 16)) { bad(i); return; }
    const u32 dest = (i >> 21) & 15, fn = i & 63, ft = rt, fs = rd, fsf = (i >> 21) & 3, ftf = (i >> 23) & 3;
    const bool special2 = fn >= 0x3C;
    const u32 code = special2 ? (i & 3) | (((i >> 6) & 31) << 2) : fn;
    const Q s = vf[fs], t = vf[ft], a = acc;
    float q, imm;
    std::memcpy(&q, &vctl[22], 4); std::memcpy(&imm, &vctl[21], 4);
    auto store = [&](u32 reg, const Q& v) { if (reg) for (int c = 0; c < 4; c++) if (dest & (8 >> c)) vf[reg].w[c] = v.w[c]; };

    // Arithmetic, shared by the register and accumulator forms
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
    if (op != NONE) {
        auto load = [](const Q& v) { return _mm_loadu_si128((const __m128i*)v.w); };
        const __m128 x = num4(load(s));
        const __m128 y = num4(src == BC ? _mm_set1_epi32((int)t.w[code & 3]) : src == VEC ? load(t) : _mm_set1_epi32((int)vctl[src == QREG ? 22 : 21]));
        __m128 z;
        switch (op) {
        case ADD: z = _mm_add_ps(x, y); break;
        case SUB: z = _mm_sub_ps(x, y); break;
        case MUL: z = _mm_mul_ps(x, y); break;
        case MADD: z = _mm_add_ps(_mm_castsi128_ps(load(a)), _mm_mul_ps(x, y)); break;
        case MSUB: z = _mm_sub_ps(_mm_castsi128_ps(load(a)), _mm_mul_ps(x, y)); break;
        case MAX: z = _mm_max_ps(y, x); break;
        default: z = _mm_min_ps(y, x); break;
        }
        if (op != MAX && op != MIN) macro_flags(vctl, z, dest);
        Q* to = special2 ? &acc : fd ? &vf[fd] : nullptr;
        if (to) {
            const __m128i mask = dest_lanes(dest), v = _mm_castps_si128(num4(_mm_castps_si128(z)));
            _mm_storeu_si128((__m128i*)to->w, _mm_or_si128(_mm_and_si128(mask, v), _mm_andnot_si128(mask, load(*to))));
        }
        return;
    }
    if (code == 0x2E) {   // OPMSUB / OPMULA
        Q out{};
        float raw[4] = {0, 0, 0, 0};
        for (int c = 0; c < 3; c++) {
            const float p = num(s.f[(c + 1) % 3]) * num(t.f[(c + 2) % 3]);
            raw[c] = special2 ? p : num(a.f[c]) - p;
            out.f[c] = num(raw[c]);
        }
        macro_flags(vctl, _mm_loadu_ps(raw), 14);
        if (special2) for (int c = 0; c < 3; c++) acc.w[c] = out.w[c]; else store(fd, out);
        return;
    }
    if (!special2 && (code == 0x38 || code == 0x39)) {   // VCALLMS / VCALLMSR
        sys->vu_run(0, (s32)((code == 0x38 ? (i >> 6) & 0x7FFF : vctl[27] & 0xFFFF) * 8));
        return;
    }
    if (!special2) {
        auto ireg = [&](u32 reg, u32 v) { if (reg & 15) vi[reg & 15] = (u16)v; };
        switch (code) {
        case 0x30: ireg(fd, vi[fs & 15] + vi[ft & 15]); break;
        case 0x31: ireg(fd, vi[fs & 15] - vi[ft & 15]); break;
        case 0x32: ireg(ft, vi[fs & 15] + ((s32)(fd << 27) >> 27)); break;
        case 0x34: ireg(fd, vi[fs & 15] & vi[ft & 15]); break;
        case 0x35: ireg(fd, vi[fs & 15] | vi[ft & 15]); break;
        default: bad(i);
        }
        return;
    }
    u8* mem = sys->vu.data() + 0x4000;
    Q out{};
    auto quad = [&](u32 index, bool write, const Q& v) {
        u8* p = mem + ((index * 16u) & 0xFF0);
        for (int c = 0; c < 4; c++) if (dest & (8 >> c)) { if (write) std::memcpy(p + c * 4, &v.w[c], 4); else std::memcpy(&out.w[c], p + c * 4, 4); }
    };
    static const float scale[4] = {1, 16, 4096, 32768};
    if (code >= 0x10 && code < 0x14) { for (int c = 0; c < 4; c++) out.f[c] = (float)s.sw[c] / scale[code & 3]; store(ft, out); return; }
    if (code >= 0x14 && code < 0x18) {
        for (int c = 0; c < 4; c++) out.sw[c] = (s32)std::clamp((double)num(s.f[c]) * scale[code & 3], -2147483648.0, 2147483647.0);
        store(ft, out); return;
    }
    switch (code) {
    case 0x1D: for (int c = 0; c < 4; c++) out.f[c] = std::fabs(s.f[c]); store(ft, out); break;
    case 0x1F: {
        // integer compare as in CLIPw on VU1: the PS2 has no NaN, so huge values must still clip
        const s32 w = (s32)((t.w[3] & 0x7F800000) ? t.w[3] & 0x7FFFFFFF : 0x007FFFFF);
        u32 flags = 0;
        for (int c = 0; c < 3; c++) flags |= (u32)((s32)s.w[c] > w) << (2 * c) | (u32)((s32)(s.w[c] ^ 0x80000000u) > w) << (2 * c + 1);
        vctl[18] = ((vctl[18] << 6) | flags) & 0xFFFFFF;
    } break;
    case 0x2F: case 0x3B: break;   // NOP, WAITQ
    case 0x30: store(ft, s); break;
    case 0x31: for (int c = 0; c < 4; c++) out.w[c] = s.w[(c + 1) & 3]; store(ft, out); break;
    case 0x34: quad(vi[fs & 15], false, out); store(ft, out); if (fs & 15) vi[fs & 15]++; break;
    case 0x35: quad(vi[ft & 15], true, s); if (ft & 15) vi[ft & 15]++; break;
    case 0x36: if (fs & 15) vi[fs & 15]--; quad(vi[fs & 15], false, out); store(ft, out); break;
    case 0x37: if (ft & 15) vi[ft & 15]--; quad(vi[ft & 15], true, s); break;
    case 0x38: case 0x39: case 0x3A: {   // DIV, SQRT, RSQRT
        const float num_ = code == 0x39 ? 1 : num(s.f[fsf]), den = num(t.f[ftf]);
        const bool neg_root = code != 0x38 && (t.w[ftf] >> 31) && den != 0;
        u32 st = neg_root ? 0x10 : 0, bits = 0;
        float res;
        if (code != 0x39 && den == 0) {   // the largest value, with the sign of the quotient
            bits = ((s.w[fsf] ^ (code == 0x38 ? t.w[ftf] : 0)) & 0x80000000u) | 0x7F7FFFFF;
            st = (code == 0x38) == (num_ == 0) ? 0x10 : 0x20;
        } else {
            res = code == 0x38 ? num_ / den : code == 0x39 ? std::sqrt(std::fabs(den)) : num_ / std::sqrt(std::fabs(den));
            const float clamped = num(res);
            std::memcpy(&bits, &clamped, 4);
        }
        vctl[22] = bits;
        vctl[16] = (vctl[16] & ~0x30u) | st | (st << 6);
    } break;
    case 0x3C: if (ft & 15) vi[ft & 15] = (u16)s.w[fsf]; break;
    case 0x3D: for (int c = 0; c < 4; c++) out.sw[c] = (s16)vi[fs & 15]; store(ft, out); break;
    case 0x3E: { u32 v = 0; const u8* p = mem + ((vi[fs & 15] * 16u) & 0xFF0); for (int c = 0; c < 4; c++) if (dest & (8 >> c)) std::memcpy(&v, p + c * 4, 4); if (ft & 15) vi[ft & 15] = (u16)v; } break;
    case 0x3F: { Q v{}; for (int c = 0; c < 4; c++) v.w[c] = vi[ft & 15]; quad(vi[fs & 15], true, v); } break;
    case 0x40: case 0x41: for (int c = 0; c < 4; c++) out.w[c] = vctl[20]; if (code == 0x40) vctl[20] = 0x3F800000 | ((vctl[20] * 0x41C64E6D + 12345) & 0x7FFFFF); store(ft, out); break;
    case 0x42: vctl[20] = 0x3F800000 | (s.w[fsf] & 0x7FFFFF); break;
    case 0x43: vctl[20] = 0x3F800000 | ((vctl[20] ^ s.w[fsf]) & 0x7FFFFF); break;
    default: bad(i);
    }
}

// 128-bit multimedia instructions. Behaviour cross-checked against the PCSX2 interpreter (pcsx2/MMI.cpp).
void Ee::mmi(u32 i) {
    const u32 rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31, sh = (i >> 6) & 31, fn = i & 63;
    const Q a = r[rs], b = r[rt];
    Q d{};
    auto put = [&] { if (rd) r[rd] = d; };
    auto clip = [](s64 v, s64 lo_, s64 hi_) { return v < lo_ ? lo_ : v > hi_ ? hi_ : v; };
    // Halfword products fill LO/HI in the order LO0 LO1 HI0 HI1 LO2 LO3 HI2 HI3; rd takes LO0 HI0 LO2 HI2
    auto lane = [&](int k) -> u32& { return ((k & 2) ? hi : lo).w[(k >> 2) * 2 + (k & 1)]; };
    auto evens = [&] { for (int k = 0; k < 2; k++) { d.w[2 * k] = lo.w[2 * k]; d.w[2 * k + 1] = hi.w[2 * k]; } put(); };
    auto prod = [&](int k) { return (u32)((s32)a.sh[k] * b.sh[k]); };
    // 32x32 multiply(-accumulate) on words 0 and 2
    auto mulw = [&](bool sign) {
        for (int k = 0; k < 2; k++) {
            const u64 p = sign ? (u64)((s64)a.sw[2 * k] * b.sw[2 * k]) : (u64)a.w[2 * k] * b.w[2 * k];
            lo.d[k] = sx((u32)p); hi.d[k] = sx((u32)(p >> 32)); d.d[k] = p;
        }
        put();
    };
    // PMADDW / PMSUBW, including the hardware quirk in how HI is rounded
    auto maddw = [&](bool sub) {
        for (int k = 0; k < 2; k++) {
            const int s = 2 * k;
            const s64 p = (s64)a.sw[s] * b.sw[s];
            const s64 high = (s64)((u64)(s64)hi.sw[s] << 32);
            s64 t = sub ? high - p : high + p;
            if (!sub && k == 0 && ((b.w[0] & 0x7FFFFFFF) == 0 || (b.w[0] & 0x7FFFFFFF) == 0x7FFFFFFF) && a.w[0] != b.w[0]) t += 0x70000000;
            const u32 l = sub ? lo.w[s] - (u32)p : lo.w[s] + (u32)p;
            const u32 h = (u32)(s32)(t / 4294967295LL);
            lo.d[k] = sx(l); hi.d[k] = sx(h);
            d.w[s] = l; d.w[s + 1] = h;
        }
        put();
    };
    switch (fn) {
    case 0x00: case 0x01: case 0x20: case 0x21: {
        const int k = fn >= 0x20;
        const u64 p = fn & 1 ? (u64)a.w[0] * b.w[0] : (u64)((s64)a.sw[0] * b.sw[0]);
        const u64 t = (((u64)hi.w[k * 2] << 32) | lo.w[k * 2]) + p;
        lo.d[k] = sx((u32)t); hi.d[k] = sx((u32)(t >> 32)); if (rd) r[rd].d[0] = lo.d[k];
    } return;
    case 0x04:
        for (int k = 0; k < 2; k++) {
            u32 v = a.w[k]; if (v & 0x80000000u) v = ~v;
            u32 n = 0; while (n < 32 && !(v & (0x80000000u >> n))) n++;
            d.w[k] = n - 1;
        }
        if (rd) r[rd].d[0] = d.d[0];
        return;
    case 0x10: if (rd) r[rd].d[0] = hi.d[1]; return;
    case 0x11: hi.d[1] = a.d[0]; return;
    case 0x12: if (rd) r[rd].d[0] = lo.d[1]; return;
    case 0x13: lo.d[1] = a.d[0]; return;
    case 0x18: case 0x19: {
        const u64 p = fn & 1 ? (u64)a.w[0] * b.w[0] : (u64)((s64)a.sw[0] * b.sw[0]);
        lo.d[1] = sx((u32)p); hi.d[1] = sx((u32)(p >> 32)); if (rd) r[rd].d[0] = lo.d[1];
    } return;
    case 0x1A:
        if (b.w[0] && !(a.w[0] == 0x80000000u && b.sw[0] == -1)) { lo.d[1] = sx(a.sw[0] / b.sw[0]); hi.d[1] = sx(a.sw[0] % b.sw[0]); }
        else { lo.d[1] = sx(b.w[0] ? a.w[0] : a.sw[0] >= 0 ? 0xFFFFFFFF : 1); hi.d[1] = sx(b.w[0] ? 0 : a.w[0]); }
        return;
    case 0x1B:
        if (b.w[0]) { lo.d[1] = sx(a.w[0] / b.w[0]); hi.d[1] = sx(a.w[0] % b.w[0]); }
        else { lo.d[1] = sx(0xFFFFFFFF); hi.d[1] = sx(a.w[0]); }
        return;
    case 0x30:   // PMFHL
        switch (sh) {
        case 0x00: evens(); return;
        case 0x01: for (int k = 0; k < 2; k++) { d.w[2 * k] = lo.w[2 * k + 1]; d.w[2 * k + 1] = hi.w[2 * k + 1]; } break;
        case 0x02:
            for (int k = 0; k < 2; k++) {
                const s64 v = (s64)(((u64)hi.w[2 * k] << 32) | lo.w[2 * k]);
                d.d[k] = v >= 0x7FFFFFFF ? 0x7FFFFFFFull : v <= -0x80000000LL ? 0xFFFFFFFF80000000ull : sx(lo.w[2 * k]);
            }
            break;
        case 0x03: for (int k = 0; k < 8; k++) d.h[k] = (u16)((k & 2) ? hi : lo).w[(k >> 2) * 2 + (k & 1)]; break;
        case 0x04:
            for (int k = 0; k < 8; k++) {
                const Q& src = (k & 2) ? hi : lo;
                d.h[k] = (u16)clip(src.sw[(k >> 2) * 2 + (k & 1)], -0x8000, 0x7FFF);
            }
            break;
        default: bad(i); return;
        }
        put(); return;
    case 0x31:   // PMTHL.LW
        if (sh) { bad(i); return; }
        lo.w[0] = a.w[0]; hi.w[0] = a.w[1]; lo.w[2] = a.w[2]; hi.w[2] = a.w[3];
        return;
    case 0x34: case 0x36: case 0x37:
        for (int k = 0; k < 8; k++) d.h[k] = fn == 0x34 ? (u16)(b.h[k] << (sh & 15)) : fn == 0x36 ? (u16)(b.h[k] >> (sh & 15)) : (u16)(b.sh[k] >> (sh & 15));
        put(); return;
    case 0x3C: case 0x3E: case 0x3F:
        for (int k = 0; k < 4; k++) d.w[k] = fn == 0x3C ? b.w[k] << sh : fn == 0x3E ? b.w[k] >> sh : (u32)(b.sw[k] >> sh);
        put(); return;
    case 0x08:   // MMI0
        switch (sh) {
        case 0x00: for (int k = 0; k < 4; k++) d.w[k] = a.w[k] + b.w[k]; break;
        case 0x01: for (int k = 0; k < 4; k++) d.w[k] = a.w[k] - b.w[k]; break;
        case 0x02: for (int k = 0; k < 4; k++) d.w[k] = a.sw[k] > b.sw[k] ? ~0u : 0; break;
        case 0x03: for (int k = 0; k < 4; k++) d.w[k] = (u32)std::max(a.sw[k], b.sw[k]); break;
        case 0x04: for (int k = 0; k < 8; k++) d.h[k] = a.h[k] + b.h[k]; break;
        case 0x05: for (int k = 0; k < 8; k++) d.h[k] = a.h[k] - b.h[k]; break;
        case 0x06: for (int k = 0; k < 8; k++) d.h[k] = a.sh[k] > b.sh[k] ? 0xFFFF : 0; break;
        case 0x07: for (int k = 0; k < 8; k++) d.h[k] = (u16)std::max(a.sh[k], b.sh[k]); break;
        case 0x08: for (int k = 0; k < 16; k++) d.b[k] = a.b[k] + b.b[k]; break;
        case 0x09: for (int k = 0; k < 16; k++) d.b[k] = a.b[k] - b.b[k]; break;
        case 0x0A: for (int k = 0; k < 16; k++) d.b[k] = a.sb[k] > b.sb[k] ? 0xFF : 0; break;
        case 0x10: for (int k = 0; k < 4; k++) d.w[k] = (u32)clip((s64)a.sw[k] + b.sw[k], INT32_MIN, INT32_MAX); break;
        case 0x11: for (int k = 0; k < 4; k++) d.w[k] = (u32)clip((s64)a.sw[k] - b.sw[k], INT32_MIN, INT32_MAX); break;
        case 0x12: for (int k = 0; k < 2; k++) { d.w[2 * k] = b.w[k]; d.w[2 * k + 1] = a.w[k]; } break;
        case 0x13: d.w[0] = b.w[0]; d.w[1] = b.w[2]; d.w[2] = a.w[0]; d.w[3] = a.w[2]; break;
        case 0x14: for (int k = 0; k < 8; k++) d.h[k] = (u16)clip(a.sh[k] + b.sh[k], -0x8000, 0x7FFF); break;
        case 0x15: for (int k = 0; k < 8; k++) d.h[k] = (u16)clip(a.sh[k] - b.sh[k], -0x8000, 0x7FFF); break;
        case 0x16: for (int k = 0; k < 4; k++) { d.h[2 * k] = b.h[k]; d.h[2 * k + 1] = a.h[k]; } break;
        case 0x17: for (int k = 0; k < 4; k++) { d.h[k] = b.h[2 * k]; d.h[k + 4] = a.h[2 * k]; } break;
        case 0x18: for (int k = 0; k < 16; k++) d.b[k] = (u8)clip(a.sb[k] + b.sb[k], -128, 127); break;
        case 0x19: for (int k = 0; k < 16; k++) d.b[k] = (u8)clip(a.sb[k] - b.sb[k], -128, 127); break;
        case 0x1A: for (int k = 0; k < 8; k++) { d.b[2 * k] = b.b[k]; d.b[2 * k + 1] = a.b[k]; } break;
        case 0x1B: for (int k = 0; k < 8; k++) { d.b[k] = b.b[2 * k]; d.b[k + 8] = a.b[2 * k]; } break;
        case 0x1E:   // PEXT5: 1-5-5-5 to 8-8-8-8
            for (int k = 0; k < 4; k++) { const u32 v = b.w[k]; d.w[k] = ((v & 0x1F) << 3) | ((v & 0x3E0) << 6) | ((v & 0x7C00) << 9) | ((v & 0x8000) << 16); }
            break;
        case 0x1F:   // PPAC5
            for (int k = 0; k < 4; k++) { const u32 v = b.w[k]; d.w[k] = ((v >> 3) & 0x1F) | ((v >> 6) & 0x3E0) | ((v >> 9) & 0x7C00) | ((v >> 16) & 0x8000); }
            break;
        default: bad(i); return;
        }
        put(); return;
    case 0x28:   // MMI1
        switch (sh) {
        case 0x01: for (int k = 0; k < 4; k++) d.w[k] = (u32)clip(std::llabs((s64)b.sw[k]), 0, INT32_MAX); break;
        case 0x02: for (int k = 0; k < 4; k++) d.w[k] = a.w[k] == b.w[k] ? ~0u : 0; break;
        case 0x03: for (int k = 0; k < 4; k++) d.w[k] = (u32)std::min(a.sw[k], b.sw[k]); break;
        case 0x04: for (int k = 0; k < 8; k++) d.h[k] = k < 4 ? a.h[k] - b.h[k] : a.h[k] + b.h[k]; break;
        case 0x05: for (int k = 0; k < 8; k++) d.h[k] = (u16)clip(std::abs((int)b.sh[k]), 0, 0x7FFF); break;
        case 0x06: for (int k = 0; k < 8; k++) d.h[k] = a.h[k] == b.h[k] ? 0xFFFF : 0; break;
        case 0x07: for (int k = 0; k < 8; k++) d.h[k] = (u16)std::min(a.sh[k], b.sh[k]); break;
        case 0x0A: for (int k = 0; k < 16; k++) d.b[k] = a.b[k] == b.b[k] ? 0xFF : 0; break;
        case 0x10: for (int k = 0; k < 4; k++) d.w[k] = (u32)std::min<u64>((u64)a.w[k] + b.w[k], 0xFFFFFFFF); break;
        case 0x11: for (int k = 0; k < 4; k++) d.w[k] = a.w[k] > b.w[k] ? a.w[k] - b.w[k] : 0; break;
        case 0x12: for (int k = 0; k < 2; k++) { d.w[2 * k] = b.w[k + 2]; d.w[2 * k + 1] = a.w[k + 2]; } break;
        case 0x14: for (int k = 0; k < 8; k++) d.h[k] = (u16)std::min(a.h[k] + b.h[k], 0xFFFF); break;
        case 0x15: for (int k = 0; k < 8; k++) d.h[k] = a.h[k] > b.h[k] ? a.h[k] - b.h[k] : 0; break;
        case 0x16: for (int k = 0; k < 4; k++) { d.h[2 * k] = b.h[k + 4]; d.h[2 * k + 1] = a.h[k + 4]; } break;
        case 0x18: for (int k = 0; k < 16; k++) d.b[k] = (u8)std::min(a.b[k] + b.b[k], 0xFF); break;
        case 0x19: for (int k = 0; k < 16; k++) d.b[k] = a.b[k] > b.b[k] ? a.b[k] - b.b[k] : 0; break;
        case 0x1A: for (int k = 0; k < 8; k++) { d.b[2 * k] = b.b[k + 8]; d.b[2 * k + 1] = a.b[k + 8]; } break;
        case 0x1B: {
            u8 c[32]; std::memcpy(c, b.b, 16); std::memcpy(c + 16, a.b, 16);
            for (int k = 0; k < 16; k++) d.b[k] = c[(k + sa) & 31];
        } break;
        default: bad(i); return;
        }
        put(); return;
    case 0x09:   // MMI2
        switch (sh) {
        case 0x00: maddw(false); return;
        case 0x02: for (int k = 0; k < 2; k++) d.d[k] = sx(b.w[2 * k] << (a.w[2 * k] & 31)); break;
        case 0x03: for (int k = 0; k < 2; k++) d.d[k] = sx(b.w[2 * k] >> (a.w[2 * k] & 31)); break;
        case 0x04: maddw(true); return;
        case 0x08: d = hi; break;
        case 0x09: d = lo; break;
        case 0x0A: for (int k = 0; k < 4; k++) { d.h[2 * k] = b.h[k]; d.h[2 * k + 1] = a.h[k + 4]; } break;
        case 0x0C: mulw(true); return;
        case 0x0D:   // PDIVW
            for (int k = 0; k < 2; k++) {
                const s32 x = a.sw[2 * k], y = b.sw[2 * k];
                if (a.w[2 * k] == 0x80000000u && y == -1) { lo.d[k] = sx(0x80000000u); hi.d[k] = 0; }
                else if (y) { lo.d[k] = sx(x / y); hi.d[k] = sx(x % y); }
                else { lo.d[k] = sx(x < 0 ? 1 : 0xFFFFFFFF); hi.d[k] = sx(x); }
            }
            return;
        case 0x0E: d.d[0] = b.d[0]; d.d[1] = a.d[0]; break;
        case 0x10: for (int k = 0; k < 8; k++) lane(k) += prod(k); evens(); return;   // PMADDH
        case 0x14: for (int k = 0; k < 8; k++) lane(k) -= prod(k); evens(); return;   // PMSUBH
        case 0x1C: for (int k = 0; k < 8; k++) lane(k) = prod(k); evens(); return;    // PMULTH
        case 0x11: case 0x15: {   // PHMADH / PHMSBH
            const bool sub = sh == 0x15;
            for (int k = 0; k < 8; k += 2) {
                const u32 odd = prod(k + 1), even = prod(k);
                lane(k) = sub ? odd - even : odd + even;
                lane(k + 1) = sub ? ~odd : odd;
            }
            evens(); return;
        }
        case 0x12: d.d[0] = a.d[0] & b.d[0]; d.d[1] = a.d[1] & b.d[1]; break;
        case 0x13: d.d[0] = a.d[0] ^ b.d[0]; d.d[1] = a.d[1] ^ b.d[1]; break;
        case 0x1A: d = b; std::swap(d.h[0], d.h[2]); std::swap(d.h[4], d.h[6]); break;
        case 0x1B: for (int k = 0; k < 8; k++) d.h[k] = b.h[k ^ 3]; break;
        case 0x1D:   // PDIVBW: four words by one signed halfword
            for (int k = 0; k < 4; k++) {
                const s32 x = a.sw[k], y = b.sh[0];
                if (a.w[k] == 0x80000000u && b.h[0] == 0xFFFF) { lo.w[k] = 0x80000000u; hi.w[k] = 0; }
                else if (y) { lo.sw[k] = x / y; hi.sw[k] = x % y; }
                else { lo.sw[k] = x < 0 ? 1 : -1; hi.sw[k] = x; }
            }
            return;
        case 0x1E: d = b; std::swap(d.w[0], d.w[2]); break;
        case 0x1F: d.w[0] = b.w[1]; d.w[1] = b.w[2]; d.w[2] = b.w[0]; d.w[3] = b.w[3]; break;
        default: bad(i); return;
        }
        put(); return;
    case 0x29:   // MMI3
        switch (sh) {
        case 0x00:   // PMADDUW
            for (int k = 0; k < 2; k++) {
                const u64 t = (((u64)hi.w[2 * k] << 32) | lo.w[2 * k]) + (u64)a.w[2 * k] * b.w[2 * k];
                lo.d[k] = sx((u32)t); hi.d[k] = sx((u32)(t >> 32)); d.d[k] = t;
            }
            break;
        case 0x03: for (int k = 0; k < 2; k++) d.d[k] = sx((u32)(b.sw[2 * k] >> (a.w[2 * k] & 31))); break;
        case 0x08: hi = a; return;
        case 0x09: lo = a; return;
        case 0x0A: for (int k = 0; k < 4; k++) { d.h[2 * k] = b.h[2 * k]; d.h[2 * k + 1] = a.h[2 * k]; } break;
        case 0x0C: mulw(false); return;
        case 0x0D:   // PDIVUW
            for (int k = 0; k < 2; k++) {
                const u32 x = a.w[2 * k], y = b.w[2 * k];
                if (y) { lo.d[k] = sx(x / y); hi.d[k] = sx(x % y); }
                else { lo.d[k] = sx(0xFFFFFFFF); hi.d[k] = sx(x); }
            }
            return;
        case 0x0E: d.d[0] = a.d[1]; d.d[1] = b.d[1]; break;
        case 0x12: d.d[0] = a.d[0] | b.d[0]; d.d[1] = a.d[1] | b.d[1]; break;
        case 0x13: d.d[0] = ~(a.d[0] | b.d[0]); d.d[1] = ~(a.d[1] | b.d[1]); break;
        case 0x1A: d = b; std::swap(d.h[1], d.h[2]); std::swap(d.h[5], d.h[6]); break;
        case 0x1B: for (int k = 0; k < 8; k++) d.h[k] = b.h[k & 4]; break;
        case 0x1E: d = b; std::swap(d.w[1], d.w[2]); break;
        default: bad(i); return;
        }
        put(); return;
    default: bad(i);
    }
}
} // namespace ps2
