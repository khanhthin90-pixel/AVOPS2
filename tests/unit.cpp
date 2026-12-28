#include <fstream>
#include "../src/ps2.hpp"
#include <initializer_list>
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
using ps2::u32;
static void run(ps2::System& s, std::initializer_list<u32> code, int n) {
    s.reset(); u32 a = 0x1000;
    for (u32 w : code) { s.ee_write(a, w, 4); a += 4; }
    s.ee.pc = 0x80001000; s.ee.npc = 0x80001004;
    s.ee.run(n);
}
// ---- VU microcode assembler (just what the tests need) ----
namespace vu {
using ps2::u32;
const u32 NOP = 0x000002FF, E = 0x40000000, NOPL = 0x8000033C;   // upper NOP, E bit, lower "move vf0, vf0"
static u32 up(u32 dest, u32 ft, u32 fs, u32 fd, u32 fn) { return dest << 21 | ft << 16 | fs << 11 | fd << 6 | fn; }
static u32 sp(u32 dest, u32 ft, u32 fs, u32 op) { return dest << 21 | ft << 16 | fs << 11 | (op >> 2) << 6 | 0x3C | (op & 3); }
static u32 lo(u32 op, u32 dest, u32 it, u32 is, int imm) { return op << 25 | dest << 21 | it << 16 | is << 11 | (imm & 0x7FF); }
static u32 lsp(u32 dest, u32 it, u32 is, u32 op) { return 0x80000000u | sp(dest, it, is, op); }
static u32 ialu(u32 id, u32 is, u32 it, u32 fn) { return 0x80000000u | up(0, it, is, id, fn); }
}
static void load_micro(ps2::System& s, u32 base, std::initializer_list<u32> pairs) {   // lower, upper, ...
    u32 a = base;
    for (u32 w : pairs) { std::memcpy(&s.vu[a], &w, 4); a += 4; }
    s.vu_micro_written = true;
}
static void vu_tests(ps2::System& s) {
    using namespace vu;
    using ps2::u64;
    // VCALLMS runs a VU0 program that shares registers with macro mode
    s.reset();
    load_micro(s, 0, {NOPL, up(15, 2, 1, 3, 0x28) | E, NOPL, NOP});        // add.xyzw vf3, vf1, vf2
    for (int c = 0; c < 4; c++) { s.ee.vf[1].f[c] = (float)c; s.ee.vf[2].f[c] = 10.0f; }
    { u32 a = 0x1000; s.ee_write(a, 0x4A000038, 4); s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(1); }
    CHECK(s.ee.vf[3].f[0] == 10.0f && s.ee.vf[3].f[3] == 13.0f);
    CHECK(s.ee.vctl[26] == 2 && s.tty.find("chua ho tro") == std::string::npos);

    // loop: the branch right after isubiu tests the value from before it
    s.reset();
    load_micro(s, 0, {
        lo(0x08, 0, 1, 0, 3), NOP,                  // 0 iaddiu vi1, vi0, 3
        NOPL, NOP,
        lo(0x08, 0, 2, 2, 1), NOP,                  // 2 loop: iaddiu vi2, vi2, 1
        lo(0x09, 0, 1, 1, 1), NOP,                  // 3 isubiu vi1, vi1, 1
        lo(0x29, 0, 1, 0, -3), NOP,                 // 4 ibne vi1, vi0, loop
        NOPL, NOP,                                  // 5 delay slot
        NOPL, NOP | E, NOPL, NOP});
    s.vu_run(0, 0);
    CHECK(s.ee.vi[2] == 4);

    // clip flags become visible four instructions after CLIP
    s.reset();
    for (int c = 0; c < 4; c++) { s.ee.vf[1].f[c] = 2.0f; s.ee.vf[2].f[c] = 1.0f; }
    load_micro(s, 0, {
        NOPL, sp(14, 2, 1, 0x1F),                   // clipw.xyz vf1, vf2w
        lo(0x1C, 0, 2, 0, 0), NOP,                  // fcget vi2 (too early)
        NOPL, NOP, NOPL, NOP,
        lo(0x1C, 0, 3, 0, 0), NOP | E,              // fcget vi3
        NOPL, NOP});
    s.vu_run(0, 0);
    CHECK(s.ee.vi[2] == 0 && s.ee.vi[3] == 0x15);

    // FCSET lands four pairs later, like CLIP, and does not cancel a CLIP still in flight
    s.reset();
    for (int c = 0; c < 4; c++) { s.ee.vf[1].f[c] = 2.0f; s.ee.vf[2].f[c] = 1.0f; }
    load_micro(s, 0, {
        NOPL, sp(14, 2, 1, 0x1F),                   // 0 clipw.xyz vf1, vf2w
        NOPL, NOP, NOPL, NOP,
        0x11u << 25, NOP,                           // 3 fcset 0
        lo(0x1C, 0, 2, 0, 0), NOP,                  // 4 fcget vi2: the CLIP has landed, FCSET not yet
        NOPL, NOP, NOPL, NOP,
        lo(0x1C, 0, 3, 0, 0), NOP | E,              // 7 fcget vi3: now FCSET
        NOPL, NOP});
    s.vu_run(0, 0);
    CHECK(s.ee.vi[2] == 0x15 && s.ee.vi[3] == 0);

    // Q keeps its old value until the divide finishes; WAITQ waits for it
    s.reset();
    s.ee.vf[1].f[0] = 8.0f; s.ee.vf[2].f[0] = 2.0f;
    load_micro(s, 0, {
        0x80000000u | (2u << 16) | (1u << 11) | 0x3BC, NOP,          // div Q, vf1x, vf2x
        NOPL, up(8, 0, 1, 3, 0x1C),                                  // mulq.x vf3, vf1  (old Q = 0)
        lsp(0, 0, 0, 0x3B), NOP,                                     // waitq
        NOPL, up(8, 0, 1, 4, 0x1C) | E,                              // mulq.x vf4, vf1
        NOPL, NOP});
    s.vu_run(0, 0);
    CHECK(s.ee.vf[3].f[0] == 0.0f && s.ee.vf[4].f[0] == 32.0f);

    // UNPACK: sign extension, V4-5, write mask with STROW, skipping write
    s.reset();
    for (u32 w : {0x01000102u,                                    // stcycl cl=2 wl=1
                  0x69020000u, 0x0002FFFFu, 0x0004FFFDu, 0x00060005u,   // v3-16 x2 at 0
                  0x01000101u, 0x6F010008u, 0x0000FFFFu,          // v4-5 at 8
                  0x30000000u, 11u, 22u, 33u, 44u, 0x20000000u, 0x55555555u,
                  0x7C010009u, 1u, 2u, 3u, 4u}) s.vif_word(1, w);   // masked v4-32 at 9: all from row
    auto mem = [&](u32 q, int c) { u32 v; std::memcpy(&v, &s.vu[0xC000 + q * 16 + c * 4], 4); return v; };
    CHECK(mem(0, 0) == 0xFFFFFFFFu && mem(0, 1) == 2 && mem(0, 2) == 0xFFFFFFFDu);
    CHECK(mem(2, 0) == 4 && mem(2, 1) == 5 && mem(2, 2) == 6 && mem(1, 0) == 0);
    CHECK(mem(8, 0) == 0xF8 && mem(8, 3) == 0x80);
    CHECK(mem(9, 0) == 11 && mem(9, 3) == 44);

    // End to end: DMA chain on VIF1 -> MPG + UNPACK + MSCAL -> XGKICK draws a sprite
    s.reset();
    s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
    std::vector<u32> p;
    p.push_back(0x4A060000);                          // mpg 6 pairs at 0
    for (u32 w : {lo(0x40, 0, 1, 0, 0) | (26u << 6 | 0x3C), NOP,     // xtop vi1
                  lsp(0, 0, 1, 0x6C), NOP,                          // xgkick vi1
                  NOPL, NOP | E, NOPL, NOP, NOPL, NOP, NOPL, NOP}) p.push_back(w);
    p.insert(p.end(), {0x03000010, 0x02000020, 0x01000101});          // base 16, offset 32, stcycl 1 1
    p.push_back(0x6C058000);                          // unpack v4-32 x5 at TOPS
    const u64 tag = 1ull | (1ull << 15) | (4ull << 60), regs = 0xEEEE;   // A+D x4, EOP
    for (u64 v : {tag, regs, (u64)6, (u64)0x00, (u64)0x80123456, (u64)0x01, (u64)0, (u64)0x05,
                  (u64)(64u * 16) | ((u64)(32u * 16) << 16), (u64)0x05}) { p.push_back((u32)v); p.push_back((u32)(v >> 32)); }
    p.push_back(0x14000000);                          // mscal 0
    while (p.size() % 4) p.push_back(0);
    std::memcpy(&s.ram[0x10000], p.data(), p.size() * 4);
    s.ee_write(0x10009010, 0x10000, 4); s.ee_write(0x10009020, (u32)p.size() / 4, 4); s.ee_write(0x10009000, 0x101, 4);
    u32 count = 0;
    for (u32 w : s.gs.vram) count += w == 0x80123456;
    CHECK(s.xgkicks == 1 && count == 64 * 32);
    CHECK(s.vif[1].top == 16 && s.vif[1].tops == 48);

    // XGKICK: a store in the next pair still lands in the packet (PS2 reads VU1 memory one pair late)
    for (const u32 e_on_kick : {0u, E}) {
        s.reset();
        s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
        auto put = [&](u32 q, u64 lo_, u64 hi_) { std::memcpy(&s.vu[0xC000 + q * 16], &lo_, 8); std::memcpy(&s.vu[0xC008 + q * 16], &hi_, 8); };
        put(0, 1ull | (1ull << 15) | (4ull << 60), 0xEEEE);      // A+D x4, EOP
        put(1, 6, 0x00); put(2, 0x80123456, 0x01); put(3, 0, 0x05); put(4, 0, 0x05);   // second corner still missing
        s.vu1.vf[1].d[0] = (u64)(64u * 16) | ((u64)(32u * 16) << 16); s.vu1.vf[1].d[1] = 0x05;
        load_micro(s, 0x8000, {lsp(0, 0, 0, 0x6C), NOP | e_on_kick,       // xgkick vi0
                               lo(0x01, 15, 0, 1, 4), NOP,               // sq vf1, 4(vi0)
                               NOPL, NOP | E, NOPL, NOP});
        s.vu_run(1, 0);
        u32 drawn = 0;
        for (u32 w : s.gs.vram) drawn += w == 0x80123456;
        CHECK(s.xgkicks == 1 && drawn == 64 * 32);
    }

    // A sprite that textures from its own target, one pixel down and right (GTA San Andreas' colour
    // filter), must read the picture as it was: not the pixels it has just written
    {
        s.reset();
        s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
        s.gs.write(0x00, 6); s.gs.write(0x01, 0x800000FF);
        s.gs.write(0x05, 0); s.gs.write(0x05, (8u * 16) | ((u64)(8u * 16) << 16));                    // red 8x8 block
        s.gs.write(0x06, (10ull << 14) | (10ull << 26) | (9ull << 30) | (1ull << 34) | (1ull << 35));  // TEX0 = the frame, DECAL
        s.gs.write(0x00, 0x116);
        s.gs.write(0x03, 0); s.gs.write(0x05, 16 | (16ull << 16));
        s.gs.write(0x03, (32u * 16) | ((u64)(32u * 16) << 16)); s.gs.write(0x05, (33u * 16) | ((u64)(33u * 16) << 16));
        s.gs.sync();
        u32 red = 0;
        for (u32 w : s.gs.vram) red += w == 0x800000FF;
        CHECK(red == 64 + 64 - 49);
    }

    // F9 capture: VU timing lines and triangles larger than the screen are reported
    {
        s.reset();
        s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
        s.gs.capture = 1;
        load_micro(s, 0x8000, {NOPL, NOP | E, NOPL, NOP});
        s.vu_run(1, 0);
        s.gs.write(0x00, 3); s.gs.write(0x05, 0); s.gs.write(0x05, 2000u * 16); s.gs.write(0x05, (u64)(10u * 16) << 16);
        std::vector<u32> out(1024 * 1024); int w = 0, h = 0; s.gs.render(out, w, h);
        CHECK(s.gs.report_ready);
        const std::string rep = s.gs.take_report();
        CHECK(rep.find("2x STAT VU1 cap lenh") != std::string::npos && rep.find("1x STAT tam giac lon hon man hinh") != std::string::npos);
        CHECK(rep.find("BIG prim=3 tu=PATH2/3") != std::string::npos);
        const std::vector<ps2::u8> dump = s.gs.take_dump();
        CHECK(dump.size() > (4u << 20) && !std::memcmp(dump.data(), "AVDUMP1", 7) && s.gs.dump.empty());
        std::ofstream("unit_dump.bin", std::ios::binary).write((const char*)dump.data(), (std::streamsize)dump.size());
    }

    // Interlaced output: the other field's lines may be woven in only if they hold the picture just before.
    // GT4's menu kept lines of the previous screen when the field did not alternate during a slow fade.
    {
        s.reset();
        s.gs.pmode = 1; s.gs.smode2 = 3; s.gs.dispfb1 = 10ull << 9; s.gs.display1 = (639ull << 32) | (447ull << 44);
        std::vector<u32> out(1024 * 1024); int w = 0, h = 0;
        auto show = [&](u32 grey, int field) {   // field < 0: nothing new was drawn
            std::fill(s.gs.vram.begin(), s.gs.vram.end(), grey * 0x010101u);
            if (field >= 0) s.gs.votes[0][field]++;
            s.gs.render(out, w, h);
        };
        auto lines = [&](int parity, u32 grey) {
            bool same = true;
            for (int y = parity; y < h; y += 2) for (int x = 0; x < w; x++) same = same && out[(size_t)y * w + x] == grey * 0x010101u;
            return same;
        };
        for (u32 grey = 16; grey <= 200; grey += 8) show(grey, 1);   // same field every time, steps too small to count as motion
        CHECK(w == 640 && h == 448 && lines(0, 200) && lines(1, 200));
        // Alternating fields during a slow fade must not preserve the previous screen in alternate scanlines.
        for (u32 grey = 16; grey <= 200; grey += 8) show(grey, (grey / 8) & 1);
        CHECK(lines(0, 200) && lines(1, 200));
        show(100, 0); show(104, 1);   // alternating fields keep both sets of lines
        CHECK(lines(0, 100) && lines(1, 104));
        show(104, -1);                // the same picture on the next vsync stays woven
        CHECK(lines(0, 100) && lines(1, 104));
        show(108, 1);                 // field repeated: the other lines are too old now
        CHECK(lines(0, 108) && lines(1, 108));
    }

    // The two fields are half a line apart. GT4 marks them with offsets of 4/16 and 12/16 (not 0 and 8),
    // and draws its text at 8/16 on both: the large textured draws decide
    {
        s.reset();
        s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
        s.gs.write(0x06, (10ull << 14) | (10ull << 26) | (9ull << 30) | (1ull << 34) | (1ull << 35));
        s.gs.pmode = 1; s.gs.smode2 = 3; s.gs.dispfb1 = 10ull << 9; s.gs.display1 = (639ull << 32) | (447ull << 44);
        std::vector<u32> out(1024 * 1024); int w = 0, h = 0;
        auto sprite = [&](u32 prim, u32 frac, u32 size) {
            s.gs.write(0x18, (u64)frac << 32); s.gs.write(0x00, prim); s.gs.write(0x03, 0);
            s.gs.write(0x05, (u64)frac << 16); s.gs.write(0x05, (size * 16) | ((u64)(size * 16 + frac) << 16));
        };
        for (u32 frac : {4u, 12u, 4u, 0u, 8u}) {
            sprite(0x116, frac, 200);                          // the scene
            for (int k = 0; k < 20; k++) sprite(0x116, 8, 16);  // text
            for (int k = 0; k < 4; k++) sprite(0x006, 8, 200);  // untextured fills
            s.gs.sync(); s.gs.render(out, w, h);
            CHECK(s.gs.last_field[0] == (frac >= 8));
        }
    }

    // No shaking: an object that does not move lands on the same screen lines from either field
    {
        double middle[2]{};
        for (int field = 0; field < 2; field++) for (u32 step = 0; step < 16; step++) {
            const u32 frac = field ? 12 : 4;
            s.reset();
            s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
            s.gs.pmode = 1; s.gs.smode2 = 3; s.gs.dispfb1 = 10ull << 9; s.gs.display1 = (639ull << 32) | (447ull << 44);
            s.gs.write(0x18, (u64)frac << 32); s.gs.write(0x00, 6); s.gs.write(0x01, 0x80FFFFFF);
            s.gs.write(0x05, (u64)(100u * 16 + step) << 16); s.gs.write(0x05, (64u * 16) | ((u64)(110u * 16 + step) << 16));
            s.gs.sync();
            std::vector<u32> out(1024 * 1024); int w = 0, h = 0; s.gs.render(out, w, h);
            double sum = 0, total = 0;
            for (int y = 0; y < h; y++) { const u32 v = out[(size_t)y * w] & 255; sum += (double)v * y; total += v; }
            middle[field] += sum / total / 16;
        }
        CHECK(std::abs(middle[0] - middle[1]) < 0.25);
        std::printf("field middles: %.3f %.3f\n", middle[0], middle[1]);
    }

    // No shaking: a still picture with sharp edges, drawn field after field, must stop changing on screen.
    // Motion used to be measured against interpolated lines, so the edges kept flipping (PS2 BIOS menu).
    {
        s.reset();
        s.gs.write(0x4C, 10ull << 16); s.gs.write(0x40, (639ull << 16) | (223ull << 48)); s.gs.write(0x47, 0);
        s.gs.pmode = 1; s.gs.smode2 = 3; s.gs.dispfb1 = 10ull << 9; s.gs.display1 = (639ull << 32) | (447ull << 44);
        std::vector<u32> out(1024 * 1024), before; int w = 0, h = 0;
        auto rect = [&](int x0, int y0, int x1, int y1, u32 rgb) {   // y in 1/16 pixel
            s.gs.write(0x00, 6); s.gs.write(0x01, 0x80000000ull | rgb);
            s.gs.write(0x05, (u64)(x0 * 16) | ((u64)y0 << 16)); s.gs.write(0x05, (u64)(x1 * 16) | ((u64)y1 << 16));
        };
        bool still = true;
        for (int n = 0; n < 10; n++) {
            s.gs.write(0x18, (u64)((n & 1) * 8) << 32);
            rect(0, 0, 640, 224 * 16, 0);
            for (int k = 0; k < 9; k++) rect(100 + k * 20, (20 + k * 21) * 16 + k * 2 + 1, 500, (22 + k * 21 + k % 4) * 16 + k * 2 + 6, 0xFFFFFF);
            s.gs.sync(); s.gs.render(out, w, h);
            if (n >= 4) still = still && out == before;
            before = out;
            s.gs.render(out, w, h);   // nothing drawn before the next vsync
            still = still && (n < 4 || out == before);
        }
        CHECK(still);
    }

    // macro mode: VCLIP clips huge values, FMAC ops set MAC / status flags, x / 0 keeps the sign
    s.reset();
    const bool jit_on = s.ee.use_jit; s.ee.use_jit = false;   // one instruction at a time
    auto macro = [&](u32 op) { s.ee_write(0x1000, 0x4A000000 | op, 4); s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(1); };
    s.ee.vf[1].w[0] = 0x7FFFFFFF; s.ee.vf[1].w[1] = 0xFFFFFFFF; s.ee.vf[1].f[2] = 0; s.ee.vf[2].f[3] = 1.0f;
    macro(sp(14, 2, 1, 0x1F));
    CHECK(s.ee.vctl[18] == 0x09);
    s.ee.vf[3].f[0] = 1.0f; s.ee.vf[4].f[0] = 2.0f;
    macro(up(8, 4, 3, 5, 0x2C));                                 // vsub.x vf5, vf3, vf4
    CHECK(s.ee.vctl[17] == 0x0080 && (s.ee.vctl[16] & 0xFFF) == 0x082);
    s.ee.vf[3].f[0] = -1.0f; s.ee.vf[4].f[0] = 0.0f;
    macro((4u << 16) | (3u << 11) | 0x3BC);                      // vdiv Q, vf3x, vf4x
    CHECK(s.ee.vctl[22] == 0xFF7FFFFF && (s.ee.vctl[16] & 0x30) == 0x20);
    s.ee.use_jit = jit_on;
}
static void spu_tests(ps2::System& s) {
    s.reset();
    auto w = [&](unsigned r, unsigned v) { s.iop_write(0x1F900000 + r, v, 2); };
    auto r = [&](unsigned a) { return s.iop_read(0x1F900000 + a, 2); };
    // two ADPCM blocks at 0x5000 by DMA: loop start, then end without repeat
    w(0x1A8, 0); w(0x1AA, 0x5000);
    s.iram[0x2001] = 0x04; s.iram[0x2011] = 0x01;
    s.iop_write(0x1F8010C0, 0x2000, 4); s.iop_write(0x1F8010C4, 0x00010008, 4); s.iop_write(0x1F8010C8, 0x01000201, 4);
    CHECK(s.iop_read(0x1F8010C8, 4) & 0x01000000);   // a manual transfer is still on the bus right after it starts
    w(0x1C0, 0); w(0x1C2, 0x5000); w(0x004, 0x1000);
    w(0x19C, 0); w(0x19E, 0x5008); w(0x19A, 0x8040); w(0x1A0, 1);
    CHECK(r(0x00A) == 0 && r(0x1CA) == 0x5001 && !(s.istat & (1 << 9)));   // the envelope starts from zero
    s.run_frame();   // 800 samples: far past both 28-sample blocks
    CHECK(!(s.iop_read(0x1F8010C8, 4) & 0x01000000));   // ... and over a frame later
    CHECK(s.iop_read(0x1F8010C0, 4) == 0x2020);
    CHECK(s.istat & (1 << 9));
    CHECK((r(0x7C2) & 4) && (r(0x340) & 1) && r(0x00A) == 0);
    w(0x19A, 0x8000);
    CHECK(!(r(0x7C2) & 4));
}

