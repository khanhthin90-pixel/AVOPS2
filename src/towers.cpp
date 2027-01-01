// Full tower field on the BIOS start-up screen.
//
// The towers of the opening animation are the console's boot history: 21 records of 22 bytes that OSDSYS reads from the
// memory card to 1F0138h (name[16], launch count at 10h, cell mask at 11h, newest cell at 12h, date at 14h). Every
// record owns 6 cells of the 14x9 field, so 21 records cover all 126 cells. Without a history nothing is drawn.
// The records are only read while the opening sets up its towers (OpeningInitTowersFog), so this lends OSDSYS a full
// history for the duration of that one function and puts the previous bytes back when it returns. The BIOS builds and
// draws the towers itself, and the made-up records are gone before anything could save them to a card.
// Record layout and rules: docs/towers-analysis.md of https://github.com/aap/osdbits, checked against BIOS v2.30.
#include "ps2.hpp"
namespace ps2 {
namespace {
constexpr u32 kHistory = 0x1F0138, kRecord = 22, kSlots = 21;

// The function and its only call site, as OSDSYS of BIOS v2.30 (0230AC20080220) has them. Games use the same addresses
// for their own code, so nothing is touched unless all of these words match.
bool is_opening(const std::vector<u8>& ram) {
    static const u32 expect[][2] = {
        {0x216294, 0x0C08750A},              // jal OpeningInitTowersFog
        {System::kTowerEntry, 0x27BDFF60},   // addiu sp,sp,-A0h
        {0x21D444, 0x24060640},              // li a2,640h: the cell flags to clear
        {0x21D44C, 0x3C16001F},              // lui s6,1Fh
        {0x21D454, 0x36D60138},              // ori s6,s6,138h: the history
        {0x21D608, 0x2A020015},              // slti v0,s0,21: 21 records
    };
    for (const auto& e : expect) {
        u32 w; std::memcpy(&w, &ram[e[0]], 4);
        if (w != e[1]) return false;
    }
    return true;
}
} // namespace

void System::tower_hook(u32 pc) {
    u8* const history = &ram[kHistory];
    if (pc == kTowerReturn) {
        if (towers_lent) std::memcpy(history, towers_saved.data(), towers_saved.size());
        towers_lent = false;
        return;
    }
    // An interrupt taken on the first instruction brings us here twice: save the real bytes only once
    if (!full_towers || towers_lent || !is_opening(ram)) return;
    std::memcpy(towers_saved.data(), history, towers_saved.size());
    towers_lent = true;

    // Launch counts of the made-up records: they set the size of each record's newest tower (1..13: growing; from 14 the
    // table starts over), so the field is not flat
    static const u8 counts[kSlots] = {13, 6, 9, 24, 3, 11, 7, 19, 5, 12, 1, 8, 22, 10, 4, 14, 2, 27, 9, 6, 17};
    for (u32 i = 0; i < kSlots; i++) {
        u8* const r = history + i * kRecord;
        if (!r[0]) {   // no title in this slot
            std::memset(r, 0, kRecord);
            std::snprintf((char*)r, 16, "AVOPS2_%02u", i);
            r[0x10] = counts[i];
            r[0x12] = (u8)((i * 5 + 2) % 6);
        }
        r[0x11] = 0x3F;   // all six cells have a tower; a real title keeps its own count and newest cell
    }
    tty += "[EMU] thap khoi dong: dung du 126 o\n";
}
} // namespace ps2
