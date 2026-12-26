// IPU tests: commands, FIFOs and the two DMA channels, driven through the EE registers like a game does.
#include "../src/ps2.hpp"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
using namespace ps2;

namespace {
const u32 CMD = 0x10002000, CTRL = 0x10002010, BPR = 0x10002020, TOPR = 0x10002030, FIFO_OUT = 0x10007000, FIFO_IN = 0x10007010;
const u32 FROM = 0x1000B000, TO = 0x1000B400, D_STAT = 0x1000E010;
const u32 IN = 0x100000, OUT = 0x200000, TAG = 0x300000;

struct Bits {   // bit stream writer, most significant bit first
    std::vector<u8> b; int used = 0;
    Bits& put(u32 v, int n) {
        while (n--) {
            if (!used) b.push_back(0);
            b.back() |= (u8)(((v >> n) & 1) << (7 - used));
            used = (used + 1) & 7;
        }
        return *this;
    }
    Bits& code(const char* s) { for (; *s; s++) if (*s != ' ') put((u32)(*s - '0'), 1); return *this; }
    Bits& align() { used = 0; return *this; }
};

struct Rig {
    System s;
    u32 r(u32 a) { return s.ee_read(a, 4); }
    void w(u32 a, u32 v) { s.ee_write(a, v, 4); }
    bool busy() { return r(CTRL) >> 31; }
    std::vector<u8> data;   // the stream at IN; it survives start(), which clears the memory
    void place() {
        std::memset(&s.ram[IN], 0, data.size() + 64);
        if (!data.empty()) std::memcpy(&s.ram[IN], data.data(), data.size());
    }
    u32 load(const std::vector<u8>& d) {   // returns the size in qwords
        data = d; place();
        return (u32)((d.size() + 15) / 16);
    }
    void send(u32 qwc) { w(TO + 0x10, IN); w(TO + 0x20, qwc); w(TO, 0x101); }
    void receive(u32 qwc, u32 at = OUT) { w(FROM + 0x10, at); w(FROM + 0x20, qwc); w(FROM, 0x100); }
    void start() { s.reset(); w(CMD, 0); place(); }
};

// One intra macroblock (frame DCT) whose six blocks are flat: DC differences only
Bits flat_macroblock(int luma_diff) {
    Bits b;
    // size 3: "101"; luma block 1 carries the difference, the others add nothing
    b.code("101").put((u32)luma_diff, 3).code("10");
    for (int k = 0; k < 3; k++) b.code("100 10");
    for (int k = 0; k < 2; k++) b.code("00 10");
    return b;
}
const u32 BDEC_INTRA = 0x20000000u | 1u << 27 | 1u << 26 | 1u << 16;   // MBI, DCR, quantiser code 1
}

