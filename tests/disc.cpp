// Disc images: synthetic PlayStation discs (no Sony data) laid out as .bin, .cue and .iso
#include "../src/ps2.hpp"
#include <chrono>
#include <initializer_list>
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
using ps2::u8; using ps2::u32;
namespace fs = std::filesystem;
using Bytes = std::vector<u8>;

static fs::path dir;
static std::string put(const char* name, const Bytes& data) {
    std::ofstream((dir / name), std::ios::binary).write((const char*)data.data(), (std::streamsize)data.size());
    return name;
}
static fs::path cue(const std::string& text) {
    const Bytes b(text.begin(), text.end());
    return dir / put("t.cue", b);
}
// A minimal ISO9660 volume, 2048 bytes per sector: descriptor at 16, root directory at 18, files from 19
static Bytes volume(std::initializer_list<std::pair<std::string, std::string>> files, u32 sectors = 32) {
    Bytes v(sectors * 2048, 0);
    auto le = [&](size_t at, u32 x) { std::memcpy(&v[at], &x, 4); };
    std::memcpy(&v[16 * 2048], "\x01" "CD001\x01", 7);
    le(16 * 2048 + 80, sectors); le(16 * 2048 + 158, 18); le(16 * 2048 + 166, 2048);
    size_t entry = 18 * 2048;
    u32 lbn = 19;
    for (auto& f : files) {
        const std::string name = f.first + ";1";
        const size_t length = (33 + name.size() + 1) & ~size_t(1);
        v[entry] = (u8)length; v[entry + 32] = (u8)name.size();
        std::memcpy(&v[entry + 33], name.data(), name.size());
        le(entry + 2, lbn); le(entry + 10, (u32)f.second.size());
        std::memcpy(&v[lbn * 2048], f.second.data(), f.second.size());
        lbn += (u32)(f.second.size() + 2047) / 2048;
        entry += length;
    }
    return v;
}
static u8 bcd(u32 v) { return (u8)(v / 10 * 16 + v % 10); }
// The same volume as whole 2352-byte sectors (mode 1 or XA mode 2 form 1), as a PS1 dump stores them
static Bytes raw(const Bytes& cooked, int mode = 2) {
    const u32 n = (u32)cooked.size() / 2048;
    Bytes out(n * 2352, 0);
    for (u32 k = 0; k < n; k++) {
        u8* s = &out[k * 2352];
        std::memset(s + 1, 0xFF, 10);
        const u32 at = k + 150;
        s[12] = bcd(at / 4500); s[13] = bcd(at / 75 % 60); s[14] = bcd(at % 75); s[15] = (u8)mode;
        if (mode == 2) s[18] = s[22] = 0x08;
        std::memcpy(s + (mode == 2 ? 24 : 16), &cooked[k * 2048], 2048);
        std::memset(s + 2072, 0x5A, 280);   // stands in for EDC/ECC: a raw read must return it untouched
    }
    return out;
}
static Bytes audio(u32 sectors, u8 value) { return Bytes(sectors * 2352, value); }
static Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

