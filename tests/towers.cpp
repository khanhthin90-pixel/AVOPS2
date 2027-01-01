// The forced tower field of the start-up screen (towers.cpp): what OSDSYS sees and what is left afterwards. No BIOS.
#include "../src/ps2.hpp"
using ps2::u8; using ps2::u32; using ps2::System;
static int failed;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); failed++; } } while (0)

static void put(System& s, u32 at, u32 w) { std::memcpy(&s.ram[at], &w, 4); }
static void sign(System& s) {   // the words that identify OSDSYS v2.30
    put(s, 0x216294, 0x0C08750A); put(s, System::kTowerEntry, 0x27BDFF60); put(s, 0x21D444, 0x24060640);
    put(s, 0x21D44C, 0x3C16001F); put(s, 0x21D454, 0x36D60138); put(s, 0x21D608, 0x2A020015);
}

int main() {
    auto s = std::make_unique<System>();
    u8* const h = &s->ram[0x1F0138];
    constexpr int size = 21 * 22;
    // One real title in slot 3
    std::memcpy(h + 3 * 22, "SLUS_200.02", 12); h[3 * 22 + 0x10] = 7; h[3 * 22 + 0x11] = 0x01; h[3 * 22 + 0x12] = 0;
    h[3 * 22 + 0x14] = 0x61; h[3 * 22 + 0x15] = 0x2E;
    const std::vector<u8> before(h, h + size);
    auto same = [&] { return std::equal(before.begin(), before.end(), h); };

    sign(*s);
    s->tower_hook(System::kTowerEntry);
    CHECK(same());   // off by default
    s->full_towers = true;
    s->tower_hook(System::kTowerEntry);
    for (int i = 0; i < 21; i++) {
        const u8* r = h + i * 22;
        CHECK(r[0] != 0); CHECK(std::memchr(r, 0, 16) != nullptr);
        CHECK(r[0x11] == 0x3F); CHECK(r[0x12] < 6); CHECK(r[0x10] > 0);
    }
    CHECK(!std::memcmp(h + 3 * 22, "SLUS_200.02", 12)); CHECK(h[3 * 22 + 0x10] == 7); CHECK(h[3 * 22 + 0x12] == 0);
    s->tower_hook(System::kTowerEntry);    // again, as after an interrupt on the first instruction
    s->tower_hook(System::kTowerReturn);
    CHECK(same()); CHECK(!s->towers_lent);
    s->tower_hook(System::kTowerReturn);   // a second return changes nothing
    CHECK(same());

    s->full_towers = true;
    put(*s, 0x216294, 0);                  // some game's code at the same address
    s->tower_hook(System::kTowerEntry);
    CHECK(same()); CHECK(!s->towers_lent);

    sign(*s);                              // switched off while lent: still given back
    s->tower_hook(System::kTowerEntry);
    s->full_towers = false;
    s->tower_hook(System::kTowerReturn);
    CHECK(same());

    std::printf(failed ? "towers: %d failed\n" : "towers: ok\n", failed);
    return failed ? 1 : 0;
}
