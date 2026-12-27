// Replays an F9 frame dump (avops2_dump.bin).
//   replay dump.bin out.ppm [quads]   draw the recorded GIF stream (optionally only the first N quadwords)
//   replay dump.bin --vu              run every recorded VU1 program again and compare what it sends to the GS
// With AVOPS2_GS=vulkan the drawing runs on the Vulkan GS and its time and counters are printed.
#include "../src/ps2.hpp"
#include "../src/vk/gs_vulkan.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
using namespace ps2;
namespace {
struct Reader {
    const std::vector<u8>& d; size_t at = 0;
    bool has(size_t n) const { return at + n <= d.size(); }
    template <class T> void get(T& v) { if (!has(sizeof v)) { std::fprintf(stderr, "file bi cut\n"); std::exit(1); } std::memcpy((void*)&v, &d[at], sizeof v); at += sizeof v; }
    void bytes(void* to, size_t n) { if (!has(n)) { std::fprintf(stderr, "file bi cut\n"); std::exit(1); } std::memcpy(to, &d[at], n); at += n; }
};
}
int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "replay dump.bin out.ppm [quads] | replay dump.bin --vu\n"); return 1; }
    std::ifstream f(argv[1], std::ios::binary);
    const std::vector<u8> data((std::istreambuf_iterator<char>(f)), {});
    const bool vu_mode = std::string(argv[2]) == "--vu";
    const long limit = argc > 3 ? std::atol(argv[3]) : -1;
    auto s = std::make_unique<System>();
    Gs& gs = s->gs;
    Reader r{data};
    const char* want = std::getenv("AVOPS2_GS");
    if (!vu_mode && want && std::string(want) == "vulkan") {
        std::string msg;
        const bool ok = gs.set_vulkan(true, msg);
        std::printf("GS %s: %s\n", ok ? "Vulkan" : "CPU", msg.c_str());
    }
    char magic[8]; r.get(magic);
    if (std::memcmp(magic, "AVDUMP1\n", 8)) { std::fprintf(stderr, "khong phai file dump\n"); return 1; }
    u32 xfer, fog;
    r.get(gs.reg); r.get(gs.nloop); r.get(gs.nreg); r.get(gs.ridx); r.get(gs.flg); r.get(gs.regs);
    r.get(gs.vq); r.get(gs.vn); r.get(gs.qreg); r.get(gs.pack); r.get(gs.packed_bits); r.get(gs.tx); r.get(gs.ty);
    r.get(xfer); r.get(fog); gs.xfer = xfer != 0; s->fogv = (u8)fog;
    r.bytes(gs.vram.data(), gs.vram.size() * 4);

    std::vector<u8> shadow(0x8000);
    std::vector<Q> recorded;           // XGKICK output of the current run
    long quads = 0, runs = 0, bad = 0;
    bool pending = false; u32 start = 0; VuRegs regs; u32 top = 0, itop = 0, hack = 1;
    auto run = [&] {
        if (!pending) return;
        pending = false;
        std::memcpy(s->vu.data() + 0x8000, shadow.data(), shadow.size());
        s->vu_micro_written = true;
        s->vu1 = regs; s->vif[1].top = top; s->vif[1].itop = itop; s->vu_flag_hack = hack != 0;
        gs.nloop = 0;
        gs.capture = 1; gs.dump.assign(1, 0); gs.shadow.clear();   // records only what this run sends
        s->vu_run(1, (s32)start);
        gs.capture = 0;
        // skip the 'U' record that vu_run wrote, the rest is what the program sent
        size_t at = 1;
        if (at < gs.dump.size() && gs.dump[at] == 'U') {
            const size_t count_at = at + 1 + 4 + sizeof(VuRegs) + 12;
            u32 count; std::memcpy(&count, &gs.dump[count_at], 4);
            at = count_at + 4 + (size_t)count * 18;
        }
        std::vector<Q> got;
        for (; at + 17 <= gs.dump.size(); at += 17) { Q q; std::memcpy(&q, &gs.dump[at + 1], 16); got.push_back(q); }
        runs++;
        if (got.size() != recorded.size() || (!got.empty() && std::memcmp(got.data(), recorded.data(), got.size() * 16))) {
            if (bad++ < 10) std::printf("khac: lan chay %ld, chuong trinh %04X: ghi %zu qword, chay lai %zu\n", runs, start, recorded.size(), got.size());
        }
        recorded.clear();
    };
    const auto started = std::chrono::steady_clock::now();
    while (r.has(1)) {
        u8 tag; r.get(tag);
        if (tag == 'G' || tag == 'K') {
            Q q; r.get(q.d);
            if (vu_mode) { if (tag == 'K') recorded.push_back(q); continue; }
            if (limit < 0 || quads < limit) gs.gif(q);
            quads++;
        } else if (tag == 'U') {
            run();
            r.get(start); r.get(regs); r.get(top); r.get(itop); r.get(hack);
            u32 count; r.get(count);
            for (u32 k = 0; k < count; k++) { u16 index; r.get(index); r.bytes(&shadow[(index & 0x7FF) * 16], 16); }
            pending = vu_mode;
        } else if (tag == 'P') {
            r.get(gs.pmode); r.get(gs.smode2); r.get(gs.dispfb1); r.get(gs.display1); r.get(gs.dispfb2); r.get(gs.display2); r.get(gs.bgcolor);
        } else { std::fprintf(stderr, "ban ghi la %02X\n", tag); break; }
    }
    if (vu_mode) { run(); std::printf("VU1: %ld lan chay, %ld lan khac ban ghi\n", runs, bad); return 0; }
    std::vector<u32> out(1024 * 1024);
    int w = 0, h = 0;
    gs.sync();
    if (!(gs.pmode & 3)) {   // no display set up: show the buffer being drawn to
        const u64 frame = gs.reg[0x4C];
        gs.pmode = 1; gs.smode2 = 0;
        gs.dispfb1 = (frame & 0x1FF) | ((frame >> 16) & 0x3F) << 9 | ((frame >> 24) & 0x1F) << 15;
        gs.display1 = (639ull << 32) | (447ull << 44);
    }
    gs.render(out, w, h);
    std::ofstream o(argv[2], std::ios::binary);
    o << "P6\n" << w << " " << h << "\n255\n";
    for (int k = 0; k < w * h; k++) { const u32 c = out[k]; const char px[3] = {(char)(c >> 16), (char)(c >> 8), (char)c}; o.write(px, 3); }
    gs.sync();
    std::printf("%ld qword GIF, anh %dx%d, ve trong %.1f ms\n", quads, w, h,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    if (gs.vk)
        std::printf("Vulkan: %llu hinh GPU, %llu hinh CPU, %llu lo, %llu pass, CPU cho GPU %.1f ms\n", (unsigned long long)gs.vk->prims,
                    (unsigned long long)gs.vk->cpu_prims, (unsigned long long)gs.vk->batches, (unsigned long long)gs.vk->passes, gs.vk->wait_seconds * 1000);
}