int main() {
    dir = fs::temp_directory_path() / ("avops2_disc_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
    const std::string ps1_cnf = "BOOT = cdrom:\\SLUS_000.00;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801fff00\r\n";
    const Bytes ps1 = volume({{"SYSTEM.CNF", ps1_cnf}, {"SLUS_000.00", "PS-X EXE"}});
    const Bytes ps1_raw = raw(ps1);
    const Bytes ps2_cooked = volume({{"SYSTEM.CNF", "BOOT2 = cdrom0:\\SLUS_200.00;1\r\nVER = 1.00\r\n"}});
    std::string error;
    ps2::Disc d;
    u8 sec[2352], user[2048];
    auto pvd_ok = [&] { return d.read(16, user) && !std::memcmp(user + 1, "CD001", 5); };
    auto raw_is = [&](u32 lbn, const Bytes& image, u32 at) { return d.read_raw(lbn, sec) && !std::memcmp(sec, &image[at * 2352], 2352); };
    auto all = [&](u8 v) { for (u8 b : sec) if (b != v) return false; return true; };

    put("data.bin", ps1_raw);
    CHECK(d.load(dir / "data.bin", error));
    CHECK(d.type == 0x10 && d.ps1() && d.boot == "cdrom:\\SLUS_000.00;1" && d.sectors == 32 && d.tracks.size() == 1);
    CHECK(pvd_ok() && raw_is(16, ps1_raw, 16) && raw_is(31, ps1_raw, 31));
    CHECK(!d.read(32, user) && !d.read_raw(32, sec));
    std::vector<u8> file;
    CHECK(d.find("SLUS_000.00", file, 100) && std::string(file.begin(), file.end()) == "PS-X EXE");

    // one data track through a cue sheet, with a byte order mark and the usual extra lines
    CHECK(d.load(cue("\xEF\xBB\xBF" "REM x\r\nFILE \"data.bin\" BINARY\r\n  TRACK 01 MODE2/2352\r\n    FLAGS DCP\r\n    INDEX 01 00:00:00\r\n"), error));
    CHECK(d.type == 0x10 && d.sectors == 32 && pvd_ok() && raw_is(16, ps1_raw, 16));
    // a mislabelled single track is still recognised by its contents
    put("cooked.bin", ps1);
    CHECK(d.load(cue("FILE cooked.bin BINARY\n TRACK 01 MODE2/2352\n  INDEX 01 00:00:00\n"), error) && d.sectors == 32 && pvd_ok());
    CHECK(d.load(cue("FILE \"data.bin\" BINARY\n"), error) && d.sectors == 32);
    // the dump holds the first track's two-second pregap: LBA 0 is still INDEX 01
    put("lead.bin", Bytes(150 * 2352, 0) + ps1_raw);
    CHECK(d.load(cue("FILE \"lead.bin\" BINARY\n TRACK 01 MODE2/2352\n  INDEX 00 00:00:00\n  INDEX 01 00:02:00\n"), error));
    CHECK(d.sectors == 32 && pvd_ok() && raw_is(16, ps1_raw, 16));

    // mixed mode, one file: 32 data sectors, 2 s pregap + 100 audio, pregap of 10 + 50 audio
    const Bytes mixed = ps1_raw + audio(150, 0x00) + audio(100, 0x11) + audio(10, 0x22) + audio(50, 0x33);
    put("mixed.bin", mixed);
    CHECK(d.load(cue("FILE \"mixed.bin\" BINARY\n TRACK 01 MODE2/2352\n  INDEX 01 00:00:00\n"
                     " TRACK 02 AUDIO\n  INDEX 00 00:00:32\n  INDEX 01 00:02:32\n"
                     " TRACK 03 AUDIO\n  INDEX 00 00:03:57\n  INDEX 01 00:03:67\n"), error));
    CHECK(d.type == 0x11 && d.ps1() && d.sectors == 342 && d.tracks.size() == 3);
    CHECK(d.tracks[1].audio && d.tracks[1].pregap == 32 && d.tracks[1].start == 182);
    CHECK(d.tracks[2].pregap == 282 && d.tracks[2].start == 292);
    CHECK(d.read_raw(182, sec) && all(0x11));
    CHECK(d.read_raw(282, sec) && all(0x22));
    CHECK(d.read_raw(341, sec) && all(0x33));
    CHECK(pvd_ok() && !d.read(182, user) && !d.read_raw(342, sec));

    // one file per track, as redump lays them out, plus PREGAP and POSTGAP that are in no file
    put("t2.bin", audio(150, 0x00) + audio(60, 0x44));
    put("t3.bin", audio(40, 0x55));
    CHECK(d.load(cue("FILE \"data.bin\" BINARY\n TRACK 01 MODE2/2352\n  INDEX 01 00:00:00\n  POSTGAP 00:00:05\n"
                     "FILE \"t2.bin\" BINARY\n TRACK 02 AUDIO\n  INDEX 00 00:00:00\n  INDEX 01 00:02:00\n"
                     "FILE \"t3.bin\" BINARY\n TRACK 03 AUDIO\n  PREGAP 00:02:00\n  INDEX 01 00:00:00\n"), error));
    CHECK(d.sectors == 32 + 5 + 210 + 150 + 40);
    CHECK(d.tracks[1].pregap == 37 && d.tracks[1].start == 187);
    CHECK(d.tracks[2].pregap == 247 && d.tracks[2].start == 397);
    CHECK(d.read_raw(34, sec) && sec[15] == 2 && d.read(34, user) && user[0] == 0);   // data gap
    CHECK(d.read_raw(187, sec) && all(0x44));
    CHECK(d.read_raw(396, sec) && all(0x00));
    CHECK(d.read_raw(397, sec) && all(0x55));

    // tracks of different sector sizes in one file
    put("sizes.bin", ps1 + audio(4, 0x66));
    CHECK(d.load(cue("FILE \"sizes.bin\" BINARY\n TRACK 01 MODE1/2048\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  INDEX 01 00:00:32\n"), error));
    CHECK(d.sectors == 36 && pvd_ok() && d.read_raw(32, sec) && all(0x66));

    Bytes x;   // MODE2/2336: everything after sync and header
    for (size_t k = 0; k < ps1_raw.size(); k += 2352) x.insert(x.end(), &ps1_raw[k + 16], &ps1_raw[k] + 2352);
    put("x.bin", x);
    CHECK(d.load(cue("FILE \"x.bin\" BINARY\n TRACK 01 MODE2/2336\n  INDEX 01 00:00:00\n"), error));
    CHECK(d.sectors == 32 && pvd_ok() && raw_is(16, ps1_raw, 16));

    // .iso: header and subheader are rebuilt around the 2048 bytes it holds
    put("ps1.iso", ps1);
    CHECK(d.load(dir / "ps1.iso", error) && d.type == 0x10 && pvd_ok());
    CHECK(d.read_raw(16, sec) && !std::memcmp(sec, &ps1_raw[16 * 2352], 24) && !std::memcmp(sec + 24, &ps1[16 * 2048], 2048));

    put("psx.bin", raw(volume({{"PSX.EXE", "PS-X EXE"}})));
    CHECK(d.load(dir / "psx.bin", error) && d.type == 0x10 && d.boot == "cdrom:\\PSX.EXE;1");

    // PlayStation 2 discs are recognised as before
    put("ps2.iso", ps2_cooked);
    CHECK(d.load(dir / "ps2.iso", error) && d.type == 0x12 && !d.ps1() && d.boot == "cdrom0:\\SLUS_200.00;1");
    put("ps2m1.bin", raw(ps2_cooked, 1));
    CHECK(d.load(dir / "ps2m1.bin", error) && d.type == 0x12 && pvd_ok());

    auto rejects = [&](const std::string& text) { error.clear(); return !d.load(cue(text), error) && !error.empty() && !d.type && !d.sectors; };
    const std::string f = "FILE \"data.bin\" BINARY\n", t = " TRACK 01 MODE2/2352\n", i = "  INDEX 01 00:00:00\n";
    CHECK(rejects(""));
    CHECK(rejects("FILE \"nope.bin\" BINARY\n" + t + i));
    CHECK(rejects(t + f + i));
    CHECK(rejects(f + i));
    CHECK(rejects(f + t));
    CHECK(rejects(f + t + "  INDEX 01 00:99:00\n"));
    CHECK(rejects(f + t + "  INDEX 01 -1:00:00\n"));
    CHECK(rejects(f + t + "  INDEX 01 99:00:00\n"));
    CHECK(rejects(f + t + "  INDEX 00 00:00:09\n  INDEX 01 00:00:05\n" + " TRACK 02 AUDIO\n  INDEX 01 00:00:01\n"));
    CHECK(rejects(f + " TRACK 01 CDG\n" + i));
    CHECK(rejects(f + t + i + t + i));
    CHECK(rejects("FILE \"data.wav\" WAVE\n" + t + i));
    put("zero.bin", Bytes(40 * 2048, 0));
    CHECK(!d.load(dir / "zero.bin", error) && !d.type);
    put("empty.bin", {});
    CHECK(!d.load(dir / "empty.bin", error));
    put("nokey.iso", volume({{"SYSTEM.CNF", "VER = 1.00\r\n"}}));
    CHECK(!d.load(dir / "nokey.iso", error) && error.find("BOOT") != std::string::npos);

    {   // a PS1 disc goes in the drive, with a warning about how far it gets
        auto sys = std::make_unique<ps2::System>();
        error.clear();
        CHECK(sys->insert_disc(dir / "ps2.iso", error) && sys->cd.disc.type == 0x12 && error.empty());
        CHECK(sys->insert_disc(dir / "data.bin", error) && sys->cd.disc.type == 0x10);
        CHECK(error.find("PS1") != std::string::npos);
    }
    {   // what a full boot asks the drive for: the settings memory and the disc key
        auto sys = std::make_unique<ps2::System>();
        CHECK(!sys->fast_boot);
        auto scmd = [&](u8 command, std::initializer_list<u8> params) {
            for (u8 p : params) sys->iop_write(0x1F402017, p, 1);
            sys->iop_write(0x1F402016, command, 1);
            Bytes out;
            while (!(sys->iop_read(0x1F402017, 1) & 0x40)) out.push_back((u8)sys->iop_read(0x1F402018, 1));
            return out;
        };
        scmd(0x40, {0, 1, 2});
        scmd(0x41, {});
        Bytes block = scmd(0x41, {});
        CHECK(block.size() == 16 && block[1] == 0x21 && (block[2] & 0x80));   // English, setup done
        u8 sum = 0;
        for (int k = 0; k < 15; k++) sum = (u8)(sum + block[k]);
        CHECK(block[15] == sum);
        scmd(0x43, {});
        scmd(0x40, {1, 1, 2});   // write, then read back after a reset
        scmd(0x42, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
        scmd(0x43, {});
        sys->reset();
        scmd(0x40, {0, 1, 2});
        block = scmd(0x41, {});
        CHECK(block.size() == 16 && block[0] == 1 && block[15] == 16);
        scmd(0x43, {});
        CHECK(scmd(0x41, {}) == Bytes(16, 0));   // nothing is open

        sys->cd.disc.boot = "cdrom0:\\SLUS_200.02;1";
        for (u8 p : {0, 0, 0, 0x4B, 0, 0, 0}) sys->iop_write(0x1F402005, p, 1);
        sys->iop_write(0x1F402004, 0x0C, 1);
        CHECK(sys->iop_read(0x1F402038, 1) == 0x05);
        CHECK(sys->iop_read(0x1F402020, 1) == 0x93 && sys->iop_read(0x1F402024, 1) == 0x15);
    }
    d.eject();
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("%s\n", fails ? "disc: FAILED" : "disc: ok");
    return fails ? 1 : 0;
}
