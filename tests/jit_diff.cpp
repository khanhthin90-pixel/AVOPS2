// Random EE programs run by the interpreter and by the recompiler must end in the same state.
#include "../src/ps2.hpp"
#include <random>
using namespace ps2;
static u32 I(u32 op, u32 rs, u32 rt, u32 imm) { return op << 26 | rs << 21 | rt << 16 | (imm & 0xFFFF); }
static u32 R(u32 rs, u32 rt, u32 rd, u32 sh, u32 fn) { return rs << 21 | rt << 16 | rd << 11 | sh << 6 | fn; }
constexpr u32 CODE = 0x100000, DATA = 0x200000, BODY = 160;

static std::vector<u32> program(std::mt19937& g) {
    auto n = [&](u32 m) { return (u32)(g() % m); };
    auto reg = [&] { return n(16); };                       // r0-r15 random; r28 = RAM data, r29 = scratchpad, r30 = self
    std::vector<u32> c;
    auto plain = [&]() -> u32 {
        static const u32 alu[] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x0A, 0x0B, 0x04, 0x06, 0x07, 0x14, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x10, 0x11, 0x12, 0x13};
        static const u32 shift[] = {0x00, 0x02, 0x03, 0x38, 0x3A, 0x3B, 0x3C, 0x3E, 0x3F};
        static const u32 imm[] = {0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x18, 0x19};
        static const u32 mem[] = {0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x37, 0x28, 0x29, 0x2B, 0x3F, 0x31, 0x39, 0x1E, 0x1F, 0x36, 0x3E, 0x22, 0x26, 0x2A, 0x2E, 0x1A, 0x1B, 0x2C, 0x2D};
        static const u32 fpu[] = {0, 1, 2, 3, 4, 5, 6, 7, 0x16, 0x18, 0x19, 0x1A, 0x1C, 0x1D, 0x1E, 0x1F, 0x24, 0x28, 0x29, 0x30, 0x32, 0x34, 0x36};
        // {MMI group, operation} pairs that the recompiler emits itself
        static const u32 simd[][2] = {{8,0},{8,1},{8,2},{8,4},{8,5},{8,6},{8,7},{8,8},{8,9},{8,10},{8,18},{8,20},{8,21},{8,22},{8,24},{8,25},{8,26},
            {0x28,2},{0x28,6},{0x28,7},{0x28,10},{0x28,18},{0x28,20},{0x28,21},{0x28,22},{0x28,24},{0x28,25},{0x28,26},{9,14},{9,18},{9,19},{0x29,14},{0x29,18},{0x29,19}};
        switch (n(8)) {
        case 0: return R(reg(), reg(), reg(), 0, alu[n(30)]);
        case 1: return R(0, reg(), reg(), n(32), shift[n(9)]);
        case 2: return I(imm[n(10)], reg(), reg(), g());
        case 3: case 4: case 5: {
            const u32 op = mem[n(25)], base = n(40) == 0 ? reg() : n(5) ? 28 : 29;   // a random base misses the TLB or hits I/O
            
            u32 at = n(1000);
            if (op == 0x21 || op == 0x25 || op == 0x29) at &= ~1u;
            if (op == 0x23 || op == 0x27 || op == 0x2B || op == 0x31 || op == 0x39) at &= ~3u;
            if (op == 0x37 || op == 0x3F) at &= ~7u;
            return I(op, base, reg(), at);
        }
        case 6: switch (n(5)) {
            case 0: return 0x44800000u | reg() << 16 | n(8) << 11;            // mtc1
            case 1: return 0x44000000u | reg() << 16 | n(8) << 11;            // mfc1
            case 2: return 0x46800020u | n(8) << 11 | n(8) << 6;              // cvt.s.w
            default: return 0x46000000u | n(8) << 16 | n(8) << 11 | n(8) << 6 | fpu[n(23)];
            }
        default: if (n(12) == 0) return 0x0Cu;               // syscall
            switch (n(5)) {
            case 0: return 0x70000000u | R(reg(), reg(), reg(), 0x10, 0x08);   // PADDUW
            case 1: return R(reg(), reg(), 0, 0, 0x29);                        // mtsa
            case 2: return 0x70000000u | R(0, 0, reg(), 0, n(2) ? 0x10 : 0x12);   // mfhi1 / mflo1
            default: { const u32 k = n(34); return 0x70000000u | R(reg(), reg(), reg(), simd[k][1], simd[k][0]); }
            }
        }
    };
    // VU0 macro mode: every FMAC form with every destination mask, the moves, and a few that stay in the helper
    auto macro = [&]() -> u32 {
        static const u32 sp1[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47};
        static const u32 sp2[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,44,45,46,47,48,49};
        const u32 dest = n(3) ? 15 : n(16), ft = n(8), fs = n(8);
        const u32 head = 0x4A000000u | dest << 21 | ft << 16 | fs << 11;
        switch (n(12)) {
        case 0: return 0x48200000u | reg() << 16 | n(8) << 11;             // qmfc2
        case 1: return 0x48A00000u | reg() << 16 | n(8) << 11;             // qmtc2
        case 2: return 0x48400000u | reg() << 16 | (16 + n(2)) << 11;      // cfc2: status / MAC
        case 3: case 4: case 5: case 6: { const u32 code = sp2[n(43)]; return head | (code >> 2) << 6 | 0x3C | (code & 3); }
        default: return head | n(8) << 6 | sp1[n(48)];
        }
    };
    while (c.size() < BODY) {
        if (n(6) == 0) {                                    // forward branch with its delay slot
            const u32 dist = 1 + n(6), rs = reg(), rt = reg(), here = (u32)c.size();
            u32 b;
            switch (n(7)) {
            case 0: b = I(n(2) ? 4 + n(2) : 0x14 + n(2), rs, n(3) ? rt : rs, dist); break;
            case 1: b = I((n(2) ? 6 : 0x16) + n(2), rs, 0, dist); break;
            case 2: { const u32 kinds[] = {0, 1, 2, 3, 16, 17, 18, 19}; b = I(1, rs, kinds[n(8)], dist); } break;
            case 3: b = 0x45000000u | n(4) << 16 | dist; break;
            case 4: b = (n(2) ? 2u : 3u) << 26 | ((CODE + (here + 1 + dist) * 4) >> 2); break;
            default: {                                      // jr / jalr through r27
                const u32 to = CODE + (here + 2 + dist) * 4;
                c.push_back(I(0x0F, 0, 27, to >> 16));
                c.push_back(I(0x0D, 27, 27, to));
                b = n(2) ? R(27, 0, 0, 0, 8) : R(27, 0, n(3) ? 24 : 27, 0, 9);   // a link in r0-r15 would let a random store hit the running block
            }
            }
            c.push_back(b);
            c.push_back(plain());
        } else if (n(5) == 0) { for (u32 k = 1 + n(8); k; k--) c.push_back(macro()); }
        else if (n(40) == 0) c.push_back(I(0x2B, 30, reg(), (u32)c.size() * 4 + 4 * (33 + n(20))) & 0xFFE0FFFF);   // overwrite code beyond the running block with a nop
        else c.push_back(plain());
    }
    for (int k = 0; k < 8; k++) c.push_back(0);
    c.push_back(I(9, 25, 25, 0xFFFF));                      // addiu r25,r25,-1
    c.push_back(I(5, 25, 0, (u32)(-(int)(c.size() + 1))));  // bne r25,r0,start
    c.push_back(0);
    const u32 halt = CODE + (u32)c.size() * 4;
    c.push_back(2u << 26 | halt >> 2);                      // j halt
    c.push_back(I(9, 26, 26, 0));                           // not a nop, so it is not taken for the idle loop
    return c;
}