static void sound_tests(ps2::System& s) {
    auto w = [&](unsigned r, unsigned v) { s.iop_write(0x1F900000 + r, v, 2); };
    auto r = [&](unsigned a) { return s.iop_read(0x1F900000 + a, 2); };
    s.reset();   // one looping block of a square wave on core 0 / voice 0, heard through core 1
    w(0x1A8, 0); w(0x1AA, 0x5000);
    for (unsigned v : {0x0700u, 0x7777u, 0x7777u, 0x7777u, 0x9977u, 0x9999u, 0x9999u, 0x9999u}) w(0x1AC, v);
    w(0x1C0, 0); w(0x1C2, 0x5000); w(0x004, 0x1000);             // start address, 1:1 pitch
    w(0x000, 0x3FFF); w(0x002, 0);                               // left only
    w(0x006, 0x00FF); w(0x008, 0x1FC0);                          // instant attack, held sustain, fast release
    w(0x760, 0x3FFF); w(0x762, 0x3FFF); w(0x788, 0x3FFF); w(0x78A, 0x3FFF);
    w(0x19A, 0xC000); w(0x59A, 0xC000);
    w(0x1A0, 1);
    s.spu.out.clear();
    s.run_frame();
    int peak = 0, right = 0, flips = 0;
    for (size_t k = 0; k + 1 < s.spu.out.size(); k += 2) {
        peak = std::max<int>(peak, s.spu.out[k]); right = std::max(right, std::abs(s.spu.out[k + 1]));
        if (k && (s.spu.out[k] < 0) != (s.spu.out[k - 2] < 0)) flips++;
    }
    CHECK(s.spu.out.size() >= 1596 && s.spu.out.size() <= 1602);   // 48000 / 59.94 pairs per frame
    CHECK(peak > 20000 && right == 0);
    CHECK(flips >= 54 && flips <= 60);                             // 1714 Hz
    CHECK(r(0x00A) > 0x7000);
    w(0x1A4, 1);
    s.run_frame();
    CHECK(r(0x00A) == 0);
    s.spu.out.clear();
    s.run_frame();
    int after = 0;
    for (auto x : s.spu.out) after = std::max(after, std::abs(x));
    CHECK(after == 0);

    s.reset();   // AutoDMA on core 1: 256 left samples, then 256 right
    for (int k = 0; k < 256; k++) {
        const ps2::s16 l = 1000, rr = -2000;
        std::memcpy(&s.iram[0x3000 + 2 * k], &l, 2); std::memcpy(&s.iram[0x3200 + 2 * k], &rr, 2);
    }
    w(0x788, 0x3FFF); w(0x78A, 0x3FFF); w(0x59A, 0xC000); w(0x5B0, 2);
    s.spu.out.clear();
    s.iop_write(0x1F801500, 0x3000, 4); s.iop_write(0x1F801504, 0x00010100, 4); s.iop_write(0x1F801508, 0x01000201, 4);
    s.run_frame();
    CHECK(s.spu.out.size() >= 600);
    size_t at = 0;
    while (at + 1 < s.spu.out.size() && !s.spu.out[at]) at += 2;
    CHECK(at == 512 && at + 514 < s.spu.out.size());   // heard when playback reaches the half that was filled
    if (at + 514 < s.spu.out.size()) {
        CHECK(std::abs(s.spu.out[at] - 1000) <= 3 && std::abs(s.spu.out[at + 1] + 2000) <= 3);
        CHECK(std::abs(s.spu.out[at + 510] - 1000) <= 3 && s.spu.out[at + 512] == 0);   // 256 pairs, then silence
    }
}

