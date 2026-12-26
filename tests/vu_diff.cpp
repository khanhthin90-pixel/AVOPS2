// Differential test of the VU1 recompiler: random microprograms are run by the interpreter and by the
// recompiled code from the same state; registers, data memory, TPC and XGKICK counts must match bit for bit.
#include "../src/ps2.hpp"
#include <random>
using namespace ps2;

static std::mt19937 rng;
static u32 rnd(u32 n) { return rng() % n; }

static u32 random_value() {
    static const u32 edge[] = {0, 0x80000000, 0x00000001, 0x807FFFFF, 0x00800000, 0x80800000, 0x00800001, 0x7F7FFFFF, 0xFF7FFFFF,
                               0x7F800000, 0xFF800000, 0x7FC00000, 0xFFFFFFFF, 0x3F800000, 0xBF800000, 0x4F000000, 0xCF000000,
                               0x1F000000, 0x20000000, 0x5F000000, 0x60000000, 0x7F000000, 0x01000000, 3, 0x0000FFFF};
    switch (rnd(4)) {
    case 0: return edge[rnd(sizeof edge / 4)];
    case 1: return rng();
    default: { const float f = ((int)rnd(2000) - 1000) / 16.0f; u32 b; std::memcpy(&b, &f, 4); return b; }
    }
}

static const u32 NOP_U = 0x2FF, NOP_L = 0x8000033C;
static u32 reg() { return rnd(3) ? rnd(6) : rnd(32); }   // few registers, so that stalls and hazards happen
static u32 ireg() { return rnd(3) ? rnd(5) : rnd(16); }
static u32 up(u32 dest, u32 ft, u32 fs, u32 fd, u32 fn) { return dest << 21 | ft << 16 | fs << 11 | fd << 6 | fn; }
static u32 sp(u32 dest, u32 ft, u32 fs, u32 op) { return dest << 21 | ft << 16 | fs << 11 | (op >> 2) << 6 | 0x3C | (op & 3); }
static u32 lo(u32 op, u32 dest, u32 it, u32 is, u32 imm) { return op << 25 | dest << 21 | it << 16 | is << 11 | (imm & 0x7FF); }
static u32 lsp(u32 dest, u32 it, u32 is, u32 op) { return lo(0x40, dest, it, is, 0) | (op >> 2) << 6 | 0x3C | (op & 3); }

static u32 random_upper() {
    if (!rnd(4)) return NOP_U;
    const u32 dest = rnd(3) ? 15 : rnd(16), ft = reg(), fs = reg(), fd = reg();
    if (rnd(2)) {                                               // fn < 0x3C
        static const u32 fns[] = {0,1,2,3, 4,5,6,7, 8,9,10,11, 12,13,14,15, 16,17,18,19, 20,21,22,23, 24,25,26,27, 0x1C,0x1D,0x1E,0x1F,
                                  0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27, 0x28,0x29,0x2A,0x2B,0x2C,0x2D,0x2E,0x2F};
        return up(dest, ft, fs, fd, fns[rnd(sizeof fns / 4)]);
    }
    static const u32 ops[] = {0,1,2,3, 4,5,6,7, 8,9,10,11, 12,13,14,15, 0x10,0x11,0x12,0x13, 0x14,0x15,0x16,0x17, 0x18,0x19,0x1A,0x1B,
                              0x1C,0x1D,0x1E,0x1F, 0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27, 0x28,0x29,0x2A,0x2C,0x2D,0x2E};
    return sp(dest, ft, fs, ops[rnd(sizeof ops / 4)]);
}

