// CDVD drive: disc images, ISO9660 lookup, N/S commands and IOP DMA channel 3. Reference: ps2tek "CDVD".
#include "ps2.hpp"
#include <cctype>
namespace ps2 {

bool Disc::load(const std::filesystem::path& path, std::string& error) {
    namespace fs = std::filesystem;
    eject();
    fs::path p = path;
    auto lower = [](std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; };
    if (lower(p.extension().string()) == ".cue") {   // single-track images: follow the first FILE line
        std::ifstream cue(p);
        std::string line;
        bool found = false;
        while (!found && std::getline(cue, line)) {
            const size_t a = line.find('"'), b = line.rfind('"');
            if (a != std::string::npos && b > a) { p = p.parent_path() / fs::u8path(line.substr(a + 1, b - a - 1)); found = true; }
        }
        if (!found) { error = "The .cue file has no FILE line"; return false; }
    }
    std::error_code ec;
    const u64 size = fs::file_size(p, ec);
    file = std::make_shared<std::ifstream>(p, std::ios::binary);
    if (ec || !*file) { eject(); error = "Cannot open the file"; return false; }
    u8 head[16]{};
    file->read((char*)head, 16);
    static const u8 sync[12] = {0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0};
    const bool raw = !std::memcmp(head, sync, 12);
    sector_size = raw ? 2352 : 2048;
    data_offset = raw ? (head[15] == 2 ? 24 : 16) : 0;
    sectors = (u32)(size / sector_size);
    // Dual-layer image: layer 1 starts where layer 0's volume ends, with its volume descriptor there.
    // cdvdman subtracts 16 from layer 1 sector numbers itself, so layer1_start + 16 reaches that descriptor.
    u8 pvd[2048];
    if (read(16, pvd) && !std::memcmp(pvd, "\x01" "CD001", 6)) {
        u32 volume;
        std::memcpy(&volume, pvd + 80, 4);
        if (volume > 16 && volume < sectors && read(volume, pvd) && !std::memcmp(pvd, "\x01" "CD001", 6)) layer1 = volume;
    }
    std::vector<u8> cnf;
    if (!find("SYSTEM.CNF", cnf, 4096)) { eject(); error = "Not a PlayStation disc (no SYSTEM.CNF)"; return false; }
    const std::string text(cnf.begin(), cnf.end());
    const size_t key = text.find("BOOT2");
    if (key == std::string::npos) { eject(); error = "This is a PS1 disc, which is not supported"; return false; }
    size_t a = text.find('=', key);
    if (a == std::string::npos) { eject(); error = "SYSTEM.CNF hong"; return false; }
    a = text.find_first_not_of(" \t", a + 1);
    const size_t b = text.find_first_of("\r\n \t", a);
    boot = text.substr(a, b == std::string::npos ? std::string::npos : b - a);
    type = (u64)sectors * 2048 > 700ull << 20 ? 0x14 : 0x12;   // DVD or CD
    return true;
}

bool Disc::read(u32 lbn, u8* out) {
    std::memset(out, 0, 2048);
    if (!file || lbn >= sectors) return false;
    file->clear();
    file->seekg((std::streamoff)((u64)lbn * sector_size + data_offset));
    file->read((char*)out, 2048);
    return file->gcount() == 2048;
}

// Looks up a file in the root directory
bool Disc::find(const std::string& name, std::vector<u8>& out, size_t limit) {
    u8 pvd[2048], dir[2048];
    if (!read(16, pvd) || std::memcmp(pvd + 1, "CD001", 5)) return false;
    auto le32 = [](const u8* p) { u32 v; std::memcpy(&v, p, 4); return v; };
    const u32 root = le32(pvd + 158), length = le32(pvd + 166);
    for (u32 s = 0; s < (length + 2047) / 2048 && s < 64; s++) {
        if (!read(root + s, dir)) return false;
        for (u32 p = 0; p + 34 < 2048 && dir[p]; p += dir[p]) {
            const u32 n = dir[p + 32];
            if (p + 33 + n > 2048) break;
            std::string entry((const char*)dir + p + 33, n);
            entry = entry.substr(0, entry.find(';'));
            for (auto& c : entry) c = (char)std::toupper((unsigned char)c);
            if (entry != name) continue;
            const u32 lbn = le32(dir + p + 2);
            const size_t size = std::min<size_t>(le32(dir + p + 10), limit);
            out.resize(size);
            u8 sec[2048];
            for (size_t at = 0; at < size; at += 2048) {
                if (!read(lbn + (u32)(at / 2048), sec)) return false;
                std::memcpy(&out[at], sec, std::min<size_t>(2048, size - at));
            }
            return true;
        }
    }
    return false;
}

u8 System::cd_read(u32 reg) {
    const bool disc = cd.disc.type != 0;
    switch (reg) {
    case 0x04: return cd.ncmd;
    case 0x05: return cd.busy ? 0x8E : 0x4E;   // bit 6 ready, bit 7 busy
    case 0x06: return cd.error;
    case 0x08: return cd_istat;
    case 0x0A: return cd.status;
    case 0x0B: return cd.sticky;
    case 0x0F: return disc ? cd.disc.type : 0;
    case 0x13: return 4;
    case 0x16: return cd_scmd;
    case 0x17: return cd_sres.empty() ? 0x40 : 0;
    case 0x18: { if (cd_sres.empty()) return 0; const u8 r = cd_sres.front(); cd_sres.pop_front(); return r; }
    default: return 0;
    }
}

void System::cd_write(u32 reg, u8 v) {
    switch (reg) {
    case 0x04: cd_command(v); break;
    case 0x05: if (cd.params.size() < 32) cd.params.push_back(v); break;
    case 0x07: cd.busy = false; cd.left = 0; cd.block.clear(); cd_finish(); break;   // BREAK
    case 0x08: cd_istat &= ~v; break;
    case 0x16: cd_s_command(v); break;
    case 0x17: if (cd.sparams.size() < 32) cd.sparams.push_back(v); break;
    }
}

void System::cd_command(u8 c) {
    auto word = [&](size_t at) { u32 v = 0; for (size_t k = 0; k < 4 && at + k < cd.params.size(); k++) v |= (u32)cd.params[at + k] << (8 * k); return v; };
    cd.ncmd = c; cd.error = 0; cd.busy = true; cd.left = 0; cd.block.clear();
    cd.delay = 4000;
    const bool disc = cd.disc.type != 0;
    switch (c) {
    case 0x02: cd.status = disc ? 0x0A : 0; break;
    case 0x03: cd.status = 0; break;
    case 0x04: cd.status = disc ? 0x0A : 0; break;
    case 0x05: cd.lbn = word(0); cd.status = disc ? 0x0A : 0; cd.delay = 20000; break;
    case 0x06: case 0x08:
        cd.lbn = word(0); cd.left = word(4);
        cd.blk = c == 0x08 ? 2064 : 2048;
        if (c == 0x06 && cd.params.size() > 10) cd.blk = cd.params[10] == 1 ? 2328 : cd.params[10] == 2 ? 2340 : 2048;
        if (!disc || cd.lbn >= cd.disc.sectors) { cd.error = 0x14; cd.left = 0; } else cd.status = 0x06;
        cd.delay = 20000;
        break;
    case 0x09: cd.left = 1; cd.blk = 2064; cd.delay = 20000; break;
    }
    cd_sticky_update();
    cd.params.clear();
}

void System::cd_s_command(u8 c) {
    cd_scmd = c;
    size_t n = 1;
    if (c == 0x41) n = 16; else if (c == 0x36) n = 15; else if (c == 0x22) n = 10;
    cd_sres.assign(n, 0);
    if (c == 0x03) cd_sres = {0x03, 0x06, 0x02, 0x00};           // MECHACON version
    if (c == 0x05) cd.sticky = cd.status;                        // acknowledge tray / status changes
    if (c == 0x08) cd_sres = {0, 0, 0, 0x12, 0, 0x23, 0x12, 0x26};   // RTC in BCD: 2026-12-23 12:00
    if (c == 0x15) cd_sres = {5};
    if (c == 0x1A) cd_sres = {1};
    cd.sparams.clear();
}

void System::cd_finish() {
    cd.busy = false;
    if (cd.status == 0x06) cd.status = 0x0A;
    cd_istat |= (cd.ncmd == 0x06 || cd.ncmd == 0x08 || cd.ncmd == 0x09) ? 3 : 2;
    cd_sticky_update();
    iop_irq(2);
}

// Moves prepared sectors to IOP memory; the DMA block count shrinks as the hardware's does
void System::cd_dma() {
    IDma& d = idma[3];
    while (!cd.block.empty() && (d.chcr & 0x01000000)) {
        const u32 unit = (d.bcr & 0xFFFF) * 4, count = d.bcr >> 16, room = unit * (count ? count : 1);
        const u32 take = std::min<u32>(room, (u32)cd.block.size());
        for (u32 k = 0; k < take; k++) iram[(d.madr + k) & 0x1FFFFF] = cd.block[k];
        d.madr += take;
        cd.block.erase(cd.block.begin(), cd.block.begin() + take);
        const u32 left = unit ? (room - take) / unit : 0;
        d.bcr = (d.bcr & 0xFFFF) | (left << 16);
        if (!left) iop_dma_done(3);
    }
    if (cd.block.empty() && cd.busy && !cd.left && cd.ncmd >= 0x06 && cd.ncmd <= 0x09 && cd.delay <= 0) cd_finish();
}

void System::cd_tick(s32 iop_cycles) {
    if (!cd.busy || !cd.block.empty()) return;   // waiting for DMA
    cd.delay -= iop_cycles;
    if (cd.delay > 0) return;
    if (!cd.left) { cd_finish(); return; }
    u8 sec[2048]{};
    if (cd.ncmd == 0x09) {   // minimal DVD table of contents
        cd.block.assign(2064, 0);
        const u8 head[6] = {0x04, 0x02, 0xF2, 0x00, 0x86, 0x72};
        std::copy_n(head, 6, cd.block.begin());
        if (cd.disc.layer1) {   // parallel-track dual layer: bytes 20-23 = last physical sector of layer 0
            const u8 dual[24] = {0x24, 0x02, 0xF2, 0x00, 0x41, 0x95, 0, 0, 0, 0, 0, 0, 0x01, 0x02, 0x21, 0x10, 0x00, 0x03, 0x00, 0x00};
            std::copy_n(dual, 20, cd.block.begin());
            const u32 end = cd.disc.layer1 + 0x30000 - 1;
            for (int k = 0; k < 4; k++) cd.block[20 + k] = (u8)(end >> (24 - 8 * k));
        }
    } else {
        if (!cd.disc.read(cd.lbn, sec)) { cd.error = 0x14; cd.left = 0; cd_finish(); return; }
        cd.block.assign(cd.blk, 0);
        if (cd.blk == 2064) {   // DVD sector: id, sector number + 0x30000 (big endian), data
            const bool second = cd.disc.layer1 && cd.lbn >= cd.disc.layer1;
            const u32 id = cd.lbn - (second ? cd.disc.layer1 : 0) + 0x30000;
            cd.block[0] = second ? 0x21 : 0x20; cd.block[1] = (u8)(id >> 16); cd.block[2] = (u8)(id >> 8); cd.block[3] = (u8)id;
            std::memcpy(&cd.block[12], sec, 2048);
        } else std::memcpy(&cd.block[cd.blk == 2340 ? 12 : 0], sec, 2048);
        cd.sectors_read++;
    }
    cd.lbn++; cd.left--;
    cd.delay = 2000;   // much faster than a real drive
    cd_dma();
}

void System::cd_sticky_update() { cd.sticky |= cd.status; }

bool System::insert_disc(const std::filesystem::path& p, std::string& error) {
    const bool ok = cd.disc.load(p, error);
    reset();
    return ok;
}

void System::eject_disc() { cd.disc.eject(); reset(); }

// Fast boot: when EELOAD starts, make it load the disc's program instead of the system menu
void System::patch_boot() {
    boot_patched = true;
    if (!fast_boot || !cd.disc.type) return;
    static const char key[] = "rom0:OSDSYS";
    const std::string& path = cd.disc.boot;
    int hits = 0;
    for (u32 a = 0x82000; a < 0x92000; a += 8) {
        if (std::memcmp(&ram[a], key, sizeof key)) continue;
        if (path.size() < 60) { std::memcpy(&ram[a], path.c_str(), path.size() + 1); hits++; }
    }
    tty += "[EMU] fast boot: " + path + (hits ? "\n" : " (EELOAD khong tim thay)\n");
}
} // namespace ps2
