// headless BIOS FRAMES [sFRAME (screenshot)] [FRAME:MASK (press for 8 frames)] [wav=FILE (record the sound)] [vk | vk=FRAME] [towers]
#include "../src/ps2.hpp"
#include "../src/vk/gs_vulkan.hpp"
#include <chrono>
#include <set>
static void shot(ps2::System& s, const std::string& name) {
    FILE* o = std::fopen(name.c_str(), "wb");
    std::fprintf(o, "P6 %d %d 255\n", s.frame_w, s.frame_h);
    for (int i = 0; i < s.frame_w * s.frame_h; i++) { const unsigned c = s.frame[i]; std::fputc(c >> 16, o); std::fputc(c >> 8, o); std::fputc(c, o); }
    std::fclose(o);
}
static void save_wav(const std::string& path, const std::vector<ps2::s16>& pcm) {
    FILE* o = std::fopen(path.c_str(), "wb");
    if (!o) return;
    auto put = [&](unsigned v, int n) { for (int k = 0; k < n; k++) std::fputc((v >> (8 * k)) & 255, o); };
    const unsigned bytes = (unsigned)(pcm.size() * 2);
    std::fputs("RIFF", o); put(36 + bytes, 4); std::fputs("WAVEfmt ", o); put(16, 4); put(1, 2); put(2, 2);
    put(48000, 4); put(48000 * 4, 4); put(4, 2); put(16, 2); std::fputs("data", o); put(bytes, 4);
    for (ps2::s16 s : pcm) put((ps2::u16)s, 2);
    std::fclose(o);
}
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    auto s = std::make_unique<ps2::System>();
    if (!s->load_bios(argv[1])) { std::puts("bad BIOS"); return 1; }
    s->reset();
    const int frames = std::atoi(argv[2]);
    std::set<int> shots; std::map<int, unsigned> press;
    std::string wav; std::vector<ps2::s16> pcm;
    int vk_from = 0;
    for (int i = 3; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "slow") { s->fast_boot = false; continue; }
        if (a == "fast") { s->fast_boot = true; continue; }
        if (a == "towers") { s->full_towers = true; continue; }
        if (a == "vk") { vk_from = 1; continue; }                                  // Vulkan GS from the start
        if (a.rfind("vk=", 0) == 0) { vk_from = std::stoi(a.substr(3)); continue; }   // or from a given frame
        if (a.rfind("disc=", 0) == 0) {
            std::string err;
            if (!s->insert_disc(a.substr(5), err)) { std::puts(err.c_str()); return 1; }
            std::printf("disc type %02X boot %s sectors %u\n", s->cd.disc.type, s->cd.disc.boot.c_str(), s->cd.disc.sectors);
            continue;
        }
        if (a.rfind("wav=", 0) == 0) { wav = a.substr(4); continue; }
        if (a.rfind("exe=", 0) == 0) {   // a PS-X EXE to start in place of the PlayStation BIOS shell
            std::ifstream f(a.substr(4), std::ios::binary);
            s->ps1_exe.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            if (s->ps1_exe.empty()) { std::puts("cannot read the PS-X EXE"); return 1; }
            continue;
        }
        if (a[0] == 's') shots.insert(std::stoi(a.substr(1)));
        else press[std::stoi(a)] = std::stoul(a.substr(a.find(':') + 1), nullptr, 0);
    }
    const auto t0 = std::chrono::steady_clock::now();
    size_t shown = 0;
    int release = 0;
    for (int f = 1; f <= frames; f++) {
        if (press.count(f)) { s->buttons = (ps2::u16)press[f]; release = f + 8; }
        if (f == release) s->buttons = 0;
        if (f == vk_from) {
            std::string msg;
            if (!s->gs.set_vulkan(true, msg)) { std::printf("Vulkan: %s\n", msg.c_str()); return 1; }
            std::printf("GS: Vulkan on %s from frame %d\n", msg.c_str(), f);
        }
        s->run_frame();
        if (!wav.empty()) pcm.insert(pcm.end(), s->spu.out.begin(), s->spu.out.end());
        s->spu.out.clear();
        if (s->tty.size() > shown) { std::fputs(s->tty.c_str() + shown, stdout); shown = s->tty.size(); }
        if (shots.count(f)) { shot(*s, "s" + std::to_string(f) + ".ppm"); std::printf("shot %d pad_polls=%llu\n", f, (unsigned long long)s->pad_polls); }
        std::fflush(stdout);
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("== %d frames in %.1fs (%.1f fps) prims=%llu pad_polls=%llu EE=%08X IOP=%08X\n", frames, sec, frames / sec,
                (unsigned long long)s->gs.prims, (unsigned long long)s->pad_polls, s->ee.pc, s->iop.pc);
    for (auto& u : s->ee.unknown) std::printf("unknown EE op %08X x%llu\n", u.first, (unsigned long long)u.second);
    if (s->ee.fault_count) std::printf("EE faults=%llu first: %s\n", (unsigned long long)s->ee.fault_count, s->ee.first_fault.c_str());
    std::printf("cd sectors read=%llu\n", (unsigned long long)s->cd.sectors_read);
    s->gs.sync();
    if (auto* v = s->gs.vk.get())
        std::printf("vulkan prims=%llu batches=%llu passes=%llu cpu_prims=%llu gpu=%.1fs%s\n", (unsigned long long)v->prims,
                    (unsigned long long)v->batches, (unsigned long long)v->passes, (unsigned long long)v->cpu_prims, v->wait_seconds, v->failed ? " FAILED" : "");
    std::uint64_t h = 1469598103934665603ull;
    for (auto w : s->gs.vram) h = (h ^ w) * 1099511628211ull;
    std::printf("vram hash=%016llX\n", (unsigned long long)h);
    shot(*s, "frame.ppm");
    if (!wav.empty()) save_wav(wav, pcm);
}