static void spu_restart_tests(ps2::System& s) {   // stop one SPU2 DMA and start another before the next sample
    auto w = [&](unsigned r, unsigned v) { s.iop_write(0x1F900000 + r, v, 2); };
    for (int first_auto = 0; first_auto < 2; first_auto++) {
        s.reset();
        auto start = [&](bool autodma, u32 madr) {
            w(0x5B0, autodma ? 2 : 0);
            s.iop_write(0x1F801500, madr, 4); s.iop_write(0x1F801504, 0x00200010, 4); s.iop_write(0x1F801508, 0x01000201, 4);
        };
        start(first_auto, 0x3000);
        s.iop_write(0x1F801508, 0x00000201, 4);   // software stops it
        start(!first_auto, 0x8000);
        s.run_frame();                           // about 800 samples
        if (first_auto) {   // manual 0x800 bytes: done, and MADR moved by exactly that much
            CHECK(!(s.iop_read(0x1F801508, 4) & 0x01000000));
            CHECK(s.iop_read(0x1F801500, 4) == 0x8800);
        } else {            // AutoDMA 0x800 bytes: two fetches of 0x400, then done
            CHECK(s.iop_read(0x1F801500, 4) == 0x8800);
        }
    }
}

static void capture_tests(ps2::System& s) {   // a noise voice on core 1 shows up in its capture area
    s.reset();
    auto w = [&](unsigned r, unsigned v) { s.iop_write(0x1F900000 + r, v, 2); };
    w(0x59A, 0xDE00); w(0x584, 0); w(0x586, 0x80);          // noise on voice 23, fast noise clock
    w(0x400 + 23 * 16, 0x3FFF); w(0x400 + 23 * 16 + 6, 0x0F); w(0x400 + 23 * 16 + 8, 5);
    w(0x5A0, 0); w(0x5A2, 0x80);                            // key on
    for (int f = 0; f < 12; f++) s.run_frame();             // the noise register starts at zero and needs a while
    int heard = 0;
    for (int k = 0; k < 0x200; k++) heard += s.spu.ram[0x1800 + k] != 0;
    CHECK(heard > 100);
    for (int k = 0; k < 0x200; k++) CHECK(!s.spu.ram[0x1000 + k]);   // nothing from core 0
}