static void load(System& s, const std::vector<u32>& c, u32 seed, bool jit) {
    std::mt19937 g(seed);
    std::fill(s.ram.begin() + CODE, s.ram.begin() + CODE + 0x1000, 0);
    std::memcpy(&s.ram[CODE], c.data(), c.size() * 4);
    for (u32 k = 0; k < 0x800; k += 4) { const u32 v = g(); std::memcpy(&s.ram[DATA + k], &v, 4); std::memcpy(&s.spr[k], &v, 4); }
    s.ee.use_jit = jit;
    // exception handler: skip the faulting instruction (mfc0 k0,EPC; addiu; mtc0; eret)
    const u32 handler[] = {0x401A7000, 0x275A0004, 0x409A7000, 0x42000018};
    std::memcpy(&s.ram[0x180], handler, sizeof handler);
    for (int i = 1; i < 32; i++) for (int w = 0; w < 4; w++) s.ee.r[i].w[w] = (g() & 3) ? g() : (g() & 3) - 1;
    // ordinary numbers, raw bit patterns and the values num() has to clamp
    static const u32 odd[] = {0, 0x80000000, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFFFFFFF, 1, 0x807FFFFF, 0x7F7FFFFF, 0xFF7FFFFF, 0x4F000000, 0xCF000000, 0x4EFFFFFF, 0x3F800000};
    for (int i = 0; i < 32; i++) {
        const u32 kind = g() % 4;
        if (kind < 2) s.ee.f[i] = (float)(int)(g() % 200 - 100);
        else { const u32 v = kind == 2 ? g() : odd[g() % 14]; std::memcpy(&s.ee.f[i], &v, 4); }
    }
    static const u32 lane[] = {0, 0x80000000, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFFFFFFF, 1, 0x807FFFFF, 0x00800000, 0x7F7FFFFF, 0xFF7FFFFF, 0x00400000, 0x3F800000, 0xBF800000};
    auto value = [&]() -> u32 { const u32 k = g() % 4; if (k < 2) { const float v = (float)(int)(g() % 200 - 100) / 8; u32 w; std::memcpy(&w, &v, 4); return w; } return k == 2 ? g() : lane[g() % 14]; };
    Q vf[32]{}, acc{}; u32 vq = value(), vi_ = value();
    for (int i = 1; i < 32; i++) for (int w = 0; w < 4; w++) vf[i].w[w] = value();
    for (int w = 0; w < 4; w++) acc.w[w] = value() & 0xBF7FFFFF;   // ACC only ever holds ordinary numbers
    vf[0] = {}; vf[0].f[3] = 1.0f;
    s.ee.r[25].d[0] = 5; s.ee.r[25].d[1] = 0;
    s.ee.r[28].d[0] = DATA; s.ee.r[29].d[0] = 0x70000000; s.ee.r[30].d[0] = CODE;
    s.ee.hi = {}; s.ee.lo = {}; s.ee.acc = acc; for (int i = 0; i < 32; i++) s.ee.vf[i] = vf[i]; std::memset(s.ee.vctl, 0, sizeof s.ee.vctl); s.ee.vctl[21] = vi_; s.ee.vctl[22] = vq; s.ee.fault_count = 0; s.ee.cop0[8] = s.ee.cop0[13] = s.ee.cop0[14] = 0; s.ee.facc = 0; s.ee.fcr31 = 0; s.ee.sa = 0;
    s.ee.pc = CODE; s.ee.npc = CODE + 4; s.ee.branch = false;
    s.ee.cop0[12] = 0x70000000; s.intc_stat = s.intc_mask = 0;
}

