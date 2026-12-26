// Synthetic VU1 and GS workloads (no BIOS or game needed). Prints time and a checksum of the result,
// so two builds can be compared for both speed and identical output.
#include "../src/ps2.hpp"
#include <chrono>
using namespace ps2;
static u32 fb(float f) { u32 b; std::memcpy(&b, &f, 4); return b; }
static u64 hash(const void* p, size_t n) { u64 h = 1469598103934665603ull; const u8* b = (const u8*)p; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; return h; }
static double now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// VU1: transform, divide and store 200 vertices, the inner loop of a typical renderer
static void vu_bench(System& s) {
    auto up = [](u32 dest, u32 ft, u32 fs, u32 fd, u32 fn) { return dest << 21 | ft << 16 | fs << 11 | fd << 6 | fn; };
    auto sp = [](u32 dest, u32 ft, u32 fs, u32 op) { return dest << 21 | ft << 16 | fs << 11 | (op >> 2) << 6 | 0x3C | (op & 3); };
    auto lo = [](u32 op, u32 dest, u32 it, u32 is, int imm) { return op << 25 | dest << 21 | it << 16 | is << 11 | (imm & 0x7FF); };
    const u32 NOP = 0x2FF, NOPL = 0x8000033C;
    const u32 code[] = {
        lo(8, 0, 1, 0, 200), NOP,                                   // vi1 = count
        lo(8, 0, 2, 0, 16), NOP,                                    // vi2 = in
        lo(8, 0, 3, 0, 512), NOP,                                   // vi3 = out
        // loop (pair 3)
        0x80000000u | sp(15, 5, 2, 0x34), NOP,                      // lqi vf5, (vi2++)
        NOPL, sp(15, 5, 1, 0x18 + 0),                               // mulax acc, vf1, vf5x
        NOPL, sp(15, 5, 2, 0x08 + 1),                               // madday
        NOPL, sp(15, 5, 3, 0x08 + 2),                               // maddaz
        NOPL, up(15, 5, 4, 6, 0x08 + 3),                            // maddw vf6
        0x80000000u | (3u << 23) | (3u << 21) | (6u << 16) | (0u << 11) | 0x3BC, NOP,   // div q, vf0w, vf6w
        0x80000000u | sp(0, 0, 0, 0x3B), NOP,                       // waitq
        NOPL, up(14, 0, 6, 7, 0x1C),                                // mulq.xyz vf7, vf6
        NOPL, sp(15, 8, 7, 0x15),                                   // ftoi4 vf8, vf7
        lo(9, 0, 1, 1, 1), NOP,
        0x80000000u | sp(15, 3, 8, 0x35), NOP,                      // sqi vf8, (vi3++)
        lo(0x29, 0, 1, 0, -12), NOP,                                // ibne vi1, vi0, loop
        NOPL, NOP,
        NOPL, NOP | 0x40000000, NOPL, NOP};
    std::memcpy(&s.vu[0x8000], code, sizeof code); s.vu_micro_written = true;
    for (int r = 1; r <= 4; r++) for (int c = 0; c < 4; c++) s.vu1.vf[r].f[c] = (r - 1 == c) ? 1.5f : 0.125f * r;
    for (int i = 0; i < 200; i++) { float v[4] = {(float)i, (float)(i * 3 % 71), 5.0f + i % 13, 1.0f}; std::memcpy(&s.vu[0xC000 + (16 + i) * 16], v, 16); }
    const double t = now();
    for (int i = 0; i < 2000; i++) s.vu_run(1, 0);
    const double ms = now() - t;
    std::printf("VU1: %8.1f ms  (%.1f M cap lenh/s)  check %016llx\n", ms, 2000.0 * (3 + 200 * 13 + 2) / ms / 1000, (unsigned long long)hash(&s.vu[0xC000], 0x4000));
}
static void ad(System& s, u32 r, u64 v) { s.gs.write(r, v); }
static int min_area = -1;
static void gs_setup(System& s) {
    s.gs.reset();
    if (min_area >= 0) s.gs.jit_min_area = min_area;
    ad(s, 0x4C, 0ull | 10ull << 16);                 // FRAME: page 0, 640 wide, PSMCT32
    ad(s, 0x4E, 140ull | 1ull << 24);                // ZBUF: PSMZ24
    ad(s, 0x40, 0ull | 639ull << 16 | 447ull << 48);
    ad(s, 0x47, 1 | 6 << 1 | 0 << 4 | 1 << 16 | 2 << 17);   // alpha > 0, Z >=
    ad(s, 0x42, 0x44);                               // (Cs - Cd) * As + Cd
    ad(s, 0x1A, 1);
    // 256x256 PSMT8 texture at 0x2800 with a 32-bit CLUT at 0x3000
    ad(s, 0x50, (u64)0x2800 << 32 | 4ull << 48 | 0x13ull << 56); ad(s, 0x51, 0); ad(s, 0x52, 256ull | 256ull << 32); ad(s, 0x53, 0);
    for (u32 i = 0; i < 256 * 256 / 8; i++) ad(s, 0x54, 0x0706050403020100ull * 1 + i * 0x0101010101010101ull);
    ad(s, 0x50, (u64)0x3000 << 32 | 1ull << 48); ad(s, 0x51, 0); ad(s, 0x52, 16ull | 16ull << 32); ad(s, 0x53, 0);
    for (u32 i = 0; i < 128; i++) ad(s, 0x54, (u64)(0x80000000u | i * 0x030201) << 32 | (0x80000000u | i * 0x010203));
    ad(s, 0x06, 0x2800ull | 4ull << 14 | 0x13ull << 20 | 8ull << 26 | 8ull << 30 | 1ull << 34 | 0ull << 35 | 0x3000ull << 37);
    ad(s, 0x14, 1 << 5);                             // bilinear
}
static void vtx(System& s, int x, int y, u32 z, float u, float v, u32 rgba) {
    ad(s, 0x01, rgba | (u64)fb(1.0f) << 32); ad(s, 0x02, (u64)fb(v) << 32 | fb(u)); ad(s, 0x05, (u64)(x * 16) | (u64)(y * 16) << 16 | (u64)z << 32);
}
static void gs_run(System& s, const char* name, int frames, int size, bool tri) {
    gs_setup(s);
    const double t = now();
    for (int f = 0; f < frames; f++) {
        ad(s, 0x00, (tri ? 4u : 6u) | (tri ? 8u : 0u) | 0x10 | 0x40);
        for (int y = 0; y < 448; y += size) {
            if (tri) {
                ad(s, 0x00, 4u | 8 | 0x10 | 0x40);
                for (int x = 0; x <= 640; x += size) { vtx(s, x, y, 100 + f, x / 256.f, y / 256.f, 0x80808080); vtx(s, x, y + size, 100 + f, x / 256.f, (y + size) / 256.f, 0x80406080); }
            } else for (int x = 0; x < 640; x += size) { vtx(s, x, y, 100 + f, 0, 0, 0x80808080); vtx(s, x + size, y + size, 100 + f, 1, 1, 0x80808080); }
        }
    }
    s.gs.sync();
    const double ms = now() - t;
    std::printf("GS %-22s %8.1f ms/khung  check %016llx\n", name, ms / frames, (unsigned long long)hash(s.gs.vram.data(), s.gs.vram.size() * 4));
}
// untextured fill (flat or gouraud), bilinear 32-bit texture, and a 16-bit frame (not generated: C++ either way)
static void gs_fill(System& s, const char* name, u32 prim, u64 frame_psm, bool ct32) {
    gs_setup(s);
    if (frame_psm) ad(s, 0x4C, 10ull << 16 | frame_psm << 24);
    if (ct32) ad(s, 0x06, 0x2800ull | 4ull << 14 | 8ull << 26 | 8ull << 30 | 1ull << 34);
    const double t = now();
    for (int f = 0; f < 5; f++) {
        ad(s, 0x00, prim);
        for (int y = 0; y < 448; y += 32) {
            if ((prim & 7) == 6) for (int x = 0; x < 640; x += 32) { vtx(s, x, y, 100 + f, 0, 0, 0x80808080); vtx(s, x + 32, y + 32, 100 + f, 1, 1, 0x80808080); }
            else { ad(s, 0x00, prim); for (int x = 0; x <= 640; x += 32) { vtx(s, x, y, 100 + f, x / 256.f, y / 256.f, 0x80FF8040); vtx(s, x, y + 32, 100 + f, x / 256.f, (y + 32) / 256.f, 0x804080FF); } }
        }
    }
    s.gs.sync();
    const double ms = now() - t;
    std::printf("GS %-22s %8.1f ms/khung  check %016llx\n", name, ms / 5, (unsigned long long)hash(s.gs.vram.data(), s.gs.vram.size() * 4));
}
static void gs_hidden(System& s) {   // overdraw that fails the depth test
    gs_setup(s);
    ad(s, 0x00, 6u | 0x10 | 0x40); vtx(s, 0, 0, 1000, 0, 0, 0x80808080); vtx(s, 640, 448, 1000, 1, 1, 0x80808080);
    const double t = now();
    for (int f = 0; f < 10; f++) { vtx(s, 0, 0, 5, 0, 0, 0x80808080); vtx(s, 640, 448, 5, 1, 1, 0x80808080); }
    s.gs.sync();
    const double ms = now() - t;
    std::printf("GS %-22s %8.1f ms/khung  check %016llx\n", "bi che (Z loai)", ms / 10, (unsigned long long)hash(s.gs.vram.data(), s.gs.vram.size() * 4));
}
int main(int argc, char** argv) {   // optional arguments: number of GS threads, "nojit" for the C++ GS rasterizer
    auto s = std::make_unique<System>();
    if (argc > 1) s->gs.set_threads(std::atoi(argv[1]));
    if (argc > 2 && std::string(argv[2]) == "nojit") s->gs.set_jit(false);
    if (argc > 3) min_area = std::atoi(argv[3]);
    vu_bench(*s);
    gs_run(*s, "tam giac 16px", 5, 16, true);
    gs_run(*s, "tam giac 64px", 5, 64, true);
    gs_run(*s, "sprite 32px", 5, 32, false);
    gs_hidden(*s);
    gs_fill(*s, "phang + tron", 6u | 0x40, 0, false);
    gs_fill(*s, "gouraud", 4u | 8, 0, false);
    gs_fill(*s, "texture 32-bit", 4u | 8 | 0x10 | 0x40, 0, true);
    gs_fill(*s, "khung 16-bit (C++)", 4u | 8 | 0x10 | 0x40, 2, false);
    gs_run(*s, "tam giac 4px", 3, 4, true);
    gs_run(*s, "tam giac 8px", 3, 8, true);
    gs_run(*s, "sprite 8px", 3, 8, false);
}