static void report_tests(ps2::System& s) {   // F9 asks for a report without waiting for a stall
    s.reset(); s.tty.clear();
    s.request_report();
    for (int f = 0; f < 5; f++) s.run_frame();
    CHECK(s.tty.find("HET BAO CAO") != std::string::npos && s.stall.reports == 0);
}

static void log_tests(ps2::System& s) {   // a repeating padman warning must not flood the log
    s.reset();
    for (int k = 0; k < 100; k++) {
        std::string line = "padman: *** VBLANK OVERLAP ***";
        s.print(line, '\n', "[IOP] ");
    }
    size_t n = 0;
    for (size_t at = 0; (at = s.tty.find("VBLANK OVERLAP", at)) != std::string::npos; at++) n++;
    CHECK(n == 3 && s.overlaps == 100);
}

static void spr_tests(ps2::System& s) {   // RAM -> scratchpad with tags -> back to RAM by destination chain
    s.reset();
    auto put = [&](unsigned a, unsigned v) { std::memcpy(&s.ram[a], &v, 4); };
    auto sp = [&](unsigned a) { unsigned v; std::memcpy(&v, &s.spr[a], 4); return v; };
    auto setsp = [&](unsigned a, unsigned v) { std::memcpy(&s.spr[a], &v, 4); };
    auto get = [&](unsigned a) { unsigned v; std::memcpy(&v, &s.ram[a], 4); return v; };
    // source chain: "ref" 1 qword from 0x3000, then "end" 1 qword following the tag; word 1 of the second tag is its source
    put(0x1000, 0x30000001); put(0x1004, 0x3000);
    put(0x1010, 0x70000001); put(0x1014, 0);
    put(0x3000, 0x11111111); put(0x1020, 0x22222222);
    s.ee_write(0x1000D480, 0, 4); s.ee_write(0x1000D420, 0, 4); s.ee_write(0x1000D430, 0x1000, 4); s.ee_write(0x1000D400, 0x145, 4);
    CHECK(sp(0x00) == 0x30000001 && sp(0x04) == 0x3000);
    CHECK(sp(0x10) == 0x11111111 && sp(0x30) == 0x22222222);
    // turn the tags into destination tags and write the results back
    setsp(0x00, 0x10000001); setsp(0x04, 0x4000);
    setsp(0x24, 0x5000);
    s.ee_write(0x1000D080, 0, 4); s.ee_write(0x1000D020, 0, 4); s.ee_write(0x1000D000, 0x104, 4);
    CHECK(get(0x4000) == 0x11111111 && get(0x5000) == 0x22222222);
    CHECK(!(s.ee_read(0x1000D000, 4) & 0x100));
}

static void perf_tests(ps2::System& s) {   // MFPC must follow EE cycles, or a game's clock never moves
    const u32 mtpc0 = 0x4080C801, mfpc0 = 0x4002C801, mfpc1 = 0x4003C803, mfps = 0x4004C800, mtps = 0x4085C800;
    s.reset();
    auto one = [&](u32 op, u32 cycles) { s.ee_write(0x1000, op, 4); s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(1); if (cycles) s.ee.cop0[9] += cycles; };
    s.ee.r[5].d[0] = 0x403E; one(mtps, 0);
    one(mtpc0, 5000); one(mfpc0, 0);
    CHECK(s.ee.r[2].w[0] == 5001);
    one(mfpc1, 0); CHECK(s.ee.r[3].w[0] >= 5000);
    one(mfps, 0); CHECK(s.ee.r[4].w[0] == 0x403E);   // the control register is not overwritten by MTPC
}

