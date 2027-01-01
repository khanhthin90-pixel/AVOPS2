// The IOP restarted as a PlayStation (needs no BIOS: with an empty ROM the IOP just runs nops)
#include "../src/ps2.hpp"
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
using ps2::u32;
// The GPU ports. The EE side is driven the way PS1DRV does it: it reads the command ring at 1CB40000h, keeps
// GPUSTAT in MSCOM and moves DMA data with EE DMA channel 7.
static void gpu_tests(ps2::System& s) {
    using ps2::u8;
    auto start = [&] { s.reset(); s.ee_write(0x1000F240, 0x80100, 4); };
    auto slot = [&](u32 i, u32 w) { return s.ee_read(0x1CB40000 + i * 16 + w * 4, 4); };
    auto gp0 = [&](u32 v) { s.iop_write(0x1F801810, v, 4); };
    auto gp1 = [&](u32 v) { s.iop_write(0x1F801814, v, 4); };
    auto stat = [&] { return s.iop_read(0x1F801814, 4); };
    auto put = [&](u32 a, u32 v) { s.iop_write(a, v, 4); };
    auto d7 = [&](u32 madr, u32 qwc, u32 chcr) { s.ee_write(0x1000C810, madr, 4); s.ee_write(0x1000C820, qwc, 4); s.ee_write(0x1000C800, chcr, 4); };
    auto d7_busy = [&] { return (s.ee_read(0x1000C800, 4) & 0x100) != 0; };
    auto settle = [&] { s.gpu_tick(1u << 20); };   // the time the transfer takes on the IOP's side
    auto eew = [&](u32 a) { return s.ee_read(a, 4); };

    // PS1DRV waits for the GP1(00h) that the reset leaves in the ring
    start();
    CHECK(s.ee_read(0x1000F210, 4) == 1 && slot(0, 0) == 0 && slot(0, 1) == 0);
    s.ee_write(0x1000F200, 0x14802000, 4);
    CHECK(stat() == 0x14802000);

    gp0(0xE1000400); gp1(0x01000000); gp1(0x02000000); gp1(0x03000000); gp1(0x03000001); gp1(0x03000001);
    gp1(0x09000001); gp1(0x08000001); gp1(0x20000000);
    CHECK(s.smcom == 6);
    CHECK(slot(1, 0) == 1 && slot(1, 1) == 0xE1000400);   // GP0
    CHECK(slot(2, 0) == 0 && slot(2, 1) == 0x01000000);   // GP1(01h)
    CHECK(slot(3, 1) == 0x03000000 && slot(4, 1) == 0x03000001 && slot(5, 1) == 0x08000001);   // the repeat is dropped

    // GP1(04h) only changes GPUSTAT
    gp1(0x04000002);
    CHECK(s.smcom == 6 && stat() == (0x14802000u | 0x40000000 | 0x02000000));
    gp1(0x04000000);
    CHECK(stat() == 0x14802000);

    // GP1(10h): the answers PS1DRV leaves in four IOP registers, one GPUREAD each
    s.ee_write(0x1F801504, 0x11111, 4); s.ee_write(0x1F801514, 0x22222, 4);
    s.ee_write(0x1F801544, 0x33333, 4); s.ee_write(0x1F801554, 0x44444, 4);
    const u32 want[7] = {0, 0x11111, 0x22222, 0x33333, 0x44444, 0, 0};
    for (u32 k = 0; k < 7; k++) { gp1(0x10000001 + k); CHECK(s.iop_read(0x1F801810, 4) == want[k]); }
    CHECK(s.iop_read(0x1F801810, 4) == 0);

    // GP0 waits while PS1DRV says it is full, and the write is not lost
    s.ee_write(0x1000F200, 0x34802000, 4);
    gp0(0x12345678);
    CHECK(s.pg.held == ps2::Pgpu::GP0 && s.smcom == 6);
    s.gpu_retry(); CHECK(s.pg.held && s.smcom == 6);
    s.ee_write(0x1000F200, 0x14802000, 4);
    s.gpu_retry(); CHECK(!s.pg.held && s.smcom == 7 && slot(6, 1) == 0x12345678);
    // and it cannot fill the ring of a PS1DRV that does not respond at all
    start();
    for (u32 k = 0; k < 100 && !s.pg.held; k++) gp0(k);
    CHECK(s.pg.held && s.smcom < 64 && s.smcom >= 16);
    // the IOP does not run while it waits
    const u32 at = s.iop.pc;
    s.run_frame();
    CHECK(s.iop.pc == at);
    s.ee_write(0x1000F200, 0x14802000, 4);
    s.run_frame();
    CHECK(!s.pg.held && s.iop.pc != at);

    // block DMA, 40 words: EE gets them rounded up to 32-word blocks
    start();
    for (u32 k = 0; k < 64; k++) put(0x1000 + k * 4, 0xAB000000 + k);
    put(0x1F8010F4, 1u << 18 | 1u << 23);   // DICR: interrupt for channel 2
    put(0x1F8010A0, 0x1000); put(0x1F8010A4, 1u << 16 | 40); put(0x1F8010A8, 0x01000201);
    CHECK(slot(1, 0) == 2 && slot(1, 1) == 0x01000201 && eew(0x1F801584) == 40 && eew(0x1F8010A0) == 0x1000);
    CHECK(s.iop_read(0x1F8010A8, 4) & 0x01000000);
    d7(0x100000, 16, 0x100);
    CHECK(s.iop_read(0x1F8010A8, 4) & 0x01000000);   // the data is over, the IOP has not been told yet
    s.gpu_tick(63); CHECK(s.iop_read(0x1F8010A8, 4) & 0x01000000);
    settle();
    CHECK(!d7_busy() && !(s.iop_read(0x1F8010A8, 4) & 0x01000000) && s.iop_read(0x1F8010A0, 4) == 0x1000 + 160);
    CHECK(eew(0x100000) == 0xAB000000 && eew(0x100000 + 39 * 4) == 0xAB000000 + 39 && (s.istat & 8));

    // PS1DRV says it is busy (bit 25): the next transfer waits for it
    s.ee_write(0x1000F200, 0x16802000, 4);
    put(0x1F8010A8, 0x01000201);
    CHECK(s.pg.held == ps2::Pgpu::DMA && !(s.pg.xfer.kind));
    s.ee_write(0x1000F200, 0x14802000, 4);
    s.gpu_retry();
    CHECK(!s.pg.held && s.pg.xfer.kind == ps2::Pgpu::Xfer::BLOCK);
    put(0x1F8010A8, 0);   // and the program may stop it
    CHECK(!s.pg.xfer.kind);

    // Linked list: A (3 words) -> B (none) -> C (40 words) -> D (2 words) -> end
    start();
    put(0x2000, 3u << 24 | 0x2100); put(0x2004, 0xA1); put(0x2008, 0xA2); put(0x200C, 0xA3);
    put(0x2100, 0x2200);
    put(0x2200, 40u << 24 | 0x2400); for (u32 k = 0; k < 40; k++) put(0x2204 + k * 4, 0xC00 + k);
    put(0x2400, 2u << 24 | 0xFFFFFF); put(0x2404, 0xD1); put(0x2408, 0xD2);
    put(0x1F8010A0, 0x2000); put(0x1F8010A8, 0x01000401);
    CHECK(slot(1, 0) == 2 && slot(1, 1) == 0x01000401);
    std::vector<u32> words;
    u32 buf = 0x200000, node = buf, pieces = 0, last = 0;
    d7(buf, 8, 0x100);
    for (;;) {   // what PS1DRV does: take the header, queue the next piece, stop at 00FFFFFFh
        CHECK(!d7_busy() && eew(0x1000C810) >= node + 4);
        if (fails) return;
        const u32 h = eew(node), n = h >> 24, chunk = (n + 32) & ~31u;
        CHECK(n <= 32);
        for (u32 k = 0; k < n; k++) words.push_back(eew(node + 4 + k * 4));
        node += chunk * 4;
        s.ee_write(0x1000C820, chunk >> 2, 4); s.ee_write(0x1000C800, 0x100, 4);
        pieces++; last = h;
        if (h == 0x00FFFFFF || pieces > 20) break;
    }
    CHECK(pieces == 6 && last == 0x00FFFFFF && words.size() == 45);   // C went as 31 + 9 words
    if (words.size() == 45) CHECK(words[0] == 0xA1 && words[2] == 0xA3 && words[3] == 0xC00 && words[42] == 0xC27 && words[43] == 0xD1 && words[44] == 0xD2);
    settle();
    CHECK(d7_busy() && !(s.iop_read(0x1F8010A8, 4) & 0x01000000) && s.iop_read(0x1F8010A0, 4) == 0x00FFFFFF);
    s.ee_write(0x1000C800, 0, 4);   // PS1DRV force-stops what it queued

    // a list that is a single end marker, and one that points at itself (never ends, must not hang)
    start();
    put(0x3000, 0x00FFFFFF);
    put(0x1F8010A0, 0x3000); put(0x1F8010A8, 0x01000401);
    d7(buf, 8, 0x100); d7(buf + 128, 8, 0x100);
    settle();
    CHECK(!d7_busy() && eew(buf) == 0x00FFFFFF && eew(buf + 128) == 0x00FFFFFF && !(s.iop_read(0x1F8010A8, 4) & 0x01000000));
    put(0x3000, 0x3000);
    put(0x1F8010A0, 0x3000); put(0x1F8010A8, 0x01000401);
    d7(buf, 0x400, 0x100);
    settle();
    CHECK(!d7_busy() && (s.iop_read(0x1F8010A8, 4) & 0x01000000));

    // VRAM to CPU with GPUREAD: bit 27 appears once the EE's transfer is there
    auto vram = [&] { for (u32 k = 0; k < 48; k++) s.ee_write(0x300000 + k * 4, 0x5500 + k, 4); };
    start();
    vram();
    s.ee_write(0x1000F200, 0x1C802000, 4);
    CHECK(!(stat() & 0x08000000));
    s.ee_write(0x1F801584, 40, 4);
    d7(0x300000, 10, 0x101);
    CHECK((stat() & 0x08000000) && d7_busy());
    for (u32 k = 0; k < 40; k++) CHECK(s.iop_read(0x1F801810, 4) == 0x5500 + k);
    CHECK(!d7_busy() && eew(0x1F801584) == 0);
    s.ee_write(0x1000F200, 0x14802000, 4);
    CHECK(!(stat() & 0x08000000) && s.iop_read(0x1F801810, 4) == 0);

    // VRAM to CPU by DMA, started before the EE is ready; the first words already fetched by GPUREAD
    for (u32 round = 0; round < 2; round++) {
        start();
        vram();
        s.ee_write(0x1000F200, 0x1C802000, 4);
        if (!round) {
            put(0x1F8010A0, 0x4000); put(0x1F8010A4, 2u << 16 | 20); put(0x1F8010A8, 0x01000200);
            CHECK(s.iop_read(0x1F8010A8, 4) & 0x01000000);
        }
        s.ee_write(0x1F801584, 40, 4);
        d7(0x300000, 10, 0x101);
        u32 skip = 0;
        if (round) {
            for (; skip < 3; skip++) CHECK(s.iop_read(0x1F801810, 4) == 0x5500 + skip);
            put(0x1F8010A0, 0x4000); put(0x1F8010A4, 1u << 16 | 37); put(0x1F8010A8, 0x01000200);
        }
        settle();
        CHECK(!d7_busy() && !(s.iop_read(0x1F8010A8, 4) & 0x01000000));
        for (u32 k = 0; k < 40 - skip; k++) CHECK(s.iop_read(0x4000 + k * 4, 4) == 0x5500 + skip + k);
    }
}
int main() {
    auto sys = std::make_unique<ps2::System>();
    ps2::System& s = *sys;
    s.reset();
    s.ee_write(0x1000F240, 0x100, 4);   // what SIF setup writes on a PS2
    CHECK(!s.ps1_mode && s.iop_read(0x1F801450, 4) == 0);

    // one video frame at the PS2 clock: 262 lines of 293 slices of 8 IOP instructions
    const u32 slices = 262 * 293;
    auto frame = [&] {
        const u32 from = s.iop.pc;
        s.iop_write(0x1F801114, 0x100, 4);   // IOP timer 1 counts scanlines
        s.run_frame();
        CHECK(s.iop_read(0x1F801110, 4) >= 261 && s.iop_read(0x1F801110, 4) <= 263);
        return (s.iop.pc - from) / 4;
    };
    CHECK(frame() == slices * 8);

    // PS1DRV writes the reset bit several times, then once more with bit 18
    s.reset();
    s.iram[0x1234] = 0x55; s.iscratch[4] = 0x55; s.iop.pc = 0x80010000; s.tty.clear();
    s.cd.busy = true;
    for (int k = 0; k < 10; k++) s.ee_write(0x1000F240, 0x80100, 4);
    s.ee_write(0x1000F240, 0xC0100, 4);
    CHECK(s.ps1_mode && s.iop.pc == 0xBFC00000 && !s.iram[0x1234] && !s.iscratch[4] && !s.cd.busy);
    CHECK(s.iop_read(0x1F801450, 4) == 8);   // the boot ROM tests bit 3 and jumps to TBIN
    CHECK(s.iop_read(0x1F801078, 4) == 1);   // interrupts enabled at the controller
    CHECK(s.tty.find("PS1") != std::string::npos && s.tty.find("PS1") == s.tty.rfind("PS1"));

    // 33.8688 MHz: 147 IOP clocks for every 1280 EE cycles
    CHECK(frame() == (u32)((ps2::u64)slices * 64 * 147 / 1280));

    // kernel putchar through the A0 and B0 tables reaches the log
    s.tty.clear();
    for (const char* c = "A\n"; *c; c++) { s.iop.pc = 0xB0; s.iop.r[9] = 0x3D; s.iop.r[4] = (u32)*c; s.ps1_hook(); }
    for (const char* c = "B\n"; *c; c++) { s.iop.pc = 0xA0; s.iop.r[9] = 0x3C; s.iop.r[4] = (u32)*c; s.ps1_hook(); }
    CHECK(s.tty == "[PS1] A\n[PS1] B\n");

    gpu_tests(s);

    s.reset();
    CHECK(!s.ps1_mode && s.iop_read(0x1F801450, 4) == 0);
    s.iop_write(0x1F801810, 5, 4);   // without PlayStation mode there is no GPU on the IOP's side
    CHECK(s.smcom == 0 && s.ee_read(0x1000F240, 4) >> 28 == 0xF);
    std::printf("%s\n", fails ? "ps1: FAILED" : "ps1: ok");
    return fails ? 1 : 0;
}