static u32 random_lower(bool flag_readers) {
    const u32 dest = rnd(3) ? 15 : rnd(16), it = reg(), is = reg(), imm = rnd(2) ? rnd(16) : rng();
    const u32 t = ireg(), s = ireg(), d = ireg(), fsf = rnd(4), ftf = rnd(4);
    switch (rnd(12)) {
    case 0: return NOP_L;
    case 1: return rnd(2) ? lo(0x00, dest, it, s, imm) : lo(0x01, dest, t, is, imm);
    case 2: return rnd(2) ? lo(0x04, dest, t, s, imm) : lo(0x05, dest, t, s, imm);
    case 3: return rnd(2) ? lo(0x08, rnd(16), t, s, imm) : lo(0x09, rnd(16), t, s, imm);
    case 4: {
        static const u32 f[] = {0x30, 0x31, 0x34, 0x35};
        return rnd(4) ? lo(0x40, 0, t, s, 0) | d << 6 | f[rnd(4)] : lo(0x40, 0, t, s, 0) | rnd(32) << 6 | 0x32;
    }
    case 5: {                                                   // load / store with address update, moves
        static const u32 o[] = {0x30, 0x31, 0x34, 0x35, 0x36, 0x37, 0x3C, 0x3D, 0x3E, 0x3F};
        const u32 op = o[rnd(10)];
        if (op == 0x34 || op == 0x36) return lsp(dest, it, s, op);
        if (op == 0x35 || op == 0x37) return lsp(dest, t, is, op);
        if (op == 0x3C) return lsp(fsf, t, is, op);
        if (op == 0x3D) return lsp(dest, it, s, op);
        if (op == 0x3E || op == 0x3F) return lsp(dest, t, s, op);
        return lsp(dest, it, is, op);
    }
    case 6: {                                                   // FDIV unit
        static const u32 o[] = {0x38, 0x39, 0x3A, 0x3B};
        return lsp(ftf << 2 | fsf, it, is, o[rnd(4)]);
    }
    case 7: {                                                   // EFU
        static const u32 o[] = {0x64, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0x7E};
        const u32 op = o[rnd(15)];
        return op == 0x64 ? lsp(dest, it, 0, op) : lsp(fsf, 0, is, op);
    }
    case 8: {                                                   // random number unit, XTOP / XITOP
        static const u32 o[] = {0x40, 0x41, 0x42, 0x43, 0x68, 0x69};
        const u32 op = o[rnd(6)];
        if (op == 0x40 || op == 0x41) return lsp(dest, it, 0, op);
        if (op >= 0x68) return lsp(0, t, 0, op);
        return lsp(fsf, 0, is, op);
    }
    case 9: {                                                   // flags
        static const u32 o[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1A, 0x1B, 0x1C};
        const u32 op = o[rnd(12)];
        if (!flag_readers && op >= 0x14 && op != 0x1C && op != 0x15) return NOP_L;
        const u32 imm24 = rnd(2) ? rnd(64) : rng() & 0xFFFFFF;
        return op < 0x14 ? op << 25 | imm24 : lo(op, rnd(16), t, s, rng());
    }
    case 10: return rnd(8) ? NOP_L : lsp(0, 0, s, 0x6C);        // XGKICK
    default: return lo(0x00, dest, it, s, imm);
    }
}

// A structured random program: blocks of straight-line pairs, loops with a counter, forward branches, JR
static void random_program(System& s, bool flag_readers, bool wild) {
    std::vector<u32> code;
    auto pair = [&](u32 l, u32 u) { code.push_back(l); code.push_back(u); };
    auto body = [&](int n) {
        for (int i = 0; i < n; i++) {
            const u32 u = random_upper();
            if (!rnd(16)) pair(random_value(), u | 0x80000000);             // I bit
            else pair(random_lower(flag_readers), u);
        }
    };
    // vi15 is the loop counter: random instructions only use it as a source
    auto here = [&] { return (int)code.size() / 2; };
    for (int part = 0, parts = 1 + rnd(4); part < parts; part++) {
        switch (rnd(wild ? 6 : 4)) {
        case 0: body(1 + rnd(30)); break;
        case 1: {   // counted loop
            pair(lo(8, 0, 15, 0, 1 + rnd(5)), random_upper());
            const int top = here();
            body(1 + rnd(8));
            pair(lo(9, 0, 15, 15, 1), random_upper());
            body(rnd(2));
            const int at = here();
            pair(lo(rnd(2) ? 0x29 : 0x2D, 0, 0, 15, (u32)(top - (at + 1))), random_upper());
            body(1);
        } break;
        case 2: {   // forward conditional branch or B / BAL over a few pairs
            body(rnd(3));
            const int skip = 1 + rnd(4);
            static const u32 ops[] = {0x20, 0x21, 0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F};
            pair(lo(ops[rnd(8)], 0, ireg(), ireg(), skip + 1), random_upper());
            body(1);
            body(skip);
        } break;
        case 3: {   // JR / JALR to the next pair but a few
            const u32 r = 1 + rnd(4);
            const int skip = 1 + rnd(3), target = here() + 3 + skip;
            pair(lo(8, 0, r, 0, target), random_upper());
            pair(lo(rnd(2) ? 0x24 : 0x25, 0, ireg(), r, 0), random_upper());
            body(1);
            body(skip);
        } break;
        case 4: {   // odd cases handed to the interpreter: branch in a delay slot, E bit in a delay slot
            pair(lo(0x20, 0, 0, 0, 3), random_upper());
            if (rnd(2)) pair(lo(rnd(2) ? 0x20 : 0x28, 0, ireg(), ireg(), 2), random_upper());
            else pair(NOP_L, random_upper() | 0x40000000);
            body(5);
        } break;
        default: body(60 + rnd(100)); break;   // longer than one block
        }
    }
    body(rnd(6));
    switch (rnd(5)) {   // ways to end: E bit on a plain pair, an XGKICK, a branch
    case 0: pair(lsp(0, 0, ireg(), 0x6C), random_upper() | 0x40000000); body(1); break;
    case 1: pair(random_lower(flag_readers), random_upper() | 0x40000000); pair(lsp(0, 0, ireg(), 0x6C), random_upper()); break;
    case 2: pair(lo(0x20, 0, 0, 0, 1), random_upper() | 0x40000000); body(1); break;
    default: pair(random_lower(flag_readers), random_upper() | 0x40000000); body(1); break;
    }
    // where MSCNT resumes there is another program end, so that a second run makes sense
    for (int i = 0; i < 4; i++) pair(random_lower(flag_readers), random_upper() | (i == 2 ? 0x40000000 : 0));
    // any stray jump lands in an end
    std::memset(&s.vu[0x8000], 0, 0x4000);
    for (u32 a = 0; a < 0x4000; a += 8) { std::memcpy(&s.vu[0x8000 + a], &NOP_L, 4); const u32 e = NOP_U | 0x40000000; std::memcpy(&s.vu[0x8004 + a], &e, 4); }
    std::memcpy(&s.vu[0x8000], code.data(), code.size() * 4);
    s.vu_micro_written = true;
}