static void di_tests(ps2::System& s) {   // DI is one instruction late (the BIOS ExecPS2 path depends on it)
    const u32 di = 0x42000039, mfc0k0 = 0x401A6000, ori13 = 0x375A0013, mtc0k0 = 0x409A6000, syncp = 0x0000040F;
    for (bool jit : {false, true}) {
        auto go = [&](std::initializer_list<u32> code) {
            u32 a = 0x3000;
            for (u32 op : code) { s.ee_write(a, op, 4); a += 4; }
            s.ee.use_jit = jit;
            s.ee.cop0[12] = 0x70030001;   // kernel mode, IE, EIE, EDI
            s.ee.pc = 0x80003000; s.ee.npc = 0x80003004; s.ee.branch = false;
            s.ee.run((u32)code.size());
        };
        go({di, mfc0k0, ori13, mtc0k0});
        CHECK(s.ee.cop0[12] & 0x10000);                       // the old EIE was read and written back
        go({di, syncp, mfc0k0, ori13});
        CHECK(!(s.ee.cop0[12] & 0x10000) && !(s.ee.r[26].w[0] & 0x10000));   // DIntr: later reads see it off
    }
    s.ee.use_jit = true;
}
int main() {
    auto p = std::make_unique<ps2::System>(); auto& s = *p;
    run(s, {0x2401FFFF, 0x0001103C}, 2);                  // addiu at,-1 ; dsll32 v0,at,0
    CHECK(s.ee.r[2].d[0] == 0xFFFFFFFF00000000ull);
    run(s, {0x24010001, 0x50000002, 0x24020001, 0x24030001, 0x24040001}, 4);   // beql taken
    CHECK(s.ee.r[2].w[0] == 1); CHECK(s.ee.r[3].w[0] == 0); CHECK(s.ee.r[4].w[0] == 1);
    run(s, {0x24010005, 0x54000002, 0x24020001, 0x24030001}, 3);               // bnel not taken nullifies the slot
    CHECK(s.ee.r[2].w[0] == 0); CHECK(s.ee.r[3].w[0] == 1);
    run(s, {0x24010007, 0x70011389}, 2);                  // pcpyld v0,zero,at
    CHECK(s.ee.r[2].d[0] == 7 && s.ee.r[2].d[1] == 0);
    run(s, {0x34017FFF, 0x00011438, 0x70221D08}, 3);      // ori at,0x7FFF ; dsll v0,at,16 ; paddsh v1,at,v0
    CHECK(s.ee.r[3].d[0] == 0x7FFF7FFFull);
    run(s, {0x24010003, 0x70211F09, 0x70002030}, 3);      // pmulth v1,at,at ; pmfhl.lw a0
    CHECK(s.ee.r[3].w[0] == 9 && s.ee.r[4].w[0] == 9);
    run(s, {0x24010001, 0x042C0001}, 2);                  // teqi at,1 traps
    CHECK(((s.ee.cop0[13] >> 2) & 31) == 13);
    s.reset();                                            // Deci2 kputs is shown, not sent to the kernel
    {
        u32 a = 0x1000;
        for (u32 w : {0x2403007Cu, 0x24040010u, 0x24052000u, 0x0000000Cu}) { s.ee_write(a, w, 4); a += 4; }
        s.ee_write(0x2000, 0x3000, 4); s.ee_write(0x3000, 0x000A6968, 4);   // "hi\n"
        s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(4);
        CHECK(s.tty.find("[EE]  hi") != std::string::npos && s.ee.pc == 0x80001010);
    }
    s.reset();                                            // SPU2 STATX: 0 after reset, ready bit only in DMA mode
    for (u32 core : {0u, 0x400u}) {
        s.iop_write(0x1F90019A + core, 0x8000, 2);
        CHECK((s.iop_read(0x1F900344 + core, 2) & 0x7FF) == 0);
        s.iop_write(0x1F90019A + core, 0x8020, 2);
        CHECK(s.iop_read(0x1F900344 + core, 2) & 0x80);
        s.iop_write(0x1F90019A + core, 0x8000, 2);
        CHECK(!(s.iop_read(0x1F900344 + core, 2) & 0x80));
    }
    s.reset();                                            // stall report: EE polling an IO register forever
    {
        u32 a = 0x1000;
        for (u32 w : {0x3C011001u, 0x8C22F130u, 0x1000FFFEu, 0x00000000u}) { s.ee_write(a, w, 4); a += 4; }
        s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.stall_frames = 2;
        for (int k = 0; k < 8; k++) s.run_frame();
        CHECK(s.tty.find("BAO CAO TREO 1") != std::string::npos);
        CHECK(s.tty.find("EE doc IO 1000F130") != std::string::npos);
        CHECK(s.tty.find("EEM 80001000: 3C011001") != std::string::npos);
        s.stall_frames = 480;
    }
    {   // a loading bar that keeps advancing is not a stall; the same picture (or two flipping buffers) is
        auto park = [&] {
            s.reset();
            u32 a = 0x1000;
            for (u32 w : {0x3C011001u, 0x8C22F130u, 0x1000FFFEu, 0x00000000u}) { s.ee_write(a, w, 4); a += 4; }
            s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.stall_frames = 100;
            s.gs.pmode = 1; s.gs.dispfb1 = 10u << 9; s.gs.display1 = 447ull << 44;
            std::fill(s.gs.vram.begin(), s.gs.vram.end(), 0u);
        };
        park();
        for (u32 k = 0; k < 600; k++) { if (k % 60 == 0) s.gs.vram[1000 + k / 60] = 0xFFFFFFFF; s.run_frame(); }
        CHECK(s.tty.find("BAO CAO TREO") == std::string::npos);
        park();
        s.gs.vram[70 * 2048] = 1;                            // second buffer differs slightly
        for (u32 k = 0; k < 600; k++) { s.gs.dispfb1 = (10u << 9) | ((k / 16) & 1 ? 70u : 0u); s.run_frame(); }
        CHECK(s.tty.find("BAO CAO TREO 1") != std::string::npos);
        s.stall_frames = 480;
    }
    {   // TLB: invalid entry uses the general vector, no entry the refill vector
        auto tlbwi = [&](u32 index, u32 hi, u32 lo0, u32 lo1) {
            s.ee.cop0[0] = index; s.ee.cop0[5] = 0; s.ee.cop0[10] = hi; s.ee.cop0[2] = lo0; s.ee.cop0[3] = lo1;
            s.ee_write(0x1000, 0x42000002, 4);
            s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(1);
        };
        auto load_from = [&](u32 va) {
            s.ee_write(0x1000, 0x8C220000, 4);                  // lw v0,0(at)
            s.ee.cop0[12] &= ~6u; s.ee.r[1].d[0] = va; s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(1);
        };
        s.reset();
        tlbwi(1, 0xE0000000, 0, 0);
        load_from(0xE0000000); CHECK(s.ee.pc == 0x80000180u || s.ee.pc == 0xBFC00380u);
        load_from(0xD0000000); CHECK(s.ee.pc == 0x80000000u || s.ee.pc == 0xBFC00200u);
        // two entries for one page: overwriting one must leave the other's mapping
        s.reset();
        const u32 lo = (0x300u << 6) | 7;                       // physical 300000h, dirty, valid, global
        tlbwi(2, 0xC0000000, lo, lo); tlbwi(3, 0xC0000000, lo, lo); tlbwi(2, 0xE0000000, 0, 0);
        s.ee_write(0x300000, 0x1234, 4);
        load_from(0xC0000000); CHECK(s.ee.r[2].w[0] == 0x1234);
    }
    for (bool jit : {false, true}) {                        // the first fault shows how control got there
        s.reset(); s.ee.use_jit = jit;
        s.ee_write(0x1000, 0x3C022403, 4); s.ee_write(0x1004, 0x00400008, 4); s.ee_write(0x1008, 0, 4);   // lui v0; jr v0
        s.ee.cop0[12] &= ~6u;                                    // ERL from reset would leave addresses unmapped
        s.ee.pc = 0x80001000; s.ee.npc = 0x80001004; s.ee.run(8);
        CHECK(s.tty.find("nhay toi 80001000") != std::string::npos);
        CHECK(s.tty.find("nhay toi 24030000") != std::string::npos);
        CHECK(s.tty.find(jit ? "JIT=1" : "JIT=0") != std::string::npos);
        s.ee.use_jit = true;
    }
    for (u32 v1 : {0x07000000u, 0x12Cu}) {                 // a garbage syscall number is dumped at the caller
        s.reset(); s.ee_write(0x1000, 0x0000000C, 4);
        s.ee.r[3].d[0] = v1; s.ee.pc = 0x80001000; s.ee.npc = 0x80001004;
        s.ee.run(1);
        CHECK((s.tty.find("syscall bat thuong v1=07000000 tai 80001000") != std::string::npos) == (v1 == 0x07000000u));
    }
    s.reset(); s.skip_fmv = true;                          // the fallback that skips movies
    run(s, {0x8C820040, 0x03E00008, 0x8C420000}, 1);      // sceMpegIsEnd pattern returns 1 at once
    CHECK(s.ee.r[2].w[0] == 1 && s.ee.pc == s.ee.r[31].w[0]);
    s.reset();                                            // IPU after FDEC: sequence_end_code, not busy
    s.ee_write(0x10002000, 0x40000000, 4);
    CHECK(s.ee_read64(0x10002000) == 0x1B7);
    s.skip_fmv = false;
    CHECK(s.romdir().empty() || !s.romver().empty());
    vu_tests(s);
    spu_tests(s);
    sound_tests(s); spu_restart_tests(s); capture_tests(s); report_tests(s);
    log_tests(s);
    { ps2::System p; perf_tests(p); }
    spr_tests(s); di_tests(s);
    s.reset();                                            // RDRAM handshake reports two devices
    s.ee_write(0x1000F430, 0x00210000, 4);
    CHECK(s.ee_read(0x1000F440, 4) == 0x1F); CHECK(s.ee_read(0x1000F440, 4) == 0x1F); CHECK(s.ee_read(0x1000F440, 4) == 0);
    s.reset();                                            // IOP OTC DMA
    s.iop_write(0x1F8010E0, 0x10000C, 4); s.iop_write(0x1F8010E4, 4, 4); s.iop_write(0x1F8010E8, 0x11000002, 4);
    CHECK(s.iop_read(0x10000C, 4) == 0x100008); CHECK(s.iop_read(0x100000, 4) == 0xFFFFFF);
    s.reset();                                            // SIO2: poll the pad in port 1
    s.buttons = 0x4000;                                   // Cross
    s.iop_write(0x1F808200, 5 << 8, 4);
    for (int b : {0x01, 0x42, 0x00, 0x00, 0x00}) s.iop_write(0x1F808260, b, 1);
    s.iop_write(0x1F808268, 1, 4);
    CHECK(s.iop_read(0x1F80826C, 4) == 0x1100);
    const unsigned want[5] = {0xFF, 0x41, 0x5A, 0xFF, 0xBF};
    for (unsigned w : want) CHECK(s.iop_read(0x1F808264, 1) == w);
    {   // GS: upload a 16S image, copy it inside VRAM, read it back through another copy
        auto g = std::make_unique<ps2::System>(); g->gs.reset();
        auto ad = [&](ps2::u32 r, ps2::u64 v) { g->gs.write(r, v); };
        ad(0x50, 1ull << 48 | 0x0Aull << 56); ad(0x51, 0); ad(0x52, 4ull | 4ull << 32); ad(0x53, 0);
        for (int k = 0; k < 4; k++) ad(0x54, 0x1111222233334444ull + k);
        const std::vector<u32> before(g->gs.vram.begin(), g->gs.vram.begin() + 2048);
        ad(0x50, 0ull | 1ull << 16 | 0x0Aull << 24 | 0x100ull << 32 | 1ull << 48 | 0x0Aull << 56); ad(0x53, 2);
        CHECK(std::equal(before.begin(), before.end(), g->gs.vram.begin() + 0x100 * 64));
    }
    {   // fog: F = 0 gives FOGCOL, F = 255 keeps the colour
        auto g = std::make_unique<ps2::System>(); g->gs.reset();
        auto ad = [&](ps2::u32 r, ps2::u64 v) { g->gs.write(r, v); };
        ad(0x4C, 1ull << 16); ad(0x4E, 1ull << 32); ad(0x40, 63ull << 16 | 63ull << 48); ad(0x47, 0); ad(0x3D, 0x0000FF);
        ad(0x00, 6 | 0x20); ad(0x01, 0x8000FF00); ad(0x04, 0); ad(0x04, 16 * 4 | 16ull * 4 << 16);
        CHECK((g->gs.vram[0] & 0xFFFFFF) == 0x0000FF);
        ad(0x00, 6 | 0x20); ad(0x04, 255ull << 56); ad(0x04, 16 * 4 | 16ull * 4 << 16 | 255ull << 56);
        CHECK((g->gs.vram[0] & 0xFFFFFF) == 0x00FF00);
    }
    {   // MSKPATH3: each unmask lets exactly one queued packet through
        auto g = std::make_unique<ps2::System>(); g->gs.reset();
        auto packet = [&](ps2::u64 colour) {
            ps2::Q tag{}, data{};
            tag.d[0] = 1ull | 0x8000ull | 1ull << 60; tag.d[1] = 0xE;
            data.d[0] = colour; data.d[1] = 0x3D;
            g->path3(tag); g->path3(data);
        };
        g->vif_word(1, 0x06008000);
        packet(0x111111); packet(0x222222); packet(0x333333);
        CHECK((g->gs.reg[0x3D] & 0xFFFFFF) == 0);
        g->vif_word(1, 0x06000000); g->vif_word(1, 0x06008000);
        CHECK((g->gs.reg[0x3D] & 0xFFFFFF) == 0x111111);
        g->vif_word(1, 0x06000000); g->vif_word(1, 0x06008000);
        CHECK((g->gs.reg[0x3D] & 0xFFFFFF) == 0x222222 && g->path3_held.size() == 2);
    }
    {   // GTA San Andreas polls both ports in one transfer; the empty port 2 must not mark port 1 as missing
        s.iop_write(0x1F808268, 0xC, 4);
        s.iop_write(0x1F808200, 0x00140540, 4); s.iop_write(0x1F808204, 0x00140541, 4); s.iop_write(0x1F808208, 0, 4);
        for (int b : {0x01, 0x42, 0, 0, 0, 0x01, 0x42, 0, 0, 0}) s.iop_write(0x1F808260, b, 1);
        s.iop_write(0x1F808268, 1, 4);
        CHECK(s.iop_read(0x1F80826C, 4) == 0x1100);
        s.iop_write(0x1F808204, 0, 4);
    }
    {   // DualShock 2: config mode, analog, model id, pressure mode
        auto xfer = [&](std::vector<int> c, int len) {
            c.resize(len, 0);
            s.iop_write(0x1F808268, 0xC, 4);
            s.iop_write(0x1F808200, len << 8, 4);
            for (int b : c) s.iop_write(0x1F808260, b, 1);
            s.iop_write(0x1F808268, 1, 4);
            std::vector<unsigned> r;
            for (int k = 0; k < len; k++) r.push_back(s.iop_read(0x1F808264, 1));
            return r;
        };
        xfer({1, 0x43, 0, 1}, 5);
        xfer({1, 0x44, 0, 1, 3}, 9);
        CHECK(xfer({1, 0x45}, 9)[3] == 0x03);
        CHECK(xfer({1, 0x41}, 9)[5] == 0x03);
        xfer({1, 0x4F, 0, 0xFF, 0xFF, 0x03}, 9);
        xfer({1, 0x43, 0, 0}, 9);
        auto r = xfer({1, 0x42}, 21);
        CHECK(r[1] == 0x79 && r[4] == 0xBF && r[9 + 6] == 0xFF && r[9 + 5] == 0x00);   // Cross pressed, Circle not
    }
    {   // GS: two 8x2 CLUT blocks at neighbouring block addresses must not overwrite each other
        s.reset();
        auto& g = s.gs;
        auto upload = [&](ps2::u64 dbp, u32 first) {
            g.write(0x50, (dbp << 32) | (1ull << 48)); g.write(0x51, 0); g.write(0x52, 8 | (2ull << 32)); g.write(0x53, 0);
            for (u32 i = 0; i < 16; i += 2) g.write(0x54, (first + i) | ((ps2::u64)(first + i + 1) << 32));
        };
        upload(0x2F00, 1000); upload(0x2F01, 2000);
        for (u32 v = 0; v < 16; v++) {
            bool found = false;
            for (u32 k = 0; k < 64; k++) found |= g.vram[0x2F00 * 64 + k] == 1000 + v;
            CHECK(found);
        }
        // a full-screen sprite (takes the multithreaded path on multi-core machines) covers every pixel once
        g.write(0x4C, 10ull << 16); g.write(0x40, (639ull << 16) | (223ull << 48)); g.write(0x47, 0);
        g.write(0x00, 6); g.write(0x01, 0x80123456); g.write(0x05, 0); g.write(0x05, (640u * 16) | ((224u * 16) << 16));
        u32 count = 0;
        for (u32 w : g.vram) count += w == 0x80123456;
        CHECK(count == 640 * 224);
    }
    {   // CDVD: ReadCd of two sectors through IOP DMA channel 3
        std::string image(4 * 2048, '\0');
        for (size_t k = 0; k < image.size(); k++) image[k] = (char)(k / 2048 * 16 + k % 7);
        std::ofstream("unit_disc.bin", std::ios::binary) << image;
        s.reset();
        s.cd.disc.file = std::make_shared<std::ifstream>("unit_disc.bin", std::ios::binary);
        s.cd.disc.sectors = 4; s.cd.disc.type = 0x12;
        s.iop_write(0x1F8010B0, 0x2000, 4); s.iop_write(0x1F8010B4, (2 << 16) | 0x200, 4); s.iop_write(0x1F8010B8, 0x41000200, 4);
        for (int v : {1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0}) s.iop_write(0x1F402005, v, 1);
        s.iop_write(0x1F402004, 6, 1);
        CHECK(s.iop_read(0x1F402005, 1) & 0x80);                       // busy
        for (int k = 0; k < 100; k++) s.cd_tick(1000);
        CHECK(s.iop_read(0x1F402005, 1) == 0x4E);
        CHECK(s.iop_read(0x1F402008, 1) == 3);
        CHECK(std::memcmp(&s.iram[0x2000], image.data() + 2048, 4096) == 0);
        CHECK(s.ee_read(0x1F40200F, 1) == 0x12);                       // visible from the EE too
        s.cd.disc.eject();
    }
    std::remove("unit_disc.bin");
    {   // PSMT4 upload lands on the hardware nibble positions, one nibble per texel of a block
        s.reset();
        s.gs.write(0x50, (1ull << 48) | (0x14ull << 56)); s.gs.write(0x51, 0); s.gs.write(0x52, 32 | (16ull << 32)); s.gs.write(0x53, 0);
        for (int k = 0; k < 32; k++) s.gs.write(0x54, k == 0 ? 0x21ull : k == 4 ? 0x3ull : k == 8 ? 0x4ull : 0);   // (0,0) (1,0) (0,2) (0,4)
        const ps2::u8* m = (const ps2::u8*)s.gs.vram.data();
        auto nib = [&](int n) { return (m[n / 2] >> ((n & 1) * 4)) & 15; };
        CHECK(nib(0) == 1 && nib(8) == 2 && nib(65) == 3 && nib(192) == 4);
    }
    {   // MSKPATH3 shows in GIF_STAT and holds PATH3 data until unmasked (GTA San Andreas waits on M3P)
        s.reset();
        s.vif_word(1, 0x06008000);
        CHECK(s.ee_read(0x10003020, 4) & 2);
        ps2::Q tag{}; tag.d[0] = 1 | (1ull << 15) | (1ull << 60); tag.d[1] = 0xE;   // one A+D write
        ps2::Q data{}; data.d[0] = 0x1234; data.d[1] = 0x42;                        // ALPHA_1
        s.ee_write128(0x10006000, tag); s.ee_write128(0x10006000, data);
        CHECK(s.gs.reg[0x42] == 0 && ((s.ee_read(0x10003020, 4) >> 24) & 31) == 2);
        s.vif_word(1, 0x06000000);
        CHECK(s.gs.reg[0x42] == 0x1234 && (s.ee_read(0x10003020, 4) & 0x1F000042) == 0);
    }
    {   // FRAME in a depth format (PSMZ32 / Z24 / Z16) must use the depth block order, as textures and Z do
        s.reset();
        auto draw = [&](unsigned long long psm) {
            s.gs.write(0x4C, (10ull << 16) | (psm << 24)); s.gs.write(0x4E, 0x100ull | (1ull << 32));
            s.gs.write(0x40, (639ull << 16) | (447ull << 48)); s.gs.write(0x47, 0x30000); s.gs.write(0x18, 0);
            s.gs.write(0x00, 6); s.gs.write(0x01, 0x80F8F8F8); s.gs.write(0x05, 0); s.gs.write(0x05, 16 | (16u << 16));
        };
        draw(0x30);
        CHECK(s.gs.vram[24 * 64] == 0x80F8F8F8); CHECK(s.gs.vram[0] == 0);       // block 24, not block 0
        s.reset(); draw(0x32);
        CHECK(reinterpret_cast<const ps2::u16*>(s.gs.vram.data())[24 * 128] == 0xFFFF);
    }
    {   // the threaded GS must leave VRAM bit for bit like the single-threaded one
        auto draw_random = [](ps2::System& g, unsigned seed) {
            auto rnd = [&](unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; };
            auto ad = [&](u32 r, ps2::u64 v) { g.gs.write(r, v); };
            g.gs.reset();
            ad(0x1A, 1);
            for (int step = 0; step < 6000; step++) {
                if (step % 40 == 0) {   // new target, sometimes a buffer that was just used as texture or the Z buffer
                    static const u32 fbp[] = {0, 70, 140, 210}, psm[] = {0, 1, 2, 0x0A};
                    ad(0x4C, fbp[rnd(4)] | 10ull << 16 | (ps2::u64)psm[rnd(4)] << 24);
                    ad(0x4E, (rnd(8) ? 140u : 0u) | 1ull << 24 | (ps2::u64)rnd(2) << 32);
                    ad(0x40, 639ull << 16 | 447ull << 48);
                    ad(0x47, 1 << 16 | (ps2::u64)(1 + rnd(3)) << 17);
                    ad(0x42, 0x44);
                    static const u32 tbp[] = {0x2800, 0x2900, 0, 70 * 32}, tpsm[] = {0, 2, 0x13, 0x14, 0x1B, 0x24};
                    const u32 t = rnd(4), f = rnd(6);
                    ad(0x08, rnd(4) | rnd(4) << 2 | 7u << 4 | 200ull << 14 | 3ull << 24 | 100ull << 34);
                    ad(0x3B, rnd(256) | (ps2::u64)rnd(2) << 15 | (ps2::u64)rnd(256) << 32);
                    ad(0x06, tbp[t] | 4ull << 14 | (ps2::u64)tpsm[f] << 20 | 8ull << 26 | 8ull << 30 | 1ull << 34 | 0x3000ull << 37);
                    ad(0x14, rnd(2) << 5);
                }
                if (step % 97 == 0) {   // upload over a texture, a palette or a frame buffer
                    static const u32 dbp[] = {0x2800, 0x3000, 0, 140 * 32};
                    ad(0x50, (ps2::u64)dbp[rnd(4)] << 32 | 1ull << 48); ad(0x51, 0); ad(0x52, 16ull | 16ull << 32); ad(0x53, 0);
                    for (int i = 0; i < 128; i++) ad(0x54, (ps2::u64)rnd(65536) << 40 | (ps2::u64)rnd(65536) << 8);
                }
                if (step % 53 == 0) {   // 8-bit upload over a texture, unaligned base and offset
                    ad(0x50, (ps2::u64)(0x2800 + 0x100 * rnd(2) + rnd(2) * 8) << 32 | 4ull << 48 | 0x13ull << 56); ad(0x51, (ps2::u64)rnd(64) << 32 | (ps2::u64)rnd(64) << 48);
                    ad(0x52, 64ull | 64ull << 32); ad(0x53, 0);
                    for (int i = 0; i < 512; i++) ad(0x54, (ps2::u64)rnd(65536) * 0x0001000300050007ull);
                }
                const bool sprite = rnd(4) == 0;
                ad(0x00, (sprite ? 6u : 3u) | 8 | (rnd(2) << 4) | (rnd(2) << 6) | 0x100);
                const int ox = (int)rnd(640), oy = (int)rnd(440), size = 4 + (int)rnd(rnd(10) ? 40 : 300);
                for (int k = 0; k < (sprite ? 2 : 3); k++) {
                    const int x = std::min(639, ox + (k ? (int)rnd(size) : 0)), y = std::min(447, oy + (k ? (int)rnd(size) : 0));
                    ad(0x01, 0x80000000u | rnd(65536) << 8 | rnd(256)); ad(0x03, rnd(4096) | rnd(4096) << 16);
                    ad(0x05, (ps2::u64)(x * 16) | (ps2::u64)(y * 16) << 16 | (ps2::u64)rnd(1000) << 32);
                }
            }
            g.gs.sync();
        };
        for (unsigned seed = 1; seed <= 4; seed++) {
            auto one = std::make_unique<ps2::System>(), many = std::make_unique<ps2::System>();
            many->gs.set_threads(1 + (int)seed);
            draw_random(*one, seed); draw_random(*many, seed);
            CHECK(one->gs.vram == many->gs.vram);
        }
    }
    {   // a flat triangle must write exactly its own depth, or GEQUAL drops stripes of the next 2D layer (GTA III menu)
        for (unsigned z : {1000u, 65534u, 65535u}) {
            auto g = std::make_unique<ps2::System>();
            ps2::Gs& gs = g->gs;
            gs.write(0x4C, 10ull << 16); gs.write(0x4E, 0x100ull | 2ull << 24); gs.write(0x40, (639ull << 16) | (447ull << 48));
            gs.write(0x47, 3ull << 16); gs.write(0x18, 0);   // depth test ALWAYS, Z16
            gs.write(0x00, 3); gs.write(0x01, 0x800000FFu);
            for (auto [x, y] : {std::pair<int, int>{0, 0}, {601, 3}, {7, 397}}) gs.write(0x05, (ps2::u64)(x * 16) | (ps2::u64)(y * 16) << 16 | (ps2::u64)z << 32);
            gs.sync();
            const auto* half = reinterpret_cast<const ps2::u16*>(gs.vram.data());
            int exact = 0, wrong = 0;
            for (size_t i = 0x100 * 4096; i < 0x200 * 4096; i++) { exact += half[i] == z; wrong += half[i] && half[i] != z; }
            CHECK(exact > 100000 && wrong == 0);
        }
    }
    {   // the recompiler rechecks micro memory only when told: both ways a game writes it must tell
        using namespace vu;
        auto g = std::make_unique<ps2::System>();
        g->vu1.vf[1].f[0] = 3.0f;
        const u32 add[4] = {NOPL, up(8, 1, 0, 2, 0x28) | E, NOPL, NOP};   // add.x vf2, vf0, vf1
        const u32 two[4] = {NOPL, up(8, 1, 1, 2, 0x28) | E, NOPL, NOP};   // add.x vf2, vf1, vf1
        for (int k = 0; k < 4; k++) g->ee_write(0x11008000 + k * 4, add[k], 4);
        g->vu_run(1, 0);
        CHECK(g->vu1.vf[2].f[0] == 3.0f);
        for (int k = 0; k < 4; k++) g->ee_write(0x11008000 + k * 4, two[k], 4);
        g->vu_run(1, 0);
        CHECK(g->vu1.vf[2].f[0] == 6.0f);
        g->vif_word(1, 0x4A020000);                                       // MPG, 2 pairs at 0
        for (int k = 0; k < 4; k++) g->vif_word(1, add[k]);
        g->vu_run(1, 0);
        CHECK(g->vu1.vf[2].f[0] == 3.0f);
    }
    {   // VU1 flag hack: flags are dropped only while nothing in micro memory can read them
        using namespace vu;
        auto g = std::make_unique<ps2::System>();
        g->vu1.vf[1].f[0] = -1.0f;
        load_micro(*g, 0x8000, {NOPL, up(8, 1, 0, 2, 0x28) | E, NOPL, NOP});          // add.x vf2, vf0, vf1
        g->vu_run(1, 0);
        CHECK(g->vu1.vf[2].f[0] == -1.0f && g->vu1.mac == 0);
        load_micro(*g, 0x8000, {NOPL, up(8, 1, 0, 2, 0x28), NOPL, NOP, NOPL, NOP, NOPL, NOP,
                                lo(0x1A, 0, 3, 2, 0), NOP | E, NOPL, NOP});           // ... fmand vi3, vi2
        g->vu1.vi[2] = 0xFFFF;
        g->vu_run(1, 0);
        CHECK(g->vu1.vi[3] == 0x80 && g->vu1.mac == 0x80);                             // sign flag of x
    }
    {   // VIFcode i bit: interrupt after the command, VIF1 and its DMA stop until FBRST.STC (FIFA 13 waits on this)
        auto g = std::make_unique<ps2::System>();
        ps2::System& s = *g;
        auto put = [&](u32 a, std::initializer_list<u32> w) { for (u32 x : w) { s.ee_write(a, x, 4); a += 4; } };
        auto stat = [&] { return s.ee_read(0x10003C00, 4); };
        auto mark = [&] { return s.ee_read(0x10003C30, 4); };
        auto str = [&] { return s.ee_read(0x10009000, 4) & 0x100; };
        auto irq = [&] { return s.ee_read(0x1000F000, 4) & (1u << 5); };
        auto ack = [&] { s.ee_write(0x1000F000, 1u << 5, 4); };
        auto kick = [&](u32 tadr, u32 chcr) { s.ee_write(0x10009030, tadr, 4); s.ee_write(0x10009020, 0, 4); s.ee_write(0x10009000, chcr, 4); };
        auto resume = [&] { s.ee_write(0x10003C10, 8, 4); };

        // two stops in one chain: CNT (2 qwords), then END (1 qword)
        s.reset();
        put(0x2000, {0x10000002, 0, 0, 0,
                     0x80000000, 0x07001111, 0, 0,          // NOP with i, then MARK
                     0x80000000, 0x07002222, 0, 0,
                     0x70000001, 0, 0, 0,
                     0x07003333, 0, 0, 0});
        kick(0x2000, 0x185);
        CHECK(str() && irq() && (stat() & 0xC00) == 0xC00 && mark() == 0);
        CHECK(s.ee_read(0x10003C80, 4) == 0x80000000u);     // VIF1_CODE names the code that stopped it
        ack(); resume();
        CHECK(str() && irq() && mark() == 0x1111);          // second i bit: a second interrupt of its own
        ack(); resume();
        CHECK(!str() && !irq() && !(stat() & 0xC00) && mark() == 0x3333);
        CHECK((s.ee_read(0x1000E010, 4) & 2) && (s.ee_read(0x10009000, 4) >> 28) == 7);

        // MARK with the i bit interrupts without stopping
        s.reset();
        put(0x2000, {0x70000001, 0, 0, 0, 0x87000044, 0x07000055, 0, 0});
        kick(0x2000, 0x185);
        CHECK(!str() && irq() && mark() == 0x55 && !(stat() & 0x400));

        // VIF1_ERR.MII masks both
        s.reset();
        s.ee_write(0x10003C20, 1, 4);
        put(0x2000, {0x70000001, 0, 0, 0, 0x80000000, 0x07000066, 0, 0});
        kick(0x2000, 0x185);
        CHECK(!str() && !irq() && mark() == 0x66 && s.ee_read(0x10003C20, 4) == 1);

        // DIRECT: the interrupt waits for the command's data
        s.reset();
        s.vif_word(1, 0xD0000001);
        CHECK(!irq());
        ps2::Q z{}; s.vif_quad(1, z);
        CHECK(irq() && (stat() & 0x400));

        // TTE: a stop inside the tag words holds that tag's data until the resume
        s.reset();
        put(0x2000, {0x70000001, 0, 0x80000000, 0, 0x07000077, 0, 0, 0});
        kick(0x2000, 0x1C5);
        CHECK(str() && irq() && mark() == 0);
        resume();
        CHECK(!str() && mark() == 0x77);
    }
    {   // IOP USB host controller (OHCI) with nothing plugged in: GT4's USBD.IRX resets it and polls
        auto g = std::make_unique<ps2::System>();
        ps2::System& s = *g;
        s.reset();
        auto rd = [&](u32 off) { return s.iop_read(0xBF801600 + off, 4); };
        auto wr = [&](u32 off, u32 v) { s.iop_write(0xBF801600 + off, v, 4); };
        CHECK(rd(0x00) == 0x10);
        wr(0x34, 0x1234); wr(0x04, 0x80);
        wr(0x08, 1);
        CHECK((rd(0x08) & 1) == 0);                                  // the reset bit clears by itself
        CHECK((rd(0x04) & 0xC0) == 0xC0 && rd(0x34) == 0x2EDF);      // suspended, registers back to default
        wr(0x10, 0x80000042); wr(0x14, 0x40);
        CHECK(rd(0x10) == 0x80000002 && rd(0x14) == 0x80000002);     // one mask, set here and cleared there
        wr(0x0C, 0xFFFFFFFF);
        CHECK(rd(0x0C) == 0);                                        // write 1 to clear
        wr(0x18, 0x12345);
        CHECK(rd(0x18) == 0x12300);
        CHECK((rd(0x48) & 0xFF) == 2 && rd(0x54) == 0 && rd(0x58) == 0);
        wr(0x54, 0x100); wr(0x54, 0x10);
        CHECK(rd(0x54) == 0x100);                                    // powered, still empty
        wr(0x54, 0x200);
        CHECK(rd(0x54) == 0);
        wr(0x50, 0x10000);
        CHECK(rd(0x54) == 0x100 && rd(0x58) == 0x100);               // global power on
    }
    {   // Dual-layer DVD: layer 1 detection, table of contents and sector IDs (cdvdman checks both)
        using ps2::u8; using ps2::u32;
        const auto path = std::filesystem::temp_directory_path() / "avops2_dual_layer_test.iso";
        auto build = [&](bool dual) {
            const u32 volume = 64, total = 128;
            std::vector<u8> img(total * 2048, 0);
            auto le = [&](size_t at, u32 v) { std::memcpy(&img[at], &v, 4); };
            auto pvd = [&](u32 lsn) { std::memcpy(&img[lsn * 2048], "\x01" "CD001", 6); le(lsn * 2048 + 80, volume); };
            pvd(16);
            if (dual) pvd(volume);
            le(16 * 2048 + 158, 20); le(16 * 2048 + 166, 2048);   // root directory
            u8* e = &img[20 * 2048];
            e[0] = 46; e[32] = 12; std::memcpy(e + 33, "SYSTEM.CNF;1", 12);
            le(20 * 2048 + 2, 21); le(20 * 2048 + 10, 32);
            std::memcpy(&img[21 * 2048], "BOOT2 = cdrom0:\\X;1\r\n", 22);
            std::ofstream(path, std::ios::binary).write((const char*)img.data(), (std::streamsize)img.size());
        };
        auto g = std::make_unique<ps2::System>();
        ps2::System& s = *g;
        std::string error;
        auto sector = [&](u8 cmd, u32 lbn) {   // issue an N command and collect the sector over DMA channel 3
            std::memset(&s.iram[0x1000], 0, 2064);
            s.idma[3].madr = 0x1000; s.idma[3].bcr = (1u << 16) | (2064 / 4); s.idma[3].chcr = 0x01000000;
            for (int k = 0; k < 4; k++) s.cd_write(0x05, (u8)(lbn >> (8 * k)));
            for (int k = 0; k < 4; k++) s.cd_write(0x05, (u8)(1u >> (8 * k)));
            s.cd_write(0x04, cmd);
            s.cd_tick(100000);
            return &s.iram[0x1000];
        };
        auto psn = [](const u8* p) { return (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; };
        build(false);
        CHECK(s.insert_disc(path, error) && s.cd.disc.layer1 == 0);
        const u8* p = sector(0x09, 0);
        CHECK(p[0] == 0x04 && p[14] == 0 && p[23] == 0);
        s.eject_disc();
        build(true);
        CHECK(s.insert_disc(path, error) && s.cd.disc.layer1 == 64);
        p = sector(0x09, 0);
        CHECK(p[0] == 0x24 && (p[14] & 0x60) && !(p[14] & 0x10));
        CHECK(((u32)p[21] << 16 | (u32)p[22] << 8 | p[23]) - 0x30000 + 1 == 64);   // cdvdman's formula
        p = sector(0x08, 63);
        CHECK(p[0] == 0x20 && psn(p) == 0x30000 + 63);
        p = sector(0x08, (64 + 16) - 16);   // layer 1 descriptor: cdvdman asks the drive for layer1_start + 16 - 16
        CHECK(p[0] == 0x21 && psn(p) == 0x30000 && !std::memcmp(p + 13, "CD001", 5));
        s.eject_disc();
        std::filesystem::remove(path);
    }
    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
