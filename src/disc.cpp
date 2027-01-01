// Disc images (.iso, raw .bin, .cue with any number of files and tracks), raw and cooked sector reads,
// ISO9660 root lookup and recognition of PlayStation / PlayStation 2 discs.
#include "ps2.hpp"
#include <cctype>
#include <sstream>
namespace ps2 {
namespace {
namespace fs = std::filesystem;

struct CueTrack { u32 number{}; bool audio{}; u16 size{}; s64 index0{-1}, index1{-1}; u32 pregap{}, postgap{}; };
struct CueFile { fs::path path; std::vector<CueTrack> tracks; };

const u8 SYNC[12] = {0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0};

std::string upper(std::string s) { for (auto& c : s) c = (char)std::toupper((unsigned char)c); return s; }
std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
u8 bcd(u32 v) { return (u8)((v / 10) << 4 | (v % 10)); }

bool parse_msf(const std::string& text, u32& frames) {
    unsigned m = 0, s = 0, f = 0; char tail = 0;
    if (std::sscanf(text.c_str(), "%3u:%2u:%2u%c", &m, &s, &f, &tail) != 3 || s >= 60 || f >= 75) return false;
    frames = (m * 60 + s) * 75 + f;
    return true;
}

bool parse_cue(const fs::path& cue_path, std::vector<CueFile>& files, std::string& error) {
    std::ifstream in(cue_path, std::ios::binary);
    if (!in) { error = "Khong mo duoc file"; return false; }
    std::string text(64 * 1024, '\0');   // real cue sheets are a few hundred bytes
    in.read(&text[0], (std::streamsize)text.size());
    text.resize((size_t)in.gcount());
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    std::istringstream lines(text);
    std::string line;
    u32 last_track = 0;
    while (std::getline(lines, line)) {
        line = trim(line);
        const size_t space = line.find_first_of(" \t");
        if (space == std::string::npos) continue;
        const std::string key = upper(line.substr(0, space)), rest = trim(line.substr(space));
        if (key == "FILE") {
            std::string name, kind;
            const size_t a = rest.find('"'), b = rest.rfind('"');
            if (a != std::string::npos && b > a) { name = rest.substr(a + 1, b - a - 1); kind = trim(rest.substr(b + 1)); }
            else {
                const size_t c = rest.find_last_of(" \t");
                if (c != std::string::npos) { name = trim(rest.substr(0, c)); kind = trim(rest.substr(c)); }
            }
            if (name.empty()) { error = "File .cue hong: dong FILE"; return false; }
            if (!kind.empty() && upper(kind) != "BINARY") { error = "File .cue dung dinh dang " + kind + ", chi ho tro BINARY"; return false; }
            files.push_back({cue_path.parent_path() / fs::u8path(name), {}});
            continue;
        }
        if (key != "TRACK" && key != "INDEX" && key != "PREGAP" && key != "POSTGAP") continue;   // REM, TITLE, FLAGS...
        if (files.empty()) { error = "File .cue hong: " + key + " dung truoc FILE"; return false; }
        std::istringstream args(rest);
        std::string first, second;
        args >> first >> second;
        if (key == "TRACK") {
            CueTrack t;
            t.number = (u32)std::strtoul(first.c_str(), nullptr, 10);
            const std::string mode = upper(second);
            if (mode == "AUDIO") { t.audio = true; t.size = 2352; }
            else if (mode == "MODE1/2352" || mode == "MODE2/2352") t.size = 2352;
            else if (mode == "MODE2/2336") t.size = 2336;
            else if (mode == "MODE1/2048") t.size = 2048;
            else { error = "File .cue co kieu track chua ho tro: " + second; return false; }
            if (t.number <= last_track || t.number > 99) { error = "File .cue hong: so track"; return false; }
            last_track = t.number;
            files.back().tracks.push_back(t);
            continue;
        }
        if (files.back().tracks.empty()) { error = "File .cue hong: " + key + " dung truoc TRACK"; return false; }
        CueTrack& t = files.back().tracks.back();
        u32 frames = 0;
        if (!parse_msf(key == "INDEX" ? second : first, frames)) { error = "File .cue hong: thoi gian " + key; return false; }
        if (key == "PREGAP") t.pregap = frames;
        else if (key == "POSTGAP") t.postgap = frames;
        else if (std::strtoul(first.c_str(), nullptr, 10) == 0) t.index0 = frames;
        else if (std::strtoul(first.c_str(), nullptr, 10) == 1) t.index1 = frames;
    }
    if (files.empty()) { error = "File .cue khong co dong FILE"; return false; }
    return true;
}
} // namespace

bool Disc::mount(const fs::path& path, std::string& error) {
    eject();
    std::vector<CueFile> files;
    std::string ext = upper(path.extension().string());
    if (ext == ".CUE") {
        if (!parse_cue(path, files, error)) return false;
    } else files.push_back({path, {}});
    // A lone data track (or a bare image) says little about its layout; the sync pattern is more reliable
    const bool lone = files.size() == 1 && (files[0].tracks.empty() || (files[0].tracks.size() == 1 && !files[0].tracks[0].audio));
    u32 cursor = 0;   // next free LBA; LBA 0 is INDEX 01 of the first track
    auto fail = [&](const std::string& why) { eject(); error = why; return false; };
    auto add = [&](u32 count, std::shared_ptr<std::ifstream> file, u64 offset, u16 size, bool audio) {
        if (!count) return;
        spans.push_back({cursor, count, std::move(file), offset, size, audio});
        cursor += count;
    };
    for (CueFile& f : files) {
        std::error_code ec;
        const u64 bytes = fs::file_size(f.path, ec);
        auto stream = std::make_shared<std::ifstream>(f.path, std::ios::binary);
        if (ec || !*stream) return fail("Khong mo duoc file");
        if (bytes / 2048 > 0x1000000) return fail("File dia qua lon");
        if (lone) {
            u8 head[12]{};
            if (!f.tracks.empty() && f.tracks[0].index1 > 0) stream->seekg((std::streamoff)(f.tracks[0].index1 * 2352));   // where LBA 0 is
            stream->read((char*)head, 12);
            stream->clear();
            const bool sync = !std::memcmp(head, SYNC, 12);
            if (f.tracks.empty()) { CueTrack t; t.number = 1; t.index1 = 0; t.size = sync ? 2352 : 2048; f.tracks.push_back(t); }
            else if (sync) f.tracks[0].size = 2352;
            else if (f.tracks[0].size == 2352) f.tracks[0].size = 2048;
        }
        if (f.tracks.empty()) return fail("File .cue hong: FILE khong co TRACK");
        u64 offset = 0;          // byte position of `frame` in this file
        s64 frame = 0;
        u16 size = f.tracks[0].size;
        for (size_t k = 0; k < f.tracks.size(); k++) {
            const CueTrack& t = f.tracks[k];
            if (t.index1 < 0) return fail("File .cue hong: thieu INDEX 01");
            // the first track of a file owns everything from the start of that file
            const s64 first = k == 0 ? 0 : t.index0 >= 0 ? t.index0 : t.index1;
            if (first < frame || t.index1 < first) return fail("File .cue hong: thu tu INDEX");
            offset += (u64)(first - frame) * size;
            frame = first;
            size = t.size;
            if (offset > bytes) return fail("File .cue tro ra ngoai file du lieu");
            s64 end;
            if (k + 1 < f.tracks.size()) {
                const CueTrack& n = f.tracks[k + 1];
                end = n.index0 >= 0 ? n.index0 : n.index1;
            } else end = first + (s64)((bytes - offset) / size);
            if (end < t.index1 || offset + (u64)(end - first) * size > bytes) return fail("File .cue tro ra ngoai file du lieu");
            if (tracks.empty()) {
                // what precedes INDEX 01 of the first track sits before LBA 0 and is not addressable
                tracks.push_back({(u8)t.number, t.audio, 0, 0});
                add((u32)(end - t.index1), stream, offset + (u64)(t.index1 - first) * size, size, t.audio);
            } else {
                const u32 pregap = cursor;
                add(t.pregap, nullptr, 0, size, t.audio);
                tracks.push_back({(u8)t.number, t.audio, pregap, cursor + (u32)(t.index1 - first)});
                add((u32)(end - first), stream, offset, size, t.audio);
            }
            add(t.postgap, nullptr, 0, size, t.audio);
        }
    }
    if (!cursor) return fail("File dia rong");
    sectors = cursor;
    return true;
}

const Disc::Span* Disc::span_of(u32 lbn) const {
    auto it = std::upper_bound(spans.begin(), spans.end(), lbn, [](u32 v, const Span& s) { return v < s.lba; });
    if (it == spans.begin()) return nullptr;
    --it;
    return lbn - it->lba < it->count ? &*it : nullptr;
}

bool Disc::read_raw(u32 lbn, u8* out) {
    std::memset(out, 0, 2352);
    const Span* s = span_of(lbn);
    if (!s || lbn >= sectors) return false;
    // images that do not store the whole sector get sync, header and subheader rebuilt; EDC/ECC stay zero
    if (!s->audio && (!s->file || s->size != 2352)) {
        std::memcpy(out, SYNC, 12);
        const u32 at = lbn + 150;
        out[12] = bcd(at / 75 / 60); out[13] = bcd(at / 75 % 60); out[14] = bcd(at % 75); out[15] = 2;
        if (s->size != 2336) out[18] = out[22] = 0x08;   // XA subheader: data, form 1
    }
    if (!s->file) return true;
    const size_t skip = s->size == 2352 ? 0 : s->size == 2336 ? 16 : 24;
    s->file->clear();
    s->file->seekg((std::streamoff)(s->offset + (u64)(lbn - s->lba) * s->size));
    s->file->read((char*)out + skip, s->size);
    return s->file->gcount() == s->size;
}

bool Disc::read(u32 lbn, u8* out) {
    std::memset(out, 0, 2048);
    const Span* s = span_of(lbn);
    if (!s || lbn >= sectors || s->audio) return false;
    if (!s->file) return true;
    u64 at = s->offset + (u64)(lbn - s->lba) * s->size;
    s->file->clear();
    if (s->size == 2336) at += 8;
    else if (s->size == 2352) {   // mode 2 has an 8-byte subheader after the 16-byte sync and header
        u8 head[16]{};
        s->file->seekg((std::streamoff)at);
        s->file->read((char*)head, 16);
        at += head[15] == 2 ? 24 : 16;
    }
    s->file->seekg((std::streamoff)at);
    s->file->read((char*)out, 2048);
    return s->file->gcount() == 2048;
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
            entry = upper(entry.substr(0, entry.find(';')));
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

bool Disc::load(const fs::path& path, std::string& error) {
    if (!mount(path, error)) return false;
    auto fail = [&](const char* why) { eject(); error = why; return false; };
    // Dual-layer image: layer 1 starts where layer 0's volume ends, with its volume descriptor there.
    // cdvdman subtracts 16 from layer 1 sector numbers itself, so layer1_start + 16 reaches that descriptor.
    u8 pvd[2048];
    if (read(16, pvd) && !std::memcmp(pvd, "\x01" "CD001", 6)) {
        u32 volume;
        std::memcpy(&volume, pvd + 80, 4);
        if (volume > 16 && volume < sectors && read(volume, pvd) && !std::memcmp(pvd, "\x01" "CD001", 6)) layer1 = volume;
    }
    bool audio = false;
    for (const Track& t : tracks) audio = audio || t.audio;
    // SYSTEM.CNF: BOOT2 names a PS2 program, BOOT a PS1 one. A PS1 disc may also just carry PSX.EXE.
    std::vector<u8> cnf, exe;
    const bool has_cnf = find("SYSTEM.CNF", cnf, 4096);
    std::string boot1, boot2, line;
    std::string text(cnf.begin(), cnf.end());
    for (char& c : text) if (c == '\r' || c == '\0') c = '\n';
    std::istringstream lines(text);
    while (std::getline(lines, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = upper(trim(line.substr(0, eq)));
        std::string value = trim(line.substr(eq + 1));
        value = value.substr(0, value.find_first_of(" \t"));
        if (key == "BOOT2") boot2 = value;
        else if (key == "BOOT") boot1 = value;
    }
    if (!boot2.empty()) {
        boot = boot2;
        type = !audio && (u64)sectors * 2048 > 700ull << 20 ? 0x14 : 0x12;   // DVD or CD
        return true;
    }
    if (boot1.empty() && find("PSX.EXE", exe, 16)) boot1 = "cdrom:\\PSX.EXE;1";
    if (!boot1.empty()) {
        boot = boot1;
        type = audio ? 0x11 : 0x10;
        return true;
    }
    return fail(has_cnf ? "SYSTEM.CNF khong co dong BOOT hoac BOOT2" : "Khong phai dia PlayStation (khong co SYSTEM.CNF hay PSX.EXE)");
}
} // namespace ps2
