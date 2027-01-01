// Memory maps, EE DMAC, SIF, IOP DMA, timers, CDVD stub and frame scheduling.
#include <algorithm>
#include <fstream>
#include "ps2.hpp"
namespace ps2 {
namespace {
const u32 DMABASE[10] = {0x8000, 0x9000, 0xA000, 0xB000, 0xB400, 0xC000, 0xC400, 0xC800, 0xD000, 0xD400};
}

System::System() { ee.sys = this; iop.sys = this; gs.sys = this; ipu.sys = this; reset(); }

bool System::load_bios(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::error_code ec;
    if (!f || std::filesystem::file_size(p, ec) != bios.size()) return false;
    f.read((char*)bios.data(), (std::streamsize)bios.size());
    return (bool)f && !romdir().empty();
}

std::vector<System::RomEntry> System::romdir() const {
    std::vector<RomEntry> out;
    static const char key[10] = {'R', 'E', 'S', 'E', 'T', 0, 0, 0, 0, 0};
    auto it = std::search(bios.begin(), bios.end(), key, key + 10);
    u32 offset = 0;
    for (size_t p = it - bios.begin(); p + 16 <= bios.size() && bios[p]; p += 16) {
        const std::string name((const char*)&bios[p], strnlen((const char*)&bios[p], 10));
        u32 size; std::memcpy(&size, &bios[p + 12], 4);
        out.push_back({name, offset, size});
        offset += (size + 15) & ~15u;
    }
    return out;
}
std::string System::romver() const {
    for (const auto& e : romdir())
        if (e.name == "ROMVER" && e.offset + 14 <= bios.size()) return std::string((const char*)&bios[e.offset], 14);
    return "?";
}

void System::reset() {
    std::fill(ram.begin(), ram.end(), 0); std::fill(iram.begin(), iram.end(), 0); std::fill(vu.begin(), vu.end(), 0); vu_micro_written = true;
    std::memset(spr, 0, sizeof spr); std::memset(iscratch, 0, sizeof iscratch);
    eeio.clear(); iopio.clear(); sif0.clear(); sif1.clear(); cd_sres.clear(); tty.clear(); noted.clear(); partial_ee.clear(); partial_iop.clear(); imports.clear(); overlaps = 0;
    intc_stat = intc_mask = d_stat = d_ctrl = d_pcr = 0; d_enable = 0x1201;
    ps1_mode = false; ps1_frac = 0; pg = Pgpu{};
    std::memset(dch, 0, sizeof dch); std::memset(et, 0, sizeof et); std::memset(idma, 0, sizeof idma); std::memset(it, 0, sizeof it);
    mscom = smcom = msflg = smflg = sifctl = bd6 = 0;
    istat = imask = ictrl = dpcr = dpcr2 = dicr = dicr2 = dmacen = dmacinten = 0;
    towers_lent = false;
    ntrace = 0; rdram_sdevid = mch_ricm = mch_drd = 0; cd_istat = cd_scmd = 0; stall = Stall{}; skip_cmd = 0; ipu.reset(); path3_notes = 0; mskpath3 = m3r = false; path3_held.clear();
    { Disc keep = cd.disc; cd = Cdvd{}; cd.disc = keep; }
    cd.status = cd.sticky = cd.disc.type ? 0x0A : 0; boot_patched = false; frames = sif0_words = sif1_words = 0;
    spu = Spu2{}; ohci = Ohci{}; rpc_clients.clear(); rpc_calls.clear();
    vif[0] = Vif{}; vif[1] = Vif{}; vu1 = VuRegs{}; vu0_p = 0; vu0_runs = vu1_runs = xgkicks = 0; sio2 = Sio2{}; pad_polls = 0; prof_gs = prof_vu = prof_frame = 0; prof_ee = prof_iop = prof_spu = 0; prof_slice = 0;
#if defined(_MSC_VER) && defined(_DEBUG)
    tty += "[EMU] CANH BAO: day la ban Debug, chay cham hon Release rat nhieu. Trong Visual Studio hay chon x64-Release.\n";
#endif
    if (full_towers && romver().compare(0, 4, "0230") != 0) tty += "[EMU] thap khoi dong: moi ho tro BIOS v2.30\n";
    ee.reset(); iop.reset(); gs.reset();
}

void System::print(std::string& line, char c, const char* tag) {
    if (c == '\n') {
        // padman prints this every frame while its thread is starved: it would bury the log and, by growing it,
        // keep the stall report from ever being written
        if (line.find("VBLANK OVERLAP") != std::string::npos && ++overlaps > 3) { line.clear(); return; }
        if (tty.size() > 60000) tty.erase(0, 20000);
        tty += std::string(tag) + line + "\n"; line.clear();
    } else if (c != '\r' && c && line.size() < 400) line += c;
}

// ---------------- EE bus ----------------
u8* System::ee_ptr(u32 pa) {
    if (pa < 0x02000000) return &ram[pa];
    if (pa & 0x80000000u) return &spr[pa & 0x3FFF];
    if (pa >= 0x1FC00000 && pa < 0x20000000) return &bios[pa - 0x1FC00000];
    if (pa >= 0x1C000000 && pa < 0x1C200000) return &iram[pa - 0x1C000000];
    if (pa >= 0x1CB40000 && pa < 0x1CB41000) return &pg.ram[pa - 0x1CB40000];
    if (pa >= 0x11000000 && pa < 0x11010000) { vu_micro_written = true; return &vu[pa - 0x11000000]; }   // reads mark it too: harmless
    return nullptr;
}

// Constant-size copies: a variable-length memcpy would be a library call on every access
static inline u32 load(const u8* p, int size) {
    if (size == 4) { u32 v; std::memcpy(&v, p, 4); return v; }
    if (size == 2) { u16 v; std::memcpy(&v, p, 2); return v; }
    return *p;
}
static inline void store(u8* p, u32 v, int size) {
    if (size == 4) std::memcpy(p, &v, 4); else if (size == 2) std::memcpy(p, &v, 2); else *p = (u8)v;
}

u32 System::ee_read(u32 pa, int size) {
    if (u8* p = ee_ptr(pa)) return load(p, size);
    if (pa >= 0x1F402000 && pa < 0x1F402040) return cd_read(pa & 0xFF);   // the EE sees the drive too
    if (pa == 0x1A000006) return 1;   // video-encoder ready flag
    const u32 sh = (pa & 3) * 8;
    if (ps1_mode && pa - 0x1F801000 < 0x1000) {   // PS1DRV reads and writes some of the IOP's registers
        const u32 a = pa & ~3u;
        if (a == 0x1F8010A0) return idma[2].madr >> sh;
        if (a == 0x1F8010A4) return idma[2].bcr >> sh;
        if (a == 0x1F8010A8) return idma[2].chcr >> sh;
        const auto f = iopio.find(a);
        return f == iopio.end() ? 0 : f->second >> sh;
    }
    if (pa >= 0x12000000 && pa < 0x12002000) {
        const u64 v = (pa & ~7u) == 0x12001000 ? (gs.csr | 0x551B4000) : (pa & ~7u) == 0x12001080 ? 0 : 0;
        return (u32)(v >> ((pa & 7) * 8));
    }
    if (stall.sampling && pa >= 0x10000000) stall.ee_io[pa]++;
    if (pa >= 0x10000000 && pa < 0x10010000) return ee_io_read(pa & ~3u) >> sh;
    return 0;
}

void System::ee_write(u32 pa, u32 v, int size) {
    if (pa >= 0x1FC00000 && pa < 0x20000000) return;
    if (u8* p = ee_ptr(pa)) { store(p, v, size); return; }
    if (ps1_mode && pa - 0x1F801000 < 0x1000) {
        const u32 sh = (pa & 3) * 8, m = (size == 4 ? ~0u : size == 2 ? 0xFFFFu : 0xFFu) << sh;
        u32& r = iopio[pa & ~3u];
        r = (r & ~m) | ((v << sh) & m);
        return;
    }
    if (pa >= 0x12000000 && pa < 0x12002000) { gs.write(0x100 | (pa & 0x10F0), v); return; }
    if (pa >= 0x10000000 && pa < 0x10010000) {
        if (pa == 0x1000F180) { print(partial_ee, (char)v, "[EE]  "); return; }
        ee_io_write(pa & ~3u, v << ((pa & 3) * 8));
    }
}
u64 System::ee_read64(u32 pa) { const u64 lo = ee_read(pa, 4); return lo | ((u64)ee_read(pa + 4, 4) << 32); }
void System::ee_write64(u32 pa, u64 v) {
    if (pa >= 0x12000000 && pa < 0x12002000) { gs.write(0x100 | (pa & 0x10F0), v); return; }
    ee_write(pa, (u32)v, 4); ee_write(pa + 4, (u32)(v >> 32), 4);
}
void System::ee_read128(u32 pa, Q& q) {
    if (ps1_mode && pa >= 0x10005000 && pa < 0x10006000) {   // VIF1 FIFO with the direction reversed
        if (!gs.down_pop(q)) q.d[0] = q.d[1] = 0;
        return;
    }
    if (pa >= 0x10007000 && pa < 0x10007010) {   // IPU output FIFO
        q.d[0] = q.d[1] = 0;
        if (!skip_fmv && ipu.pop(q)) ipu_sync();
        return;
    }
    q.d[0] = ee_read64(pa); q.d[1] = ee_read64(pa + 8);
}
void System::path3(const Q& q) {
    // the mask takes effect between packets; once something is held, everything after it queues too
    const bool masked = mskpath3 || m3r;
    if (masked && (!path3_held.empty() || !gs.nloop)) { path3_held.push_back(q); return; }
    if (!path3_held.empty()) path3_flush();   // unmasked and more PATH3 traffic: the older packets go first
    gs.gif(q);
}
void System::path3_flush() {
    if (mskpath3 || m3r) return;
    for (const Q& q : path3_held) gs.gif(q);
    path3_held.clear();
}
// Games (GTA San Andreas among them) queue many textures for the same VRAM address behind the mask, then open
// and close it once before each draw. Only the next packet, up to the GIFtag with EOP, may get through.
void System::path3_one() {
    if (mskpath3 || m3r || path3_held.empty()) return;
    bool eop = false;
    while (!path3_held.empty()) {
        const Q q = path3_held.front(); path3_held.pop_front();
        if (!gs.nloop) eop = (q.w[0] & 0x8000) != 0;
        gs.gif(q);
        if (!gs.nloop && eop) break;
    }
    if (path3_notes < 8) {
        path3_notes++;
        tty += "[GIF] mo PATH3: gui 1 goi, con cho " + std::to_string(path3_held.size()) + " qword\n";
    }
}
void System::ee_write128(u32 pa, const Q& q) {
    if (pa >= 0x10006000 && pa < 0x10007000) { path3(q); return; }
    if (pa >= 0x10004000 && pa < 0x10006000) { vif_quad((pa >> 12) & 1, q); return; }
    if (pa >= 0x10007000 && pa < 0x10008000) {   // IPU input FIFO
        if (!skip_fmv) { ipu_sync(); ipu.push(q); ipu_sync(); }
        return;
    }
    ee_write64(pa, q.d[0]); ee_write64(pa + 8, q.d[1]);
}

u32 System::ee_io_read(u32 a) {
    const u32 o = a & 0xFFFF;
    if (o >= 0x2000 && o < 0x3000) {
        if (!skip_fmv) return ipu.read(o - 0x2000);
        // bypassed: after VDEC (3) or FDEC (4) hand back an MPEG sequence_end_code, never busy
        if ((o == 0x2000 || o == 0x2030) && (skip_cmd == 3 || skip_cmd == 4)) return 0x000001B7;
        return 0;
    }
    if (o < 0x2000) {
        const Timer& t = et[(o >> 11) & 3];
        switch (o & 0x30) { case 0: return t.count; case 0x10: return t.mode; case 0x20: return t.comp; default: return t.hold; }
    }
    if (o >= 0x3800 && o < 0x4000) {   // VIF registers; a unit is only ever seen idle or stopped by an i bit
        const Vif& v = vif[(o >> 10) & 1];
        switch (o & 0x3F0) {
        case 0x000: return v.stat | (ps1_mode && (o & 0x400) && gs.fdr ? 0x800000u | (std::min(gs.down_left(), 16u) << 24) : 0); case 0x020: return v.err;
        case 0x030: return v.mark; case 0x040: return v.cl | (v.wl << 8); case 0x050: return v.mode; case 0x070: return v.mask;
        case 0x080: return v.code; case 0x090: return v.itops; case 0x0A0: return v.base; case 0x0B0: return v.ofst;
        case 0x0C0: return v.tops; case 0x0D0: return v.itop; case 0x0E0: return v.top;
        case 0x100: return v.row[0]; case 0x110: return v.row[1]; case 0x120: return v.row[2]; case 0x130: return v.row[3];
        case 0x140: return v.col[0]; case 0x150: return v.col[1]; case 0x160: return v.col[2]; case 0x170: return v.col[3];
        default: return 0;
        }
    }
    if (o == 0x3020) {   // GIF_STAT: M3R, M3P, P3Q, FQC
        const u32 n = (u32)std::min<size_t>(path3_held.size(), 16);
        return (m3r ? 1u : 0u) | (mskpath3 ? 2u : 0u) | (n ? 0x40u : 0u) | (n << 24);
    }
    if (o >= 0x2000 && o < 0x8000) return 0;   // other GIF registers: always idle
    for (int c = 0; c < 10; c++)
        if ((o & ~0xFFu) == DMABASE[c]) {
            const Chan& d = dch[c];
            switch (o & 0xFF) { case 0: return d.chcr; case 0x10: return d.madr; case 0x20: return d.qwc; case 0x30: return d.tadr;
                                case 0x40: return d.asr0; case 0x50: return d.asr1; case 0x80: return d.sadr; default: return 0; }
        }
    switch (o) {
    case 0xE000: return d_ctrl;
    case 0xE010: return d_stat;
    case 0xE020: return d_pcr;
    case 0xF000: return intc_stat;
    case 0xF010: return intc_mask;
    case 0xF130: return 0;
    case 0xF200: return mscom;
    case 0xF210: return smcom;
    case 0xF220: return msflg;
    case 0xF230: return smflg;
    // As a PlayStation: no SIF2 direction to switch (bits 12-13) and nothing left in its FIFO (bits 28-31)
    case 0xF240: return ps1_mode ? (sifctl & ~0xF000u) | 0x102 : sifctl | 0xF0000102;
    // The bus error bits (the boot code writes FFh to clear them). PS1DRV's SIF2 transfers raise the channel's
    // interrupt, and the kernel's handler stops the machine if bit 2 reads as set.
    case 0xF260: return ps1_mode ? 0 : bd6;
    case 0xF430: return 0;
    case 0xF440: {   // RDRAM initialisation handshake
        if ((mch_ricm >> 6) & 0xF) return 0;
        switch ((mch_ricm >> 16) & 0xFFF) {
        case 0x21: if (rdram_sdevid < 2) { rdram_sdevid++; return 0x1F; } return 0;
        case 0x23: return 0x0D0D;
        case 0x24: return 0x0090;
        case 0x40: return mch_ricm & 0x1F;
        }
        return 0;
    }
    case 0xF520: return d_enable;
    default: { auto f = eeio.find(a); return f == eeio.end() ? 0 : f->second; }
    }
}

void System::ee_io_write(u32 a, u32 v) {
    const u32 o = a & 0xFFFF;
    if (o >= 0x2000 && o < 0x3000) {
        if (skip_fmv) { if (o == 0x2000) skip_cmd = v >> 28; return; }
        if (o == 0x2000) {
            if ((v >> 28) == Ipu::IDEC || (v >> 28) == Ipu::BDEC) note("IPU bat dau giai ma video (IDEC/BDEC)");
            ipu.write_cmd(v);
        } else if (o == 0x2010) ipu.write_ctrl(v);
        else return;
        ipu_sync();
        return;
    }
    if (o < 0x2000) {
        Timer& t = et[(o >> 11) & 3];
        switch (o & 0x30) {
        case 0: t.count = v & 0xFFFF; break;
        case 0x10: t.mode = (v & 0x3FF) | (t.mode & 0xC00 & ~v); break;
        case 0x20: t.comp = v & 0xFFFF; break;
        default: t.hold = v & 0xFFFF;
        }
        return;
    }
    for (int c = 0; c < 10; c++)
        if ((o & ~0xFFu) == DMABASE[c]) {
            Chan& d = dch[c];
            switch (o & 0xFF) {
            case 0: d.chcr = v; if (v & 0x100) { if (c >= 5 && c <= 7) trace("EE DMA start", (u32)c, v); dma_start(c); } break;
            case 0x10: d.madr = v; break;
            case 0x20: d.qwc = v & 0xFFFF; break;
            case 0x30: d.tadr = v; break;
            case 0x40: d.asr0 = v; break;
            case 0x50: d.asr1 = v; break;
            case 0x80: d.sadr = v & 0x3FF0; break;
            }
            return;
        }
    switch (o) {
    case 0xE000: d_ctrl = v; break;
    case 0xE010: d_stat &= ~(v & 0xE3FF); d_stat ^= v & 0x63FF0000; break;
    case 0xE020: d_pcr = v; break;
    case 0xF000: intc_stat &= ~v; break;
    case 0xF010: intc_mask ^= v & 0x7FFF; break;
    case 0x3000: if (v & 1) { path3_held.clear(); gs.nloop = 0; m3r = false; } break;   // GIF_CTRL reset
    case 0x3010: m3r = v & 1; path3_flush(); break;   // GIF_MODE
    case 0x3810: vif_fbrst(0, v); break;
    case 0x3C00: if (ps1_mode) gs.fdr = (v >> 23) & 1; break;   // VIF1_STAT.FDR
    case 0x3C10: vif_fbrst(1, v); break;
    case 0x3820: vif[0].err = v & 7; break;
    case 0x3C20: vif[1].err = v & 7; break;
    case 0xF200: mscom = v; pg.unread = 0; break;
    case 0xF220: msflg |= v; trace("EE set MSFLG", v, msflg); break;
    case 0xF230: smflg &= ~v; trace("EE clr SMFLG", v, smflg); break;
    case 0xF240:
        if (v & 0x80000) ps1_reset();   // PS1DRV: restart the IOP as a PlayStation (it writes this several times)
        sifctl = (v & 0x100) ? sifctl | 0x100 : sifctl & ~0x100u; break;
    case 0xF260: bd6 = v; break;
    case 0xF430:
        if (((v >> 16) & 0xFFF) == 0x21 && ((v >> 6) & 0xF) == 1 && !((mch_drd >> 7) & 1)) rdram_sdevid = 0;
        mch_ricm = v & ~0x80000000u;
        break;
    case 0xF440: mch_drd = v; break;
    case 0xF590: d_enable = v; ipu_sync(); if (ps1_mode) sif2_pump(); break;   // held channels may resume
    default: eeio[a] = (o >= 0xF400 && o < 0xF500) ? v & 0x7FFFFFFF : v;
    }
}

// ---------------- EE DMAC (transfers complete instantly) ----------------
void System::dma_done(int c) { if (c >= 5 && c <= 7) trace("EE DMA done", (u32)c, dch[c].madr); dch[c].chcr &= ~0x100u; dch[c].tag_end = false; d_stat |= 1u << c; }

// Takes one source chain tag: sets MADR, QWC and TADR for the data it names
void System::source_chain(Chan& d, const Q& tag) {
    d.chcr = (d.chcr & 0xFFFF) | (tag.w[0] & 0xFFFF0000);
    d.qwc = tag.w[0] & 0xFFFF;
    const u32 id = (tag.w[0] >> 28) & 7, a = tag.w[1] & ~15u, next = d.tadr + 16, after = next + d.qwc * 16;
    u32 asp = (d.chcr >> 4) & 3;
    switch (id) {
    case 0: d.madr = a; d.tadr = next; d.tag_end = true; break;
    case 1: d.madr = next; d.tadr = after; break;
    case 2: d.madr = next; d.tadr = a; break;
    case 3: case 4: d.madr = a; d.tadr = next; break;
    case 5: d.madr = next; if (asp == 0) d.asr0 = after; else d.asr1 = after; d.tadr = a; asp++; break;
    case 6:
        d.madr = next;
        if (asp == 2) { d.tadr = d.asr1; asp--; } else if (asp == 1) { d.tadr = d.asr0; asp--; } else d.tag_end = true;
        break;
    case 7: d.madr = next; d.tag_end = true; break;
    }
    d.chcr = (d.chcr & ~0x30u) | ((asp & 3) << 4);
    if ((tag.w[0] & 0x80000000u) && (d.chcr & 0x80)) d.tag_end = true;
}

// ---------------- IPU DMA (flow controlled by the IPU's FIFOs) ----------------
bool System::ipu_dma_in() {
    Chan& d = dch[4];
    if (skip_fmv || !(d.chcr & 0x100) || (d_enable & 0x10000)) return false;
    const u32 mode = (d.chcr >> 2) & 3;
    bool moved = false;
    for (int guard = 0; guard < 4096; guard++) {
        for (; d.qwc && !ipu.input_full(); d.qwc--, d.madr += 16, moved = true) {
            Q q; std::memcpy(&q, dma_ptr(d.madr), 16); ipu.push(q);
        }
        if (d.qwc) return moved;
        if (mode != 1 || d.tag_end) { dma_done(4); return true; }
        if (ipu.input_full()) return moved;   // the next tag is read when there is room for its data
        Q tag; std::memcpy(&tag, dma_ptr(d.tadr), 16);
        source_chain(d, tag);
        moved = true;
    }
    return false;   // a chain of empty tags that never ends
}

bool System::ipu_dma_out() {
    Chan& d = dch[3];
    if (skip_fmv || !(d.chcr & 0x100) || (d_enable & 0x10000)) return false;
    bool moved = false;
    Q q;
    for (; d.qwc && ipu.pop(q); d.qwc--, d.madr += 16, moved = true) std::memcpy(dma_ptr(d.madr), &q, 16);
    if (moved && ((d_ctrl >> 4) & 3) == 3) eeio[0x1000E040] = d.madr;   // stall address follows fromIPU
    if (!d.qwc) { dma_done(3); return true; }
    return moved;
}

void System::ipu_sync() {
    if (skip_fmv) return;
    for (bool again = true; again;) {
        again = ipu_dma_in();
        again |= ipu_dma_out();
        again |= ipu.run();
    }
}

void System::dma_start(int c) {
    Chan& d = dch[c];
    const u32 mode = (d.chcr >> 2) & 3;
    d.tag_end = d.qwc && mode == 1 && (((d.chcr >> 28) & 7) == 0 || ((d.chcr >> 28) & 7) == 7);
    if (c <= 1 && d.qwc && mode == 1 && (d.chcr & 0x80) && (d.chcr & 0x80000000u)) d.tag_end = true;
    if (c == 5) { dma_poll(); return; }
    if (c == 7 && ps1_mode) { pg.ee_word = 0; sif2_pump(); return; }   // SIF2 is the PlayStation GPU's data path
    if (c == 1 && ps1_mode && !(d.chcr & 1)) {   // VIF1 towards memory: VRAM that the GS is sending back
        Q q;
        for (; d.qwc && gs.down_pop(q); d.qwc--, d.madr += 16) ee_write128((d.madr & 0x80000000u) ? d.madr : d.madr & 0x01FFFFF0, q);
        if (!d.qwc) dma_done(1);
        return;
    }
    if ((c == 3 || c == 4) && !skip_fmv) {
        // a chain resumed in the middle of a tag remembers in CHCR whether that tag was the last
        if (c == 4 && d.qwc && mode == 1 && (d.chcr & 0x80) && (d.chcr & 0x80000000u)) d.tag_end = true;
        ipu_sync();
        return;
    }
    dma_run(c);
}

void System::dma_run(int c) {
    Chan& d = dch[c];
    const u32 mode = (d.chcr >> 2) & 3;
    auto addr = [&](u32 m) { return dma_ptr(m); };
    auto stopped = [&] { return c <= 1 && vif[c].stalled; };
    auto send = [&](const Q& q) {
        if (c == 2) path3(q);
        else if (c <= 1) {
            vif_quad(c, q);
        } else if (c == 6) { for (int k = 0; k < 4; k++) sif1.push_back(q.w[k]); sif1_words += 4; }
        else if (c == 9) { std::memcpy(&spr[d.sadr & 0x3FF0], &q, 16); d.sadr = (d.sadr + 16) & 0x3FF0; }
    };
    if (c == 8) {   // from scratchpad
        auto copy = [&] { for (; d.qwc; d.qwc--, d.madr += 16, d.sadr = (d.sadr + 16) & 0x3FF0) std::memcpy(addr(d.madr), &spr[d.sadr & 0x3FF0], 16); };
        bool end = mode != 1 || d.tag_end;
        copy();
        // Destination chain: each tag sits in the scratchpad in front of its data and names where the data goes
        for (int guard = 0; !end && guard < 4096; guard++) {
            Q tag; std::memcpy(&tag, &spr[d.sadr & 0x3FF0], 16);
            d.sadr = (d.sadr + 16) & 0x3FF0;
            d.chcr = (d.chcr & 0xFFFF) | (tag.w[0] & 0xFFFF0000);
            d.qwc = tag.w[0] & 0xFFFF;
            d.madr = tag.w[1];
            end = ((tag.w[0] >> 28) & 7) == 7 || ((tag.w[0] & 0x80000000u) && (d.chcr & 0x80));
            copy();
        }
        dma_done(c); return;
    }
    for (int guard = 0; guard < 100000; guard++) {
        for (; d.qwc && !stopped(); d.qwc--, d.madr += 16) { Q q; std::memcpy(&q, addr(d.madr), 16); send(q); }
        if (!d.qwc && (mode != 1 || d.tag_end)) break;
        if (stopped()) return;   // STR stays set; FBRST.STC carries on from MADR / QWC / TADR
        Q tag; std::memcpy(&tag, addr(d.tadr), 16);
        source_chain(d, tag);
        if (d.chcr & 0x40) { Q t = tag; if (c != 9) t.d[0] = 0; send(t); }
    }
    dma_done(c);
    if (c == 1) path3_flush();   // the VIF1 list ended with the mask off: the rest is free to go
    if (c == 6) dma_poll();
}

// RST empties the unit; STC ends an i bit stop. Either way a channel that was waiting on it moves again.
void System::vif_fbrst(int n, u32 v) {
    Vif& u = vif[n];
    const bool was = u.stalled;
    if (v & 1) {
        u = Vif{};
        if (n) { mskpath3 = false; path3_flush(); }
    } else if (v & 8) {
        u.stalled = false; u.stat &= ~0xC00u;
        std::vector<u32> held;
        held.swap(u.held);
        for (u32 w : held) vif_word(n, w);   // may stop again: the rest goes back into held
    } else return;
    if (was && !u.stalled && (dch[n].chcr & 0x100)) dma_run(n);
}

// Drain the SIF FIFOs into whichever side has a receive channel running
void System::dma_poll() {
    Chan& d = dch[5];
    while (d.chcr & 0x100) {
        if (!d.qwc) {
            if (d.tag_end) { dma_done(5); break; }
            if (sif0.size() < 2) break;
            const u32 t = sif0[0], a = sif0[1];
            sif0.erase(sif0.begin(), sif0.begin() + 2);
            d.chcr = (d.chcr & 0xFFFF) | (t & 0xFFFF0000);
            d.qwc = t & 0xFFFF; d.madr = a;
            if (((t >> 28) & 7) == 7 || ((t & 0x80000000u) && (d.chcr & 0x80))) d.tag_end = true;
        }
        if (d.qwc && sif0.size() < 4) break;
        while (d.qwc && sif0.size() >= 4) {
            Q q; for (int k = 0; k < 4; k++) { q.w[k] = sif0.front(); sif0.pop_front(); }
            ee_write128((d.madr & 0x80000000u) ? d.madr : d.madr & 0x01FFFFF0, q);
            d.madr += 16; d.qwc--;
        }
    }
    IDma& r = idma[10];
    while ((r.chcr & 0x01000000) && sif1.size() >= 4) {
        const u32 h = sif1[0], words = sif1[1] & 0xFFFFFF, pad = (words + 3) & ~3u;
        if (sif1.size() < 4 + pad) break;
        for (u32 k = 0; k < words; k++) std::memcpy(&iram[((h & 0xFFFFFF) + k * 4) & 0x1FFFFC], &sif1[4 + k], 4);
        if (words >= 9) {   // SIF RPC bind (0x80000009) and call (0x8000000A), for the stall report
            const u32 cid = sif1[4 + 2], client = sif1[4 + 7], arg = sif1[4 + 8];
            if (cid == 0x80000009u) rpc_clients[client] = arg;
            else if (cid == 0x8000000Au && stall.sampling) rpc_calls[{rpc_clients[client], arg}]++;
        }
        sif1.erase(sif1.begin(), sif1.begin() + 4 + pad);
        if (h & 0xC0000000u) iop_dma_done(10);
    }
}

// ---------------- IOP DMA ----------------
void System::iop_dma_done(int c) {
    idma[c].chcr &= ~0x01000000u;
    if (c == 4 || c == 7 || c == 9 || c == 10) trace("IOP DMA done", (u32)c, idma[c].madr);
    u32& r = c < 7 ? dicr : dicr2;
    const int n = c < 7 ? c : c - 7;
    if (r & (1u << (16 + n))) { r |= 1u << (24 + n); iop_irq(3); }
}
void System::iop_dma(int c) {
    IDma& d = idma[c];
    // A new CHCR value ends whatever SPU2 transfer was on this channel: without this, a transfer stopped and
    // restarted within one sample leaves its old byte count running against the new one
    if (c == 4 || c == 7) spu.dma_left[c == 7] = spu.adma_left[c == 7] = 0;
    if (!(d.chcr & 0x01000000)) { if (c == 2 && ps1_mode) { pg.held = 0; pg.xfer = Pgpu::Xfer{}; } return; }
    if (c == 4 || c == 7 || c == 9 || c == 10) trace("IOP DMA start", (u32)c, d.chcr);
    auto rd = [&](u32 a) { u32 v; std::memcpy(&v, &iram[a & 0x1FFFFC], 4); return v; };
    if (c == 10) { dma_poll(); return; }
    if (c == 3) { cd_dma(); return; }
    if (c == 2 && ps1_mode) { gpu_write(Pgpu::DMA, d.chcr); return; }
    if (c == 4 || c == 7) { spu_dma(c); return; }
    if (c == 9) {
        for (int guard = 0; guard < 10000; guard++) {
            const u32 h = rd(d.tadr), words = rd(d.tadr + 4) & 0xFFFFFF;
            sif0.push_back(rd(d.tadr + 8)); sif0.push_back(rd(d.tadr + 12));
            for (u32 k = 0; k < ((words + 3) & ~3u); k++) sif0.push_back(rd((h & 0xFFFFFF) + k * 4));
            sif0_words += words;
            d.tadr += 16;
            if (h & 0xC0000000u) break;
        }
        iop_dma_done(9); dma_poll(); return;
    }
    if (c == 11) {   // SIO2 in: one block per queued command
        const u32 bytes = (d.bcr & 0xFFFF) * (d.bcr >> 16) * 4;
        sio2.in_block = (d.bcr & 0xFFFF) * 4;
        for (u32 k = 0; k < bytes && k < 0x10000; k++) sio2.in.push_back(iram[(d.madr + k) & 0x1FFFFF]);
    }
    if (c == 12) { sio2_deliver(); return; }   // stays busy until the transfer has produced data
    if (c == 6) {
        const u32 n = (d.bcr & 0xFFFF) ? d.bcr & 0xFFFF : 0x10000;
        for (u32 k = 0; k < n; k++) { const u32 a = d.madr - k * 4, v = k == n - 1 ? 0xFFFFFF : (a - 4) & 0x1FFFFF; std::memcpy(&iram[a & 0x1FFFFC], &v, 4); }
    }
    iop_dma_done(c);
}

// ---------------- SIO2 ----------------
void System::sio2_deliver() {
    IDma& d = idma[12];
    if (!(d.chcr & 0x01000000) || sio2.out.empty()) return;
    const u32 bytes = (d.bcr & 0xFFFF) * (d.bcr >> 16) * 4;
    for (u32 k = 0; k < bytes && !sio2.out.empty(); k++) { iram[(d.madr + k) & 0x1FFFFF] = sio2.out.front(); sio2.out.pop_front(); }
    iop_dma_done(12);
}

void System::pad(const std::vector<u8>& cmd, std::vector<u8>& res) {
    auto at = [&](size_t i) -> u8 { return i < cmd.size() ? cmd[i] : 0; };
    auto put = [&](std::initializer_list<u8> d) { size_t i = 3; for (u8 b : d) if (i < res.size()) res[i++] = b; };
    const u8 c = at(1);
    const bool config = sio2.config;
    if (res.size() < 3) return;
    const bool pressure = sio2.analog && (sio2.mask & 0x3FFC0);
    res[1] = config ? 0xF3 : pressure ? 0x79 : sio2.analog ? 0x73 : 0x41;
    res[2] = 0x5A;
    if (c == 0x42 || (c == 0x43 && !config)) {
        const u16 b = (u16)~buttons;
        if (sio2.analog || config) put({(u8)b, (u8)(b >> 8), stick[0], stick[1], stick[2], stick[3]}); else put({(u8)b, (u8)(b >> 8)});
        if (pressure && c == 0x42) {
            // right, left, up, down, triangle, circle, cross, square, L1, R1, L2, R2
            static const u16 order[12] = {0x20, 0x80, 0x10, 0x40, 0x1000, 0x2000, 0x4000, 0x8000, 0x400, 0x800, 0x100, 0x200};
            for (size_t k = 0; k < 12 && 9 + k < res.size(); k++) res[9 + k] = (buttons & order[k]) ? 0xFF : 0x00;
        }
        pad_polls++;
    } else {
        put({0, 0, 0, 0, 0, 0});
        if (config) switch (c) {
        case 0x40: put({0x00, 0x00, 0x02, 0x00, 0x00, 0x5A}); break;   // configure one pressure button
        case 0x41: if (sio2.analog) put({0xFF, 0xFF, 0x03, 0x00, 0x00, 0x5A}); break;   // available poll bytes
        case 0x4F: sio2.mask = at(3) | (at(4) << 8) | (at(5) << 16); put({0, 0, 0, 0, 0, 0x5A}); break;
        case 0x44: sio2.analog = at(3) == 1; sio2.mask = 0x3F; break;
        case 0x45: put({0x03, 0x02, (u8)sio2.analog, 0x02, 0x01, 0x00}); break;
        case 0x46: if (at(3) == 0) put({0, 0, 1, 2, 0, 0x0A}); else put({0, 0, 1, 1, 1, 0x14}); break;
        case 0x47: put({0, 0, 2, 0, 1, 0}); break;
        case 0x4C: put({0, 0, 0, (u8)(at(3) ? 7 : 4), 0, 0}); break;
        case 0x4D: put({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}); break;
        }
    }
    if (c == 0x43) sio2.config = at(3) == 1;
}

void System::sio2_run() {
    const IDma& d = idma[12];
    const u32 out_block = (d.chcr & 0x01000000) ? (d.bcr & 0xFFFF) * 4 : 0;
    std::vector<u8> out;
    size_t pos = 0;
    bool answered = false;
    sio2.recv1 = 0x1100;
    for (u32 s3 : sio2.send3) {
        const u32 len = (s3 >> 8) & 0x1FF;
        if (!len) break;
        std::vector<u8> cmd(len, 0), res(len, 0xFF);
        for (u32 k = 0; k < len && pos + k < sio2.in.size(); k++) cmd[k] = sio2.in[pos + k];
        pos += sio2.in_block ? sio2.in_block : len;
        if ((s3 & 3) == 0 && cmd[0] == 0x01) { pad(cmd, res); answered = true; }
        // RECV1 covers the whole transfer: an empty port 2 polled together with port 1 must not hide the pad in port 1
        sio2.recv1 = answered ? 0x1100 : 0x1D100;   // nothing answered: empty slot, multitap or memory card
        {   // pad log: each new kind of exchange once, to the window and to avops2_pad.txt
            auto at = [&](const std::vector<u8>& v, size_t i) -> u64 { return i < v.size() ? v[i] : 0; };
            const u64 key = (u64)(s3 & 3) | at(cmd, 0) << 8 | at(cmd, 1) << 16 | at(cmd, 3) << 24 | at(res, 1) << 32 | (u64)len << 40;
            if (sio2.seen.size() < 120 && std::find(sio2.seen.begin(), sio2.seen.end(), key) == sio2.seen.end()) {
                const bool first = sio2.seen.empty();
                sio2.seen.push_back(key);
                char h[96];
                std::snprintf(h, sizeof h, "[PAD] port=%u len=%u recv1=%05X send3=%08X tx:", (unsigned)(s3 & 3), (unsigned)len, (unsigned)sio2.recv1, (unsigned)s3);
                std::string l = first ? std::string("[PAD] ban padfix2\n") + h : std::string(h);
                for (u8 v : cmd) { std::snprintf(h, sizeof h, " %02X", v); l += h; }
                l += " rx:";
                for (u8 v : res) { std::snprintf(h, sizeof h, " %02X", v); l += h; }
                l += "\n";
                tty += l;
                std::ofstream("avops2_pad.txt", first ? std::ios::trunc : std::ios::app) << l;
            }
        }
        out.insert(out.end(), res.begin(), res.end());
        if (out_block) out.resize((out.size() + out_block - 1) / out_block * out_block, 0);
    }
    sio2.out.assign(out.begin(), out.end());
    sio2.in.clear(); sio2.in_block = 0;
    sio2_deliver();
    iop_irq(17);
}

// ---------------- IOP bus ----------------
// No device is ever connected, so the controller never raises an event or an interrupt. The frame counter does
// not run. Register behaviour follows the OpenHCI 1.0a specification.
u32 System::ohci_read(u32 off) const {
    switch (off) {
    case 0x00: return 0x10;                       // HcRevision
    case 0x04: return ohci.control;
    case 0x08: return ohci.cmd;
    case 0x0C: return ohci.status;
    case 0x10: case 0x14: return ohci.enable;
    case 0x18: return ohci.hcca;
    case 0x20: case 0x24: case 0x28: case 0x2C: return ohci.ed[(off - 0x20) / 4];
    case 0x34: return ohci.fminterval;
    case 0x40: return ohci.periodic;
    case 0x44: return ohci.lsthresh;
    case 0x48: return 2;                          // HcRhDescriptorA: two downstream ports
    case 0x54: case 0x58: return ohci.port[(off - 0x54) / 4];
    default: return 0;                            // PeriodCurrentED, DoneHead, FmRemaining, FmNumber, the rest
    }
}

void System::ohci_write(u32 off, u32 v, u32 mask) {
    auto merge = [&](u32& r) { r = (r & ~mask) | (v & mask); };
    v &= mask;
    switch (off) {
    case 0x04: merge(ohci.control); break;
    case 0x08:
        if (v & 1) {                              // HostControllerReset: done at once, the bit reads back 0
            const u32 p0 = ohci.port[0], p1 = ohci.port[1];
            ohci = Ohci{};
            ohci.port[0] = p0; ohci.port[1] = p1;
            ohci.control = 0xC0;                  // UsbSuspend
        } else ohci.cmd |= v & 0x0E;
        break;
    case 0x0C: ohci.status &= ~v; break;
    case 0x10: ohci.enable |= v; break;
    case 0x14: ohci.enable &= ~v; break;
    case 0x18: merge(ohci.hcca); ohci.hcca &= ~0xFFu; break;
    case 0x20: case 0x24: case 0x28: case 0x2C: merge(ohci.ed[(off - 0x20) / 4]); break;
    case 0x34: merge(ohci.fminterval); break;
    case 0x40: merge(ohci.periodic); break;
    case 0x44: merge(ohci.lsthresh); break;
    case 0x50:                                    // HcRhStatus: global port power
        if (v & 0x10000) ohci.port[0] = ohci.port[1] = 0x100;
        if (v & 1) ohci.port[0] = ohci.port[1] = 0;
        break;
    case 0x54: case 0x58:                         // nothing to enable or reset on an empty port, only power
        if (v & 0x100) ohci.port[(off - 0x54) / 4] = 0x100;
        if (v & 0x200) ohci.port[(off - 0x54) / 4] = 0;
        break;
    }
}

u32 System::iop_read(u32 va, int size) {
    const u32 a = phys_iop(va);
    u32 v = 0;
    if (a < 0x00800000) return load(&iram[a & 0x1FFFFF], size);
    if (a - 0x1FC00000 < 0x400000) { std::memcpy(&v, &bios[a - 0x1FC00000], size); return v; }
    if (a - 0x1F800000 < 0x400) { std::memcpy(&v, &iscratch[a & 0x3FF], size); return v; }
    if (stall.sampling && a >= 0x1D000000 && a < 0x1FC00000 && a - 0x1F800000 >= 0x400) stall.iop_io[a]++;
    if (a - 0x1D000000 < 0x80) {
        switch (a & 0x70) { case 0x00: v = mscom; break; case 0x10: v = smcom; break; case 0x20: v = msflg; break;
                            case 0x30: v = smflg; break; case 0x40: v = sifctl | 0xF0000002; break; case 0x60: v = bd6; break; }
        return v >> ((a & 3) * 8);
    }
    if (a - 0x1F402000 < 0x100) return cd_read(a & 0xFF);
    if (a == 0x1F900344 || a == 0x1F900744) {
        // SPU2 STATX. Bit 7 follows the DMA mode in core ATTR (0x19A, bits 4-5), as in PCSX2; transfers are instant
        // so the busy bit 10 stays 0. libsd's reset waits for (STATX & 0x7FF) == 0.
        const u32 attr = spu.reg[(a - 0x1F900000 - 0x344 + 0x19A) >> 1];
        return (attr & 0x30) ? 0x80 : 0;
    }
    const u32 o = a - 0x1F801000;
    if (o < 0xF000) {
        const u32 sh = (a & 3) * 8;
        if (ps1_mode && o - 0x810 < 8) return (o < 0x814 ? gpu_read() : gpu_stat()) >> sh;
        if (o - 0x600 < 0x100) return ohci_read((o - 0x600) & ~3u) >> sh;
        if (o == 0x70) return istat;
        if (o == 0x74) return imask;
        if (o == 0x78) { const u32 r = ictrl; ictrl = 0; return r; }
        if ((o >= 0x80 && o < 0xF0) || (o >= 0x500 && o < 0x560)) {
            const IDma& d = idma[o < 0x100 ? (o - 0x80) / 16 : 7 + (o - 0x500) / 16];
            return ((o & 0xC) == 0 ? d.madr : (o & 0xC) == 4 ? d.bcr : (o & 0xC) == 8 ? d.chcr : d.tadr) >> sh;
        }
        if (o == 0xF0) return dpcr;
        if ((o & ~3u) == 0xF4) { const bool m = (dicr & 0x8000) || ((dicr & 0x800000) && ((dicr >> 16) & (dicr >> 24) & 0x7F)); return (dicr | (m ? 0x80000000u : 0)) >> sh; }
        if (o == 0x570) return dpcr2;
        if ((o & ~3u) == 0x574) return dicr2 >> sh;
        if (o == 0x578) return dmacen;
        if (o == 0x57C) return dmacinten;
        if ((o >= 0x100 && o < 0x130) || (o >= 0x480 && o < 0x4B0)) {
            ITimer& t = it[o < 0x200 ? (o - 0x100) / 16 : 3 + (o - 0x480) / 16];
            if ((o & 0xF) < 4) return (u32)(t.count >> sh);
            if ((o & 0xF) == 4) { const u32 m = t.mode; t.mode &= ~0x1800u; return m; }
            return (u32)(t.target >> sh);
        }
        if (o == 0x7264) { if (sio2.out.empty()) return 0; const u8 r = sio2.out.front(); sio2.out.pop_front(); return r; }
        if (o == 0x7268) return sio2.ctrl & ~1u;
        if (o == 0x726C) return sio2.recv1;
        if (o == 0x7270) return 0xF;
        auto f = iopio.find(a & ~3u);
        return f == iopio.end() ? 0 : f->second >> sh;
    }
    if (a - 0x1F900000 < 0x800) {
        const u32 off = (a - 0x1F900000) & ~1u;
        v = spu_read(off);
        if (size == 4 && off + 2 < 0x800) v |= (u32)spu_read(off + 2) << 16;
        return v >> ((a & 1) * 8);
    }
    return 0;
}

void System::iop_write(u32 va, u32 v, int size) {
    const u32 a = phys_iop(va);
    if (a < 0x00800000) { store(&iram[a & 0x1FFFFF], v, size); return; }
    if (a - 0x1F800000 < 0x400) { std::memcpy(&iscratch[a & 0x3FF], &v, size); return; }
    if (a - 0x1D000000 < 0x80) {
        switch (a & 0x70) {
        case 0x10: smcom = v; break;
        case 0x20: msflg &= ~v; trace("IOP clr MSFLG", v, msflg); break;
        case 0x30: smflg |= v; trace("IOP set SMFLG", v, smflg); break;
        case 0x40: {
            if (v & 0xA0) { sifctl &= ~0xF000u; sifctl |= 0x2000; }
            const u32 t = v & 0xF0;
            sifctl = (sifctl & t) ? sifctl & ~t : sifctl | t;
        } break;
        case 0x60: bd6 = v; break;
        }
        return;
    }
    if (a - 0x1F402000 < 0x100) { cd_write(a & 0xFF, (u8)v); return; }
    const u32 o = a - 0x1F801000;
    if (o < 0xF000) {
        const u32 sh = (a & 3) * 8, m = (size == 4 ? ~0u : size == 2 ? 0xFFFFu : 0xFFu) << sh, x = v << sh;
        if (ps1_mode && o - 0x810 < 8) gpu_write(o < 0x814 ? Pgpu::GP0 : Pgpu::GP1, x);
        else if (o - 0x600 < 0x100) ohci_write((o - 0x600) & ~3u, x, m);
        else if (o == 0x70) istat &= v;
        else if (o == 0x74) imask = v;
        else if (o == 0x78) ictrl = v & 1;
        else if ((o >= 0x80 && o < 0xF0) || (o >= 0x500 && o < 0x560)) {
            const int c = o < 0x100 ? (o - 0x80) / 16 : 7 + (o - 0x500) / 16;
            IDma& d = idma[c];
            u32& r = (o & 0xC) == 0 ? d.madr : (o & 0xC) == 4 ? d.bcr : (o & 0xC) == 8 ? d.chcr : d.tadr;
            r = (r & ~m) | (x & m);
            if ((o & 0xC) == 8) iop_dma(c);
        } else if (o == 0xF0) dpcr = v;
        else if ((o & ~3u) == 0xF4) { const u32 fl = dicr & 0x7F000000 & ~(x & m); dicr = (dicr & ~m & 0xFFFFFF) | (x & m & 0xFFFFFF) | fl; }
        else if (o == 0x570) dpcr2 = v;
        else if ((o & ~3u) == 0x574) { const u32 fl = dicr2 & 0x7F000000 & ~(x & m); dicr2 = (dicr2 & ~m & 0xFFFFFF) | (x & m & 0xFFFFFF) | fl; }
        else if (o == 0x578) dmacen = v;
        else if (o == 0x57C) dmacinten = v;
        else if ((o >= 0x100 && o < 0x130) || (o >= 0x480 && o < 0x4B0)) {
            ITimer& t = it[o < 0x200 ? (o - 0x100) / 16 : 3 + (o - 0x480) / 16];
            if ((o & 0xF) < 4) t.count = x;
            else if ((o & 0xF) == 4) { t.mode = (x & 0x63FF) | 0x400; t.count = 0; t.frac = 0; }
            else t.target = (t.target & ~(u64)m) | (x & m);
        } else {
            iopio[a & ~3u] = x;
            if (o >= 0x7200 && o < 0x7240) sio2.send3[(o - 0x7200) / 4] = v;
            else if (o == 0x7260) sio2.in.push_back((u8)v);
            else if (o == 0x7268) {
                sio2.ctrl = v;
                if (v & 1) sio2_run(); else if (v & 0xC) { sio2.in.clear(); sio2.out.clear(); sio2.in_block = 0; }
            }
        }
        return;
    }
    if (a - 0x1F900000 < 0x800) {
        const u32 off = (a - 0x1F900000) & ~1u;
        spu_write(off, (u16)v);
        if (size == 4 && off + 2 < 0x800) spu_write(off + 2, (u16)(v >> 16));
    }
}

// Watch IOP import stubs ("j target; li $zero, n") to capture printf/Kprintf and library names
void System::iop_hook() {
    const u32 pc = iop.pc & 0x1FFFFF;
    if ((iop.pc & 0x1FFFFFFF) >= 0x200000) return;
    u32 ins, next;
    std::memcpy(&ins, &iram[pc], 4);
    if ((ins >> 26) != 2) return;
    std::memcpy(&next, &iram[(pc + 4) & 0x1FFFFC], 4);
    if ((next & 0xFFFF0000) != 0x24000000) return;
    const u32 n = next & 0xFFFF;
    std::string lib;
    for (u32 b = pc; b >= 4 && b + 0x800 > pc; b -= 4) {
        u32 w; std::memcpy(&w, &iram[b], 4);
        if (w == 0x41E00000) { lib.assign((const char*)&iram[b + 12], strnlen((const char*)&iram[b + 12], 8)); break; }
    }
    if (lib.empty()) return;
    imports[lib + ":" + std::to_string(n)]++;
    if (stall.sampling && lib == "libsd" && n >= 17 && n <= 20 && stall.sd.size() < 24)
        stall.sd.push_back({n, iop.r[4], iop.r[5], iop.r[6], iop.r[7], iop_read(iop.r[29] + 16, 4), iop.r[31], 0, false});
    auto str = [&](u32 p) { std::string s; p &= 0x1FFFFF; while (p < 0x200000 && iram[p] && s.size() < 200) s += (char)iram[p++]; return s; };
    auto out = [&](const std::string& s) { for (char c : s) print(partial_iop, c, "[IOP] "); };
    if (lib == "loadcore" && n == 6) {
        const u32 t = iop.r[4] & 0x1FFFFF;
        if (t < 0x1FFF00) out("library registered: " + std::string((const char*)&iram[t + 12], strnlen((const char*)&iram[t + 12], 8)) + "\n");
    } else if ((lib == "stdio" && n == 4) || (lib == "sysmem" && n == 14)) {
        const std::string f = str(iop.r[4]);
        std::string res;
        int arg = 1;
        for (size_t k = 0; k < f.size(); k++) {
            if (f[k] != '%') { res += f[k]; continue; }
            std::string spec = "%";
            while (++k < f.size() && std::strchr("-+ #0123456789.lh", f[k])) if (f[k] != 'l' && f[k] != 'h') spec += f[k];
            if (k >= f.size()) break;
            if (f[k] == '%') { res += '%'; continue; }
            u32 val;
            if (arg < 4) val = iop.r[4 + arg]; else val = iop_read(iop.r[29] + arg * 4, 4);
            arg++;
            char buf[64];
            if (f[k] == 's') res += str(val);
            else if (spec.size() < 8) { spec += std::strchr("diuxXc", f[k]) ? f[k] : 'x'; std::snprintf(buf, sizeof buf, spec.c_str(), val); res += buf; }
        }
        out(res);
    }
}

// The IOP restarts from the reset vector with ICFG bit 3 set; the boot ROM then jumps to TBIN, the PlayStation BIOS
void System::ps1_reset() {
    if (!ps1_mode) tty += "[EMU] IOP chuyen sang che do PS1\n";
    ps1_mode = true; ps1_frac = 0; ps1_exe_started = false; ps1_since = frames;
    iop.reset();
    std::fill(iram.begin(), iram.end(), 0); std::memset(iscratch, 0, sizeof iscratch);
    std::memset(idma, 0, sizeof idma); std::memset(it, 0, sizeof it);
    istat = imask = dpcr = dpcr2 = dicr = dicr2 = dmacen = dmacinten = 0;
    ictrl = 1;
    iopio.clear(); sif0.clear(); sif1.clear();
    iopio[0x1F801450] = 8;
    cd.busy = false; cd.left = 0; cd.block.clear(); cd_istat = 0;   // a PS2 drive command must not finish into the PS1
    { auto out = std::move(spu.out); spu = Spu2{}; spu.out = std::move(out); }   // PS2 voices stop playing
    gpu_reset();
}

// Text the PlayStation kernel prints: A0(3Ch) and B0(3Dh) are putchar
void System::ps1_hook() {
    const u32 pc = iop.pc & 0x1FFFFFFF;
    if ((pc == 0xA0 && iop.r[9] == 0x3C) || (pc == 0xB0 && iop.r[9] == 0x3D)) print(partial_iop, (char)iop.r[4], "[PS1] ");
    // Two seconds in, the kernel is up and the shell is running (from 30000h) with interrupts enabled: take over
    // from it, outside any exception or branch. (The first arrival at 30000h is only the shell's unpacker.)
    if (ps1_exe_started || ps1_exe.size() <= 0x800 || frames - ps1_since < 120 || pc - 0x30000 >= 0x1D0000 || !(iop.sr & 1) || iop.branch) return;
    ps1_exe_started = true;
    auto word = [&](size_t at) { u32 v; std::memcpy(&v, &ps1_exe[at], 4); return v; };
    if (std::memcmp(ps1_exe.data(), "PS-X EXE", 8)) { note("ps1_exe: khong phai tep PS-X EXE"); return; }
    const u32 entry = word(0x10), gp = word(0x14), to = word(0x18) & 0x1FFFFF, sp = word(0x30) + word(0x34);
    const size_t size = std::min<size_t>({word(0x1C), ps1_exe.size() - 0x800, 0x200000 - (size_t)to});
    std::memcpy(&iram[to], &ps1_exe[0x800], size);
    iop.pc = entry; iop.npc = entry + 4; iop.ld_reg = 0;
    iop.sr &= ~1u;   // the shell's interrupt handlers stay out of the program's way
    iop.r[28] = gp;
    if (word(0x30)) iop.r[29] = iop.r[30] = sp;
    note("ps1_exe: da nap chuong trinh PS1 thay cho shell");
}

void System::timers(u32 cyc, u32 iop_cyc) {
    cd_tick((s32)iop_cyc);
    gpu_tick(iop_cyc);
    static const u32 ediv[4] = {2, 32, 512, 18740};
    for (int i = 0; i < 4; i++) {
        Timer& t = et[i];
        if (!(t.mode & 0x80)) continue;
        t.frac += cyc;
        const u32 d = ediv[t.mode & 3], n = t.frac / d;
        t.frac %= d;
        if (!n) continue;
        const u32 old = t.count;
        u32 now = old + n;
        if (old < t.comp && now >= t.comp && (t.mode & 0x100)) { if (!(t.mode & 0x400)) ee_irq(9 + i); t.mode |= 0x400; }
        if ((t.mode & 0x40) && old < t.comp && now >= t.comp) now -= t.comp;
        if (now > 0xFFFF) { if (t.mode & 0x200) { if (!(t.mode & 0x800)) ee_irq(9 + i); t.mode |= 0x800; } now &= 0xFFFF; }
        t.count = now;
    }
    static const int irq[6] = {4, 5, 6, 14, 15, 16};
    static const u32 pre[4] = {1, 8, 16, 256};
    for (int i = 0; i < 6; i++) {
        ITimer& t = it[i];
        u32 d = 1;
        if (i == 0 && (t.mode & 0x100)) d = 3;
        else if ((i == 1 || i == 3) && (t.mode & 0x100)) d = ps1_mode ? 2153 : 2344;   // IOP clocks per scanline
        else if (i == 2 && (t.mode & 0x200)) d = 8;
        else if (i >= 4) d = pre[(t.mode >> 13) & 3];
        t.frac += iop_cyc;
        u32 n = t.frac;
        if (d == 1) t.frac = 0; else { n /= d; t.frac %= d; }
        if (!n) continue;
        const u64 old = t.count, max = i < 3 ? 0xFFFF : 0xFFFFFFFF;
        u64 now = old + n;
        if (t.target && old < t.target && now >= t.target) {
            t.mode |= 0x800;
            if (t.mode & 0x10) iop_irq(irq[i]);
            if (t.mode & 8) now -= t.target;
        }
        if (now > max) { t.mode |= 0x1000; if (t.mode & 0x20) iop_irq(irq[i]); now &= max; }
        t.count = now;
    }
}

namespace {
template <class M> std::vector<std::pair<typename M::key_type, u64>> top(const M& m, size_t n) {
    std::vector<std::pair<typename M::key_type, u64>> v(m.begin(), m.end());
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (v.size() > n) v.resize(n);
    return v;
}
}

// Hashes the displayed buffer in VRAM and says whether that picture was not seen in the last few checks
bool System::screen_changed() {
    if (!(gs.pmode & 3)) return false;
    const bool second = gs.pmode & 2;
    const u64 fb = second ? gs.dispfb2 : gs.dispfb1, dp = second ? gs.display2 : gs.display1;
    const u32 width = (u32)((fb >> 9) & 0x3F), psm = (u32)((fb >> 15) & 0x1F), h = (u32)((dp >> 44) & 0x7FF) + 1;
    const u32 page_h = (psm == 0x02 || psm == 0x0A) ? 64 : 32;   // a page is 2048 words: 64x32 or 64x64 pixels
    const size_t base = (size_t)(fb & 0x1FF) * 2048, words = (size_t)width * ((h + page_h - 1) / page_h) * 2048;
    gs.sync();
    u64 hash = 0xCBF29CE484222325ull ^ fb;
    for (size_t k = 0; k < words; k++) hash = (hash ^ gs.vram[(base + k) & (gs.vram.size() - 1)]) * 0x100000001B3ull;
    for (u64 seen : stall.screens) if (seen == hash) return false;
    stall.screens[stall.nscreens++ & 7] = hash;
    return true;
}

void System::stall_check() {
    auto begin = [&] {
        stall.sampling = true;
        rpc_calls.clear(); stall.sd.clear();
        stall.ee_pc.clear(); stall.iop_pc.clear(); stall.ee_io.clear(); stall.iop_io.clear();
        stall.imports = imports;
        stall.prims = gs.prims; stall.uploads = gs.uploads; stall.packets = gs.packets;
        stall.sif0 = sif0_words; stall.sif1 = sif1_words; stall.pads = pad_polls;
    };
    if (stall.asked) {
        if (stall.asked == 5) begin();
        if (!--stall.asked) { stall.sampling = false; stall_report(true); stall.quiet = 0; stall.tty_size = tty.size(); }
        return;
    }
    if (stall.reports >= 3) return;
    const bool moved = frames % 16 == 0 && screen_changed();
    if (moved || tty.size() != stall.tty_size || cd.sectors_read != stall.sectors) {
        stall.tty_size = tty.size(); stall.sectors = cd.sectors_read;
        stall.quiet = 0; stall.sampling = false;
        return;
    }
    stall.quiet++;
    if (stall.quiet == stall_frames) {   // start a one-frame sample
        begin();
    } else if (stall.sampling && stall.quiet == stall_frames + 4) {
        stall.sampling = false;
        stall_report();
        stall.reports++; stall.quiet = 0; stall.tty_size = tty.size();
    }
}

void System::stall_report(bool asked) {
    char b[256];
    std::string text;
    auto line = [&](auto... args) { std::snprintf(b, sizeof b, args...); text += b; text += "\n"; tty += "[EMU] "; tty += b; tty += "\n"; };
    auto u = [](u64 v) { return (unsigned long long)v; };
    line("===== BAO CAO TREO %u (hay gui toan bo cho nguoi sua) =====", stall.reports + 1);
    line("khung=%llu EE=%08X IOP=%08X cd=%llu ncmd=%02X cdbusy=%d", u(frames), ee.pc, iop.pc, u(cd.sectors_read), cd.ncmd, (int)cd.busy);
    line("trong 4 khung: prims=%llu uploads=%llu gif=%llu sif0=%llu sif1=%llu pad=%llu", u(gs.prims - stall.prims), u(gs.uploads - stall.uploads),
         u(gs.packets - stall.packets), u(sif0_words - stall.sif0), u(sif1_words - stall.sif1), u(pad_polls - stall.pads));
    line("VU tu luc bat dau: vu0=%llu vu1=%llu xgkick=%llu", u(vu0_runs), u(vu1_runs), u(xgkicks));
    line("EPC=%08X Cause=%08X BadVAddr=%08X ngoai le=%llu", ee.cop0[14], ee.cop0[13], ee.cop0[8], u(ee.fault_count));
    if (!ee.first_fault.empty()) line("ngoai le dau tien: %s", ee.first_fault.c_str());
    for (u32 k = ee.ncalls > 8 ? ee.ncalls - 8 : 0; k < ee.ncalls; k++) {
        const auto& c = ee.calls[k & 7];
        line("syscall %02X a0=%08X tai %08X ra=%08X", c.no, c.a0, c.pc, c.ra);
    }
    line("INTC stat=%04X mask=%04X D_STAT=%08X SR=%08X GS_CSR=%08X IMR=%04X", intc_stat, intc_mask, d_stat, ee.cop0[12], (u32)gs.csr, (u32)gs.imr);
    if (ps1_mode) line("PS1 GPU: gp0=%llu gp1=%llu dma=%llu kieu=%u con=%X cho=%u chua doc=%u GPUSTAT=%08X D2=%08X D7=%08X/%X", u(pg.gp0), u(pg.gp1),
                       u(pg.dmas), pg.xfer.kind, pg.xfer.left, pg.held, pg.unread, gpu_stat(), idma[2].chcr, dch[7].chcr, dch[7].qwc);
    line("SIF msflg=%08X smflg=%08X  IOP istat=%08X imask=%08X ictrl=%u", msflg, smflg, istat, imask, ictrl);
    for (int c = 0; c < 10; c++)
        if (dch[c].chcr & 0x100) line("DMA EE kenh %d dang cho: chcr=%08X madr=%08X qwc=%X tadr=%08X", c, dch[c].chcr, dch[c].madr, dch[c].qwc, dch[c].tadr);
    for (int c = 0; c < 13; c++)
        if (idma[c].chcr & 0x01000000) line("DMA IOP kenh %d dang cho: chcr=%08X madr=%08X bcr=%08X", c, idma[c].chcr, idma[c].madr, idma[c].bcr);
    for (const auto& p : top(stall.ee_pc, 8)) line("EE pc %08X x%llu", p.first, u(p.second));
    for (int r = 0; r < 32; r += 4)
        line("EE r%02d=%08X r%02d=%08X r%02d=%08X r%02d=%08X", r, ee.r[r].w[0], r + 1, ee.r[r + 1].w[0], r + 2, ee.r[r + 2].w[0], r + 3, ee.r[r + 3].w[0]);
    // code around the hottest addresses (user segment and kseg0 map straight to RAM or ROM)
    auto dump = [&](const char* cpu, u32 pc, const u8* mem, u32 size) {
        const u32 p = pc & 0x1FFFFFFF;
        const u8* base = p < size ? mem : p - 0x1FC00000 < bios.size() ? bios.data() : nullptr;
        if (!base) return;
        const u32 at = base == mem ? p : p - 0x1FC00000, limit = base == mem ? size : (u32)bios.size();
        for (u32 o = at >= 64 ? (at - 64) & ~15u : 0; o < at + 64 && o + 16 <= limit; o += 16) {
            u32 w[4]; std::memcpy(w, base + o, 16);
            line("%s %08X: %08X %08X %08X %08X", cpu, pc - at + o, w[0], w[1], w[2], w[3]);
        }
    };
    std::vector<u32> shown;
    for (const auto& p : top(stall.ee_pc, 8)) {
        bool near = false;
        for (u32 s : shown) near |= p.first - s + 64 < 128;
        if (near || shown.size() >= 3) continue;
        shown.push_back(p.first);
        dump("EEM", p.first, ram.data(), (u32)ram.size());
    }
    for (const auto& p : top(stall.ee_io, 12)) line("EE doc IO %08X x%llu", p.first, u(p.second));
    for (const auto& p : top(stall.iop_pc, 4)) line("IOP pc %08X x%llu", p.first, u(p.second));
    for (const auto& p : top(stall.iop_pc, 1)) dump("IOPM", p.first, iram.data(), (u32)iram.size());
    for (const auto& p : top(stall.iop_io, 12)) line("IOP doc IO %08X x%llu", p.first, u(p.second));
    std::map<std::string, u64> delta;
    for (const auto& p : imports) { const auto f = stall.imports.find(p.first); const u64 n = p.second - (f == stall.imports.end() ? 0 : f->second); if (n) delta[p.first] = n; }
    for (const auto& p : top(delta, 16)) line("IOP goi %s x%llu", p.first.c_str(), u(p.second));
    for (const auto& p : top(rpc_calls, 16)) line("RPC sid=%08X ham=%X x%llu", p.first.first, p.first.second, u(p.second));
    int on = 0;
    for (const auto& core : spu.voice) for (const auto& v : core) on += v.env;
    line("SPU2 voice dang phat=%d irq=%llu dma=%llu ATTR=%04X/%04X IRQA=%05X/%05X ADMAS=%X/%X", on, u(spu.irqs), u(spu.dmas),
         spu.reg[0x19A >> 1], spu.reg[0x59A >> 1], spu_addr(0x19C), spu_addr(0x59C), spu.reg[0x1B0 >> 1], spu.reg[0x5B0 >> 1]);
    static const char* const sdname[4] = {"sceSdVoiceTrans", "sceSdBlockTrans", "sceSdVoiceTransStatus", "sceSdBlockTransStatus"};
    for (const auto& c : stall.sd) line("libsd:%u %s a0=%X a1=%X a2=%08X a3=%08X a4=%X ra=%08X ret=%08X%s", c.fn, sdname[c.fn - 17], c.a0, c.a1, c.a2, c.a3, c.a4,
                                        c.ra, c.ret, c.returned ? "" : " (CHUA TRA VE)");
    line("DPCR=%08X DPCR2=%08X DICR=%08X DICR2=%08X DMACEN=%08X DMACINTEN=%08X", dpcr, dpcr2, dicr, dicr2, dmacen, dmacinten);
    for (int c : {4, 7, 9, 10}) line("IOP DMA %d: chcr=%08X madr=%08X bcr=%08X tadr=%08X", c, idma[c].chcr, idma[c].madr, idma[c].bcr, idma[c].tadr);
    for (int c = 0; c < 2; c++) line("SPU2 core %d: TSA=%05X ADMAS=%X dma_left=%X adma_left=%X", c, spu.tsa[c], spu.reg[(c * 0x400 + 0x1B0) >> 1], spu.dma_left[c], spu.adma_left[c]);
    line("SIF mscom=%08X smcom=%08X ctrl=%08X hang doi sif0=%zu sif1=%zu word", mscom, smcom, sifctl, sif0.size(), sif1.size());
    line("IPU cmd=%X ctrl=%08X BP=%08X ra=%zu lenh=%llu mb=%llu", ipu.command(), ipu.read(0x10), ipu.bit_position(), ipu.output_count(), u(ipu.commands), u(ipu.macroblocks));
    for (int c : {3, 4, 5, 6}) line("EE DMA %d: chcr=%08X madr=%08X qwc=%X tadr=%08X", c, dch[c].chcr, dch[c].madr, dch[c].qwc, dch[c].tadr);
    line("IOP sr=%08X cause=%08X epc=%08X", iop.sr, iop.cause, iop.epc);
    for (int r = 0; r < 32; r += 4) line("IOP r%02d=%08X r%02d=%08X r%02d=%08X r%02d=%08X", r, iop.r[r], r + 1, iop.r[r + 1], r + 2, iop.r[r + 2], r + 3, iop.r[r + 3]);
    {   // the latest DMA and SIF events, oldest first; a file of its own so the report stays in the log
        std::ofstream f("avops2_trace.txt", stall.reports ? std::ios::app : std::ios::trunc);
        f << "== bao cao " << stall.reports + 1 << " ==\n";
        for (u32 k = ntrace > 4096 ? ntrace - 4096 : 0; k < ntrace; k++) {
            const Event& e = events[k & 4095];
            char row[160];
            std::snprintf(row, sizeof row, "khung=%llu EE=%08X IOP=%08X %s %X %08X\n", u(e.frame), e.ee, e.iop, e.what, e.a, e.b);
            f << row;
        }
    }
    for (u32 k = spu.nlog > 16 ? spu.nlog - 16 : 0; k < spu.nlog; k++) {
        const auto& d = spu.log[k & 15];
        line("SPU DMA kenh %u chcr=%08X tsa=%05X madr=%06X byte=%X adma=%X", d.ch, d.chcr, d.tsa, d.madr, d.bytes, d.adma);
    }
    if (asked || !stall.reports) {   // the IOP code and sound memory themselves, to be disassembled
        auto save = [&](const char* name, const void* data, size_t size) {
            std::ofstream f(name, std::ios::binary);
            f.write((const char*)data, (std::streamsize)size);
            std::error_code ec;
            const std::string path = std::filesystem::absolute(name, ec).u8string();
            line("%s %.200s", f ? "da ghi" : "KHONG ghi duoc", path.c_str());
        };
        save("avops2_iop.bin", iram.data(), iram.size());
        save("avops2_spu.bin", spu.ram.data(), spu.ram.size() * sizeof(u16));
        save("avops2_ee.bin", ram.data(), ram.size());   // to disassemble the EE loop and find who writes what it waits for
    }
    line("===== HET BAO CAO =====");
    std::ofstream("avops2_report.txt", asked || !stall.reports ? std::ios::trunc : std::ios::app) << text;
}

void System::run_frame() {
    const Ticks timing(prof_frame);
    for (int line = 0; line < 262; line++) {
        if (line == 240) {
            gs.csr ^= 0x2000; gs.csr |= 8;
            gs.render(frame, frame_w, frame_h);
            if (!(gs.imr & 0x800)) ee_irq(0);
            ee_irq(2); iop_irq(0);
            // Interrupts are not recognised instantly: code polling I_STAT must get a chance to see the flag
            ee.run(8);
        }
        if (line == 261) { ee_irq(3); iop_irq(11); }
        for (int s = 0; s < 293; s++) {   // 293 * 64 = one scanline of EE cycles
            const bool timed = ++prof_slice % kProfStride == 0;
            u64 t = 0, drawn = 0, clock = 0;   // clock = cost of reading the counter, part of every interval
            if (timed) { const u64 c = ticks(); t = ticks(); clock = t - c; drawn = prof_gs + prof_vu; }
            ee.check_irq();
            ee.run(64);
            if (timed) {   // drawing and VU programs started from the EE have their own counters
                const u64 now = ticks();
                prof_ee += (s64)(now - t - clock - (prof_gs + prof_vu - drawn)) * kProfStride;
                t = ticks();
            }
            u32 budget = 8;   // IOP clocks in 64 EE cycles: 36.864 MHz, or 33.8688 MHz as a PlayStation
            if (ps1_mode) { ps1_frac += 64 * 147; budget = ps1_frac / 1280; ps1_frac %= 1280; }
            for (u32 k = 0; k < budget; k++) {
                if (pg.held) { gpu_retry(); if (pg.held) break; }   // the GPU keeps the IOP waiting
                u32 ins = 0;
                const u32 p = iop.pc & 0x1FFFFFFF;
                if (p < 0x200000) std::memcpy(&ins, &iram[p], 4);
                const bool idle = ins == (0x08000000u | ((p >> 2) & 0x3FFFFFF)) && !iop.branch && !((istat & imask) && (ictrl & 1) && (iop.sr & 1));
                if (idle) break;   // "j self" idle thread with nothing pending
                if ((ins >> 26) == 2) iop_hook();   // import stubs start with "j"
                if (ps1_mode) ps1_hook();
                iop.step();
                if (stall.sampling && !stall.sd.empty())   // v0 when a libsd call gets back to its caller
                    for (auto& c : stall.sd) if (!c.returned && iop.pc == c.ra) { c.ret = iop.r[2]; c.returned = true; }
            }
            if (timed) prof_iop += (s64)(ticks() - t - clock) * kProfStride;
            timers(64, budget);
            if (timed) t = ticks();
            spu_tick(64);
            if (timed) prof_spu += (s64)(ticks() - t - clock) * kProfStride;
            if (stall.sampling) { stall.ee_pc[ee.pc]++; stall.iop_pc[iop.pc]++; }
        }
        dma_poll();
    }
    frames++;
    stall_check();
}
} // namespace ps2