static void random_state(System& s) {
    VuRegs& r = s.vu1;
    for (auto& q : r.vf) for (auto& w : q.w) w = random_value();
    r.vf[0] = Q{}; r.vf[0].f[3] = 1.0f;
    for (auto& w : r.acc.w) w = random_value();
    for (int i = 1; i < 16; i++) r.vi[i] = (u16)(rnd(2) ? rnd(16) : rng());
    r.status = rng() & 0xFFF; r.mac = rng() & 0xFFFF; r.clip = rng() & 0xFFFFFF;
    r.r = 0x3F800000 | (rng() & 0x7FFFFF); r.i = random_value(); r.q = random_value(); r.p = random_value();
    for (u32 a = 0; a < 0x4000; a += 4) { const u32 v = random_value(); std::memcpy(&s.vu[0xC000 + a], &v, 4); }
    s.vif[1].top = rng() & 0x3FF; s.vif[1].itop = rng() & 0x3FF;
}

static bool compare(const System& a, const System& b, u32 seed, int run) {
    const VuRegs& x = a.vu1; const VuRegs& y = b.vu1;
    const char* bad = nullptr; int at = 0;
    for (int i = 0; i < 32; i++) if (std::memcmp(&x.vf[i], &y.vf[i], 16)) { bad = "vf"; at = i; }
    if (std::memcmp(&x.acc, &y.acc, 16)) bad = "acc";
    for (int i = 0; i < 16; i++) if (x.vi[i] != y.vi[i]) { bad = "vi"; at = i; }
    if (x.status != y.status) bad = "status";
    if (x.mac != y.mac) bad = "mac";
    if (x.clip != y.clip) bad = "clip";
    if (x.r != y.r) bad = "r"; if (x.i != y.i) bad = "i"; if (x.q != y.q) bad = "q"; if (x.p != y.p) bad = "p";
    if (x.tpc != y.tpc) bad = "tpc";
    if (std::memcmp(&a.vu[0xC000], &b.vu[0xC000], 0x4000)) bad = "data memory";
    if (a.xgkicks != b.xgkicks) bad = "xgkick count";
    if (a.gs.packets != b.gs.packets || a.gs.prims != b.gs.prims) bad = "gif packets";
    if (bad) std::printf("FAIL seed %u run %d: %s %d differs\n", seed, run, bad, at);
    return !bad;
}

int main(int argc, char** argv) {
    const u32 cases = argc > 1 ? (u32)std::atoi(argv[1]) : 4000;
    auto interp = std::make_unique<System>(), jit = std::make_unique<System>();
    interp->vu_jit = false;
    int failed = 0;
    for (u32 seed = 1; seed <= cases && failed < 10; seed++) {
        rng.seed(seed);
        const bool readers = rnd(2), wild = !rnd(5);
        const bool hack = rnd(4) != 0;
        random_program(*interp, readers, wild);
        std::memcpy(&jit->vu[0x8000], &interp->vu[0x8000], 0x4000); jit->vu_micro_written = true;
        interp->vu_flag_hack = jit->vu_flag_hack = hack;
        const std::mt19937 at = rng;
        for (System* s : {interp.get(), jit.get()}) {
            rng = at; random_state(*s);
            s->xgkicks = 0; s->gs.reset(); s->gs.packets = s->gs.prims = 0;
        }
        const u32 start = rnd(8) ? 0 : rnd(12) * 8;
        for (int run = 0; run < 3; run++) {   // then MSCNT
            interp->vu_run(1, run ? -1 : (int)start);
            jit->vu_run(1, run ? -1 : (int)start);
            if (!compare(*interp, *jit, seed, run)) { failed++; break; }
        }
    }
    std::printf("vu_diff: %u chuong trinh, %d khac\n", cases, failed);
    return failed ? 1 : 0;
}
