// CDVD drive: N/S commands and IOP DMA channel 3 (disc images are in disc.cpp). Reference: ps2tek "CDVD".
#include "ps2.hpp"
namespace ps2 {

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
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: return cd.key[reg - 0x20];
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: return cd.key[reg - 0x23];
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: return cd.key[reg - 0x26];
    case 0x38: return cd.key[15];   // which parts of the key are valid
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
    case 0x0C: cd_read_key(word(3)); break;
    }
    cd_sticky_update();
    cd.params.clear();
}

// A console asks for language, clock and screen settings once and keeps them in its settings memory. Start from a
// console where that is already done, so that a full boot goes on to the disc instead of waiting at the setup screens.
void System::nvram_defaults() {
    if (nvram_ready) return;
    nvram_ready = true;
    nvram.fill(0);
    const std::string v = romver();   // "0230AC20080220": version, region, type, date
    const char region = v.size() > 4 ? v[4] : 'A';
    u8 b[16]{};
    b[0] = 0x30; b[1] = 0x21;                               // English
    if (region == 'J') b[0] = b[1] = 0x20;                  // Japanese
    if (region == 'C') b[1] = 0x2B;                         // simplified Chinese
    b[2] = 0x80;                                            // first-time setup done
    b[5] = 0x70;
    for (int k = 0; k < 15; k++) b[15] = (u8)(b[15] + b[k]);   // checksum
    std::copy_n(b, 16, nvram.begin() + nvram_area(1) + 16);
}

// Byte offset of configuration area 0, 1 or 2; BIOS 1.70 moved the first two
u32 System::nvram_area(u8 area) const {
    const std::string v = romver();
    const bool newer = v.size() >= 4 && v.compare(0, 4, "0170") >= 0;
    if (area == 0) return newer ? 0x270 : 0x280;
    if (area == 1) return newer ? 0x2B0 : 0x300;
    return 0x200;
}

// The disc key, which the BIOS asks for before starting a PlayStation 2 disc. A pressed disc carries it in an area that
// images do not keep, but it follows from the serial number that names the boot program (for example SLUS_200.02).
void System::cd_read_key(u32 arg) {
    std::fill(std::begin(cd.key), std::end(cd.key), (u8)0);
    std::string name = cd.disc.boot.substr(cd.disc.boot.find_last_of("\\/:") + 1);
    name = name.substr(0, name.find(';'));
    u32 letters = 0, numbers = 0;
    if (name.size() >= 5) {
        for (int k = 0; k < 4; k++) letters |= (u32)(name[k] & 0x7F) << (21 - 7 * k);
        for (size_t k = 5; k < name.size(); k++) if (name[k] >= '0' && name[k] <= '9') numbers = numbers * 10 + (name[k] - '0');
    }
    const u32 low = ((numbers & 0x1FC00) >> 10) | ((letters & 0x01FFFFFF) << 7);
    for (int k = 0; k < 4; k++) cd.key[k] = (u8)(low >> (8 * k));
    cd.key[4] = (u8)(((numbers & 0x1F) << 3) | ((letters & 0x0E000000) >> 25));
    cd.key[15] = 0x01;
    if (arg == 75) { cd.key[14] = (u8)(((numbers & 0x3E0) >> 2) | 0x04); cd.key[15] = 0x05; }
    if (arg == 4246) { const u8 fixed[5] = {0x07, 0xF7, 0xF2, 0x01, 0x00}; std::copy_n(fixed, 5, cd.key); }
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
    auto param = [&](size_t k) -> u8 { return k < cd.sparams.size() ? cd.sparams[k] : 0; };
    if (c == 0x40) { cd.cfg_write = param(0); cd.cfg_area = param(1); cd.cfg_blocks = param(2); cd.cfg_at = 0; }   // open configuration
    if (c == 0x41 || c == 0x42) {   // read or write the next 16-byte block
        const u8 limit = cd.cfg_area == 0 ? 4 : cd.cfg_area == 1 ? 2 : 7;
        if (cd.cfg_at < cd.cfg_blocks && cd.cfg_at < limit && (cd.cfg_write != 0) == (c == 0x42)) {
            nvram_defaults();
            const u32 at = nvram_area(cd.cfg_area) + 16u * cd.cfg_at++;
            for (u32 k = 0; k < 16; k++) {
                if (c == 0x41) cd_sres[k] = nvram[at + k];
                else nvram[at + k] = param(k);
            }
        }
    }
    if (c == 0x43) cd.cfg_write = cd.cfg_area = cd.cfg_blocks = cd.cfg_at = 0;   // close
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
    if (ok && cd.disc.ps1())   // success with a warning the front end shows
        error = "Dia PS1 moi o giai doan thu nghiem: BIOS PS1 khoi dong duoc, nhung chua co o dia kieu PS1 nen game chua chay.";
    reset();
    return ok;
}

void System::eject_disc() { cd.disc.eject(); reset(); }

// Fast boot (optional): when EELOAD starts, make it load the disc's program instead of the system menu
void System::patch_boot() {
    boot_patched = true;
    if (!fast_boot || !cd.disc.type) return;
    static const char key[] = "rom0:OSDSYS";
    const std::string path = cd.disc.ps1() ? "rom0:PS1DRV" : cd.disc.boot;
    int hits = 0;
    for (u32 a = 0x82000; a < 0x92000; a += 8) {
        if (std::memcmp(&ram[a], key, sizeof key)) continue;
        if (path.size() < 60) { std::memcpy(&ram[a], path.c_str(), path.size() + 1); hits++; }
    }
    tty += "[EMU] fast boot: " + path + (hits ? "\n" : " (EELOAD khong tim thay)\n");
}
} // namespace ps2
