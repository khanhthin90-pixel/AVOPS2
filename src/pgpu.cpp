// The PlayStation's GPU ports as an SCPH-75000 or later console presents them. That console has no PlayStation GPU:
// its I/O processor traps GP0 / GP1 / DMA channel 2 and hands them to PS1DRV on the EE, which draws with the GS.
// This file does the I/O processor's half. The protocol was worked out from both ends of it in a v2.30 boot ROM
// (the DECKARD module and PS1DRV); no code of either is used here.
//
//   1CB40000h (EE)  64 slots of 16 bytes: word 0 = 0 GP1, 1 GP0, 2 a DMA to the GPU was started; word 1 = value
//   SMCOM           slot the next command goes to, written here
//   MSCOM           GPUSTAT as PS1DRV keeps it: bit 25 it is busy with a DMA, bits 29-30 stop sending GP0,
//                   bit 27 it has VRAM words to give
//   EE DMA 7 (SIF2) carries the DMA data to the EE and VRAM words back, in blocks of 32 words
#include "ps2.hpp"
namespace ps2 {
namespace {
// MSCOM is written after every command PS1DRV takes. It only raises its "full" flag from 32 waiting commands up, so
// this many further ones can never reach the 64th slot, where the ring would look empty.
constexpr u32 kUnread = 24;
constexpr u32 kStart = 0x01000000, kCount = 0x1F801584;   // words of VRAM data still to be read
}

void System::gpu_reset() {
    pg = Pgpu{};
    gpu_push(0, 0);   // PS1DRV waits for this GP1(00h) before it goes on
}

void System::gpu_push(u32 type, u32 value) {
    u8* slot = &pg.ram[pg.wr * 16];
    std::memcpy(slot, &type, 4); std::memcpy(slot + 4, &value, 4);
    pg.wr = (pg.wr + 1) & 63;
    smcom = pg.wr;
    pg.unread++;
}

// false: the console's IOP would be kept waiting; the write is tried again later
bool System::gpu_try(u8 port, u32 v) {
    if (port == Pgpu::GP0) {
        if ((mscom & 0x60000000) || pg.unread >= kUnread) return false;
        gpu_push(1, v); pg.gp0++;
        return true;
    }
    if (port == Pgpu::DMA) return gpu_dma();
    const u32 cmd = v >> 24;
    int kept = -1;   // commands that are only passed on when their value changes
    switch (cmd) {
    case 0x00: case 0x01: break;
    case 0x03: kept = 0; break;
    case 0x05: case 0x06: case 0x07: case 0x08: kept = (int)cmd - 4; break;
    case 0x04: pg.dir = (v & 3) << 29; return true;   // PS1DRV never hears of the DMA direction
    case 0x10: pg.info = (s32)(v & 15); return true;
    default: return true;
    }
    if (kept >= 0 && pg.last[kept] == v) return true;
    if (pg.unread >= kUnread) return false;
    if (cmd == 0) { pg.dir = 0; std::fill(std::begin(pg.last), std::end(pg.last), 0u); }
    if (kept >= 0) pg.last[kept] = v;
    gpu_push(0, v); pg.gp1++;
    return true;
}

void System::gpu_write(u8 port, u32 v) {
    if (!gpu_try(port, v)) { pg.held = port; pg.held_value = v; }
}
void System::gpu_retry() {
    const u8 port = pg.held;
    pg.held = 0;
    gpu_write(port, pg.held_value);
}

u32 System::gpu_stat() const {
    u32 v = (mscom & 0x95FFFFFF) | pg.dir | (pg.dir ? 0x02000000u : 0);
    // bit 27 only once the EE's side of the transfer is there to be read
    if (pg.buf_left || ((mscom & 0x08000000) && (dch[7].chcr & 0x101) == 0x101)) v |= 0x08000000;
    return v;
}

// One word that the EE is sending with DMA channel 7
bool System::gpu_take(u32& word) {
    Chan& d = dch[7];
    if ((d.chcr & 0x101) != 0x101 || !d.qwc || (d_enable & 0x10000)) return false;
    std::memcpy(&word, dma_ptr(d.madr) + pg.ee_word * 4, 4);
    u32& count = iopio[kCount];
    if (count) count--;
    if (++pg.ee_word == 4) { pg.ee_word = 0; d.madr += 16; d.qwc--; }
    if (!count) { d.madr += d.qwc * 16; d.qwc = 0; pg.ee_word = 0; }   // the rest of the last block is padding
    if (!d.qwc) dma_done(7);
    return true;
}

u32 System::gpu_read() {
    const s32 info = pg.info;
    pg.info = -1;
    if (info >= 0) {   // answer to GP1(10h): PS1DRV keeps these four registers up to date
        static const u32 reg[4] = {0x1F801504, 0x1F801514, 0x1F801544, 0x1F801554};
        if (info < 2 || info > 5) return 0;
        const auto f = iopio.find(reg[info - 2]);
        return f == iopio.end() ? 0 : f->second;
    }
    if (!pg.buf_left && (mscom & 0x08000000)) {   // fetch the next 32 words
        pg.buf_at = 0;
        while (pg.buf_left < 32 && gpu_take(pg.buf[pg.buf_left])) pg.buf_left++;
    }
    if (!pg.buf_left) return 0;
    pg.buf_left--;
    return pg.buf[pg.buf_at++];
}

// IOP DMA channel 2 was started. false: the previous transfer is still being drawn
bool System::gpu_dma() {
    IDma& d = idma[2];
    Pgpu::Xfer& x = pg.xfer;
    if (!(d.chcr & kStart)) { x = Pgpu::Xfer{}; return true; }   // the program stopped it
    if (x.kind) return true;
    if (mscom & 0x02000000) return false;
    const u32 words = (d.bcr & 0xFFFF) * (d.bcr >> 16), sync = (d.chcr >> 8) & 7;
    const bool from_ram = d.chcr & 1;
    if (from_ram && sync != 4 && (sync != 2 || !words)) { d.chcr &= ~0x10000000u; iop_dma_done(2); return true; }
    if (from_ram && pg.unread >= kUnread) return false;
    x = Pgpu::Xfer{};
    x.addr = d.madr & 0x1FFFFC;
    pg.dmas++;
    if (!from_ram) {
        x.kind = Pgpu::Xfer::FROM_GPU; x.left = x.total = words; x.end_madr = x.addr + words * 4;
        for (; x.left && pg.buf_left; x.left--, x.addr += 4, pg.buf_left--)   // words GPUREAD had fetched already
            std::memcpy(&iram[x.addr & 0x1FFFFC], &pg.buf[pg.buf_at++], 4);
        if (!x.left) { gpu_dma_end(); return true; }
    } else if (sync == 2) {
        x.kind = Pgpu::Xfer::BLOCK; x.left = x.total = (words + 31) & ~31u; x.end_madr = x.addr + words * 4;
        iopio[kCount] = words;
        gpu_push(2, d.chcr);
    } else {
        x.kind = Pgpu::Xfer::LIST; x.next = d.madr; x.end_madr = 0x00FFFFFF;
        gpu_push(2, d.chcr);
    }
    sif2_pump();
    return true;
}

// The data has moved. A real transfer takes about a clock a word, and programs rely on PS1DRV having had time to
// take "ready" out of GPUSTAT before they can see the DMA finished.
void System::gpu_dma_end() {
    pg.xfer.delay = (s32)std::max(pg.xfer.total, 64u);
    pg.xfer.kind = Pgpu::Xfer::DONE;
}

void System::gpu_tick(u32 iop_cycles) {
    if (pg.xfer.kind != Pgpu::Xfer::DONE || (pg.xfer.delay -= (s32)iop_cycles) > 0) return;
    IDma& d = idma[2];
    d.madr = pg.xfer.end_madr;
    d.chcr &= ~0x10000000u;
    pg.xfer = Pgpu::Xfer{};
    iop_dma_done(2);
}

// Next word of a DMA to the GPU as it goes over SIF2; false once the last one has been given out
bool System::gpu_stream(u32& word) {
    Pgpu::Xfer& x = pg.xfer;
    auto ram32 = [&](u32 a) { u32 v; std::memcpy(&v, &iram[a & 0x1FFFFC], 4); return v; };
    if (x.kind == Pgpu::Xfer::BLOCK) {
        word = ram32(x.addr); x.addr += 4; x.left--;
        return x.left != 0;
    }
    // Linked list. Each node is sent as its header and data, padded to a multiple of 32 words, and after the last
    // one a block that starts with 00FFFFFFh tells PS1DRV the list is over.
    if (!x.left) {   // next piece
        if (!x.data && x.last) { x.term = true; x.left = 32; x.header = 0x00FFFFFF; }
        else {
            bool whole = false;
            if (!x.data) {
                const u32 a = x.next & 0x1FFFFC, h = ram32(a);
                x.addr = a + 4; x.data = h >> 24; x.next = h & 0xFFFFFF; x.last = (x.next & 0x800000) != 0;
                whole = x.data <= 32;
            }
            // PS1DRV takes at most 32 words at a time: a longer node goes as several
            x.now = whole ? x.data : std::min(x.data, 31u);
            x.data -= x.now;
            x.header = x.now << 24 | x.next;
            x.left = (x.now + 32) & ~31u;
        }
        x.first = true;
    }
    if (x.first) { word = x.header; x.first = false; }
    else if (x.now) { word = ram32(x.addr); x.addr += 4; x.now--; }
    else word = 0;
    x.left--; x.total++;
    return !x.term || x.left != 0;
}

// Moves data while EE DMA channel 7 and IOP DMA channel 2 are both running
void System::sif2_pump() {
    Chan& d = dch[7];
    Pgpu::Xfer& x = pg.xfer;
    while ((d.chcr & 0x100) && !(d_enable & 0x10000)) {
        if (!d.qwc) { dma_done(7); return; }
        if (!(d.chcr & 1)) {   // to EE memory
            if (x.kind != Pgpu::Xfer::BLOCK && x.kind != Pgpu::Xfer::LIST) return;
            Q q{}; bool more = true;
            for (int k = 0; k < 4 && more; k++) more = gpu_stream(q.w[k]);
            ee_write128((d.madr & 0x80000000u) ? d.madr : d.madr & 0x01FFFFF0, q);
            d.madr += 16; d.qwc--;
            if (!d.qwc) dma_done(7);
            if (!more) gpu_dma_end();
        } else {   // from EE memory: the IOP's DMA takes it, or else GPUREAD does, word by word
            if (x.kind != Pgpu::Xfer::FROM_GPU) return;
            u32 w;
            while (x.left && gpu_take(w)) { std::memcpy(&iram[x.addr & 0x1FFFFC], &w, 4); x.addr += 4; x.left--; }
            if (x.left) return;
            gpu_dma_end();
        }
    }
}
} // namespace ps2