int main(int argc, char** argv) {
    auto a = std::make_unique<System>(), b = std::make_unique<System>();
    a->reset(); b->reset();
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 3000;
    int compared = 0; bool dirty = false;
    for (int k = 0; k < rounds; k++) {
        std::mt19937 g(k);
        const auto c = program(g);
        if (dirty) {   // a program that looped stops at different points: its I/O writes differ, so start over
            a = std::make_unique<System>(); b = std::make_unique<System>(); a->reset(); b->reset(); dirty = false;
        }
        load(*a, c, k + 7, false); load(*b, c, k + 7, true);
        for (int t = 0; t < 80; t++) { a->ee.run(64); b->ee.run(64); }
        const u32 halt = CODE + (u32)(c.size() - 2) * 4;
        if (a->ee.pc - halt > 8 || b->ee.pc - halt > 8) { dirty = true; continue; }   // looped backwards: the two stop at different instructions
        compared++;
        auto fail = [&](const char* what, int i) { std::printf("KHAC NHAU seed %d: %s %d (pc %08X / %08X)\n", k, what, i, a->ee.pc, b->ee.pc); std::exit(1); };
        for (int i = 0; i < 32; i++) if (std::memcmp(&a->ee.r[i], &b->ee.r[i], 16)) fail("r", i);
        if (std::memcmp(a->ee.f, b->ee.f, sizeof a->ee.f)) fail("f", 0);
        if (std::memcmp(&a->ee.facc, &b->ee.facc, 4)) fail("facc", 0);
        if (std::memcmp(a->ee.vf, b->ee.vf, sizeof a->ee.vf)) fail("vf", 0);
        if (std::memcmp(&a->ee.acc, &b->ee.acc, 16)) fail("acc", 0);
        if (std::memcmp(a->ee.vctl, b->ee.vctl, sizeof a->ee.vctl)) fail("vctl", 0);
        if (a->ee.hi.d[0] != b->ee.hi.d[0] || a->ee.lo.d[0] != b->ee.lo.d[0]) fail("hi/lo", 0);
        if (a->ee.fcr31 != b->ee.fcr31 || a->ee.sa != b->ee.sa) fail("fcr31/sa", 0);
        for (int i : {8, 12, 13, 14}) if (a->ee.cop0[i] != b->ee.cop0[i]) fail("cop0", i);
        if (a->ee.fault_count != b->ee.fault_count) fail("faults", 0);
        if (a->ram != b->ram) fail("ram", 0);
        if (std::memcmp(a->spr, b->spr, sizeof a->spr)) fail("spr", 0);
    }
    // A function is called, overwritten and called again: the recompiler must notice the new code
    {
        std::vector<u32> c = {
            3u << 26 | (CODE + 0x100) >> 2, 0,                  // jal func
            I(0x0F, 0, 8, 0x2442), I(0x0D, 8, 8, 100),          // t0 = "addiu v0,v0,100"
            I(0x2B, 30, 8, 0x100),                              // patch the first instruction of func
            3u << 26 | (CODE + 0x100) >> 2, 0,                  // jal func
            2u << 26 | (CODE + 7 * 4) >> 2, I(9, 26, 26, 0) };  // halt
        c.resize(64);
        c.push_back(I(9, 2, 2, 1)); c.push_back(R(31, 0, 0, 0, 8)); c.push_back(0);   // func: v0 += 1; jr ra
        b = std::make_unique<System>(); b->reset();
        load(*b, c, 1, true); b->ee.r[2] = {};
        for (int t = 0; t < 20; t++) b->ee.run(64);
        if (b->ee.r[2].d[0] != 101) { std::printf("LOI code tu ghi de: v0 = %llu\n", (unsigned long long)b->ee.r[2].d[0]); return 1; }
    }
    // Linked blocks in a mapped page: after the page is mapped elsewhere the old translation must not run
    {
        b = std::make_unique<System>(); b->reset();
        const std::vector<u32> c = { 3u << 26 | 0x300000 >> 2, 0, 2u << 26 | CODE >> 2, 0 };   // for (;;) func();
        load(*b, c, 1, true); b->ee.r[2] = {};
        const u32 one[] = {I(9, 2, 2, 1), R(31, 0, 0, 0, 8), 0}, big[] = {I(9, 2, 2, 1000), R(31, 0, 0, 0, 8), 0};
        std::memcpy(&b->ram[0x300000], one, sizeof one); std::memcpy(&b->ram[0x310000], big, sizeof big);
        for (int t = 0; t < 20; t++) b->ee.run(64);
        const u64 before = b->ee.r[2].d[0];
        const u32 old = b->ee.vmap[0x300];
        b->ee.vmap[0x300] = 0x310000;
        for (int t = 0; t < 20; t++) b->ee.run(64);
        const u64 moved = b->ee.r[2].d[0] - before;
        b->ee.vmap[0x300] = old;
        for (int t = 0; t < 20; t++) b->ee.run(64);
        const u64 back = b->ee.r[2].d[0] - before - moved;
        if (!before || moved < before * 500 || back > before * 2) {
            std::printf("LOI doi anh xa TLB: %llu %llu %llu\n", (unsigned long long)before, (unsigned long long)moved, (unsigned long long)back); return 1;
        }
    }
    std::printf("JIT = interpreter tren %d/%d chuong trinh\n", compared, rounds);
}
