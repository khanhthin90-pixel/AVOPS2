// EE workloads (no BIOS needed): MIPS of the interpreter and of the recompiler; both must end in the same state.
#include "../src/ps2.hpp"
#include <chrono>
using namespace ps2;
static u32 I(u32 op, u32 rs, u32 rt, u32 imm) { return op << 26 | rs << 21 | rt << 16 | (imm & 0xFFFF); }
static u32 R(u32 rs, u32 rt, u32 rd, u32 sh, u32 fn) { return rs << 21 | rt << 16 | rd << 11 | sh << 6 | fn; }
static u32 J(u32 op, u32 to) { return op << 26 | ((to >> 2) & 0x3FFFFFF); }
static u32 F(u32 ft, u32 fs, u32 fd, u32 fn) { return 0x46000000u | ft << 16 | fs << 11 | fd << 6 | fn; }
constexpr u32 CODE = 0x100000, DATA = 0x200000;
struct W { const char* name; std::vector<u32> body, sub; };

int main(int argc, char** argv) {
    const u32 loops = argc > 1 ? std::atoi(argv[1]) : 2000000;
    const u32 SUB = CODE + 0x400;
    enum { t0 = 8, t1, t2, t3, t4, t5, s0 = 16, s1, s2 };
    std::vector<W> w = {
        {"so nguyen", {I(9, t0, t0, 7), R(t1, t0, t1, 0, 0x26), R(0, t1, t2, 3, 0), R(t2, t0, t1, 0, 0x21), I(0x0C, t1, t3, 0xFF), R(t3, t2, t4, 0, 0x2B),
                       R(t4, t1, t5, 0, 0x2D), I(0x0D, t5, t5, 1)}, {}},
        {"doc/ghi RAM", {I(0x23, s0, t0, 0), I(0x23, s0, t1, 4), R(t0, t1, t2, 0, 0x21), I(0x2B, s0, t2, 8), I(0x37, s0, t3, 16), I(0x3F, s0, t3, 24),
                         I(0x1E, s0, t4, 32), I(0x1F, s0, t4, 48)}, {}},
        {"nhanh", {I(9, t0, t0, 1), I(0x0C, t0, t1, 3), I(4, t1, 0, 2), I(9, t2, t2, 1), I(9, t2, t2, 2), I(0x0C, t0, t3, 5), I(5, t3, 0, 2), I(9, t4, t4, 1),
                   R(t4, t2, t4, 0, 0x21), I(9, t5, t5, 1)}, {}},
        {"goi ham", {J(3, SUB), I(9, t0, t0, 1), J(3, SUB), I(9, t0, t0, 1), R(t1, t2, t3, 0, 0x21)},
                    {I(9, t1, t1, 3), R(t1, t0, t2, 0, 0x26), R(31, 0, 0, 0, 8), I(9, t4, t4, 1)}},
        {"FPU", {I(0x31, s0, 1, 0), I(0x31, s0, 2, 4), F(2, 1, 3, 2), F(3, 1, 4, 0), F(2, 4, 5, 1), F(0, 5, 6, 6), F(6, 1, 0, 0x1A), F(3, 2, 7, 0x1C), I(0x39, s0, 7, 8)}, {}},
        {"MMI", {0x70000000u | R(t0, t1, t2, 0x00, 0x08), 0x70000000u | R(t2, t1, t3, 0x01, 0x08), 0x70000000u | R(t3, t0, t4, 0x12, 0x09),
                 0x70000000u | R(t4, t2, t5, 0x13, 0x09), 0x70000000u | R(t5, t1, t0, 0x12, 0x09), I(9, t1, t1, 1)}, {}},
        // matrix * vector as games and the BIOS do it: lqc2, vmulax, vmadday, vmaddaz, vmaddw, sqc2
        {"VU0 macro", {I(0x36, s0, 1, 0), 0x4BE821BCu, 0x4BE828BDu, 0x4BE830BEu, 0x4BE83A4Bu, 0x48280000u | t0 << 16 | 9 << 11, I(0x3E, s0, 9, 64)}, {}},
    };
    for (auto& x : w) {
        double mips[2]; u64 sum[2];
        for (int jit = 0; jit < 2; jit++) {
            auto s = std::make_unique<System>(); s->reset();
            std::vector<u32> c = x.body;
            c.push_back(I(9, s2, s2, -1));
            c.push_back(I(5, s2, 0, -(int)(x.body.size() + 2)));
            c.push_back(0);
            const u32 halt = CODE + (u32)c.size() * 4;
            c.push_back(J(2, halt)); c.push_back(I(9, 26, 26, 0));
            std::memcpy(&s->ram[CODE], c.data(), c.size() * 4);
            if (!x.sub.empty()) std::memcpy(&s->ram[SUB], x.sub.data(), x.sub.size() * 4);
            for (u32 k = 0; k < 64; k++) { const float v = 1.25f + k; std::memcpy(&s->ram[DATA + k * 4], &v, 4); }
            auto& e = s->ee;
            e.use_jit = jit; e.pc = CODE; e.npc = CODE + 4; e.branch = false; e.cop0[12] = 0x70000000;
            e.r[s0].d[0] = DATA; e.r[s2].d[0] = loops;
            // run in slices of 64, as run_frame does
            u64 ran = 0;
            const auto t = std::chrono::steady_clock::now();
            while (e.pc - halt > 4) { e.run(64); ran += 64; }
            const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
            mips[jit] = ran / sec / 1e6;
            u64 h = 1469598103934665603ull;
            auto mix = [&](const void* p, size_t n) { const u8* b = (const u8*)p; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; };
            mix(e.r, 26 * 16); mix(e.r + 27, 5 * 16); mix(e.f, sizeof e.f); mix(&s->ram[DATA], 256);
            sum[jit] = h;
        }
        std::printf("%-12s interp %7.1f MIPS   jit %7.1f MIPS   x%.2f   %s\n", x.name, mips[0], mips[1], mips[1] / mips[0], sum[0] == sum[1] ? "khop" : "KHAC");
    }
}