int main() {
    auto rig = std::make_unique<Rig>();
    Rig& g = *rig;
    System& s = g.s;

    // FDEC and IPU_BP
    g.start();
    g.send(g.load({0x00, 0x00, 0x01, 0xB3, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0}));
    g.w(CMD, 0x40000000);
    CHECK(!g.busy() && g.r(CMD) == 0x000001B3 && g.r(TOPR) == 0x000001B3);
    g.w(CMD, 0x40000000 | 32);
    CHECK(g.r(CMD) == 0x12345678);
    g.w(CMD, 0x40000000 | 4);
    CHECK(g.r(CMD) == 0x23456789);
    CHECK((g.r(BPR) & 0x7F) == 36);
    CHECK(s.intc_stat & (1u << 8));

    // A command waits for data, and goes on when the DMA channel brings it
    g.start();
    g.load({1, 2, 3, 4, 5, 6, 7, 8});
    s.intc_stat = 0;
    g.w(CMD, 0x40000000);
    CHECK(g.busy() && g.r(CMD + 4) == 0x80000000u && !(s.intc_stat & (1u << 8)));
    g.send(1);
    CHECK(!g.busy() && g.r(CMD) == 0x01020304 && (s.intc_stat & (1u << 8)));
    CHECK(!(g.r(TO) & 0x100) && (g.r(D_STAT) & (1u << 4)));

    // The input FIFO takes 8 qwords; the two in the decoder's window are replaced from it
    g.start();
    g.send(20);
    CHECK((g.r(CTRL) & 0xF) == 8 && g.r(TO + 0x20) == 12);
    g.w(CMD, 0x40000000);
    CHECK((g.r(BPR) >> 16) == 1 && ((g.r(BPR) >> 8) & 0xF) == 8 && g.r(TO + 0x20) == 11);

    // VDEC: macroblock_address_increment, macroblock_type, motion_code, dmvector
    {
        Bits b;
        b.code("011").code("0000 0001 000").code("01").code("0001 1").code("0000 11 1").code("11").code("0000 0000").put(0, 32);
        g.start();
        g.send(g.load(b.b));
        g.w(CMD, 0x30000000);
        CHECK(g.r(CMD) == (2u | 3u << 16));
        g.w(CMD, 0x30000000);
        CHECK(g.r(CMD) == (0x23u | 11u << 16));
        g.w(CTRL, 1u << 24);
        g.w(CMD, 0x30000000 | 1u << 26);
        CHECK(g.r(CMD) == (17u | 2u << 16));
        g.w(CTRL, 2u << 24);
        g.w(CMD, 0x30000000 | 1u << 26);
        CHECK(g.r(CMD) == (1u | 5u << 16));
        g.w(CMD, 0x30000000 | 2u << 26);
        CHECK(g.r(CMD) == (0xFFFCu | 7u << 16));   // -4
        g.w(CMD, 0x30000000 | 3u << 26);
        CHECK(g.r(CMD) == (0xFFFFu | 2u << 16));
        g.w(CMD, 0x30000000);                       // no such code
        CHECK(g.r(CMD) == 0 && (g.r(CTRL) & Ipu::ECD));
    }

    // BDEC: a flat intra macroblock, then the start code that follows it
    {
        Bits b = flat_macroblock(4);                // DC 128 + 4, times 8, gives a level of 132
        b.align().code("0000 0000 0000 0000 0000 0001 1011 0111").put(0, 32);
        const u32 q = g.load(b.b);
        g.start();
        g.send(q);
        g.receive(48);
        g.w(CMD, BDEC_INTRA);
        CHECK(!g.busy() && !(g.r(FROM) & 0x100) && (g.r(D_STAT) & (1u << 3)));
        const s16* mb = (const s16*)&s.ram[OUT];
        bool luma = true, chroma = true;
        for (int k = 0; k < 256; k++) luma = luma && mb[k] == 132;
        for (int k = 256; k < 384; k++) chroma = chroma && mb[k] == 128;
        CHECK(luma && chroma);
        CHECK((g.r(CTRL) & Ipu::SCD) && !(g.r(CTRL) & Ipu::ECD) && g.r(TOPR) == 0x000001B7);
        CHECK(((g.r(CTRL) >> 8) & 0x3F) == 0x3F);

        // The same without an output channel: it waits, and the FIFO can be read by hand
        g.start();
        g.send(q);
        g.w(CMD, BDEC_INTRA);
        CHECK(g.busy() && ((g.r(CTRL) >> 4) & 0xF) == 8);
        Q v{};
        for (int k = 0; k < 48; k++) { s.ee_read128(FIFO_OUT, v); CHECK(v.sh[0] == (k < 32 ? 132 : 128)); }
        CHECK(!g.busy() && ((g.r(CTRL) >> 4) & 0xF) == 0);

        // Input a qword at a time by hand, output two qwords at a time
        g.start();
        g.w(CMD, BDEC_INTRA);
        g.receive(2);
        for (u32 k = 0; k < q && g.busy(); k++) { std::memcpy(&v, &s.ram[IN + k * 16], 16); s.ee_write128(FIFO_IN, v); }
        for (u32 at = 2; at < 48; at += 2) { CHECK(!(g.r(FROM) & 0x100)); g.receive(2, OUT + at * 16); }
        CHECK(!g.busy() && ((const s16*)&s.ram[OUT])[383] == 128);

        // Suspended by D_ENABLEW, the channels move nothing until they are released
        g.start();
        std::memset(&s.ram[OUT], 0, 768);
        g.w(0x1000F590, 0x10000);
        g.send(q); g.receive(48);
        g.w(CMD, BDEC_INTRA);
        CHECK(g.busy() && g.r(TO + 0x20) == q && g.r(FROM + 0x20) == 48);
        g.w(0x1000F590, 0);
        CHECK(!g.busy() && ((const s16*)&s.ram[OUT])[0] == 132);

        // A source chain of one-qword tags; stopped in the middle and resumed
        g.start();
        for (u32 k = 0; k < q; k++) {
            g.w(TAG + k * 16, 1u | (k + 1 == q ? 0u : 3u << 28));
            g.w(TAG + k * 16 + 4, IN + k * 16);
        }
        g.receive(48);
        g.w(TO + 0x30, TAG); g.w(TO + 0x20, 0); g.w(TO, 0x105);
        g.w(CMD, BDEC_INTRA);
        CHECK(!g.busy() && !(g.r(TO) & 0x100) && ((const s16*)&s.ram[OUT])[0] == 132);

        // IDEC: two macroblocks in a row, converted to RGB32
        Bits slice;
        Bits first = flat_macroblock(4);
        slice.code("1");                                        // macroblock_type intra
        for (size_t k = 0; k < first.b.size() * 8 - (first.used ? 8 - first.used : 0); k++) slice.put((first.b[k / 8] >> (7 - k % 8)) & 1, 1);
        slice.code("1").code("1");                              // increment 1, intra
        Bits second = flat_macroblock(4);
        for (size_t k = 0; k < second.b.size() * 8 - (second.used ? 8 - second.used : 0); k++) slice.put((second.b[k / 8] >> (7 - k % 8)) & 1, 1);
        slice.align().code("0000 0000 0000 0000 0000 0001 0000 0000").put(0, 32);
        g.start();
        g.send(g.load(slice.b));
        g.receive(0xFFFF);
        g.w(CMD, 0x10000000 | 1u << 16);
        CHECK(!g.busy() && g.r(FROM + 0x20) == 0xFFFF - 128 && (g.r(CTRL) & Ipu::SCD));
        const u8* px = &s.ram[OUT];                             // level 132 with neutral chroma
        CHECK(px[0] == 135 && px[1] == 135 && px[2] == 135 && px[3] == 0x80);
        CHECK(px[1024] == 140);                                 // the DC prediction carries on: 136
    }

    // SETIQ, then an AC coefficient through it
    {
        std::vector<u8> matrix(64, 16);
        g.start();
        g.load(matrix);
        g.send(4);
        g.w(CMD, 0x50000000);
        CHECK(!g.busy());
        Bits b;
        b.code("100").code("11 0").code("10");                  // DC, (run 0, level 1), end of block
        for (int k = 0; k < 3; k++) b.code("100 10");
        for (int k = 0; k < 2; k++) b.code("00 10");
        b.put(0xFFFFFFFF, 32).put(0, 32);
        g.w(CMD, 0);
        g.send(g.load(b.b));
        g.receive(48);
        g.w(CMD, 0x20000000 | 1u << 27 | 1u << 26 | 16u << 16);   // quantiser 32: the coefficient is 32
        const s16* mb = (const s16*)&s.ram[OUT];
        CHECK(!g.busy() && mb[0] > 128 && mb[7] < 128 && mb[0] + mb[7] == 256 && mb[0] == mb[16]);
    }

    // CSC, SETTH and the RGB16 output
    {
        std::vector<u8> raw(384, 128);
        for (int k = 0; k < 256; k++) raw[k] = 235;
        raw[0] = 16; raw[1] = 16;
        g.start();
        g.send(g.load(raw));
        g.receive(64);
        g.w(CMD, 0x70000000 | 1);
        CHECK(!g.busy());
        const u8* px = &s.ram[OUT];
        CHECK(px[0] == 0 && px[3] == 0x80 && px[8] == 255 && px[10] == 255);
        g.start();
        g.send(g.load(raw));
        g.receive(32);
        g.w(CMD, 0x90000000 | 8);                               // SETTH: below 8 is transparent
        g.w(CMD, 0x70000000 | 1u << 27 | 1);
        const u16* c = (const u16*)&s.ram[OUT];
        CHECK(!g.busy() && c[0] == 0 && c[2] == 0x7FFF);
    }

    // SETVQ and PACK to four-bit indices
    {
        std::vector<u8> clut(32, 0);
        clut[2] = 0x1F;                                         // entry 1: red
        clut[5] = 0x7C;                                         // entry 2: blue
        g.start();
        g.send(g.load(clut));
        g.w(CMD, 0x60000000);
        CHECK(!g.busy());
        std::vector<u8> rgb(1024, 0);
        for (int p = 0; p < 256; p++) { rgb[4 * p + (p & 1 ? 2 : 0)] = 255; rgb[4 * p + 3] = 0x80; }
        g.w(CMD, 0);
        g.send(g.load(rgb));
        g.receive(8);
        g.w(CMD, 0x80000000 | 1);
        CHECK(!g.busy() && !(g.r(FROM) & 0x100) && s.ram[OUT] == 0x21 && s.ram[OUT + 127] == 0x21);
    }

    // Soft reset ends a command and empties both FIFOs
    g.start();
    g.send(2);
    g.w(CMD, 0x70000000 | 4);
    CHECK(g.busy());
    s.intc_stat = 0;
    g.w(CTRL, 1u << 30);
    CHECK(!g.busy() && (g.r(CTRL) & 0xFF) == 0 && g.r(BPR) == 0 && (s.intc_stat & (1u << 8)));

    // Arbitrary data must neither crash nor stick: each command ends or waits for more
    {
        u32 x = 12345;
        auto next = [&] { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; };
        g.start();
        for (int round = 0; round < 3000; round++) {
            for (u32 k = 0; k < 1024; k++) {
                const u32 v = next();
                std::memcpy(&s.ram[IN + k * 4], &v, 4);
                if (round & 1) s.ram[IN + k * 4 + (v & 3)] = 0;   // more zeroes: long codes and start codes
            }
            g.w(CTRL, next() & 0x07F30000);
            g.w(CMD, 0);
            u32 cmd = (1 + next() % 8) << 28 | (next() & 0x0FFFFFFF);
            if ((cmd >> 28) >= Ipu::CSC) cmd &= 0xFC000003;
            g.w(CMD, cmd);
            g.send(256);
            g.receive(0xFFFF);
            if (g.busy()) g.w(CTRL, 1u << 30);
            g.w(TO, 0); g.w(FROM, 0);
            CHECK(!g.busy());
        }
    }

    // With the IPU bypassed the channels end at once and movies report their end
    g.start();
    s.skip_fmv = true;
    g.send(20);
    CHECK(!(g.r(TO) & 0x100) && !g.busy());
    g.w(CMD, 0x30000000);
    CHECK(g.r(CMD) == 0x1B7);

    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
