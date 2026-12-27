// Times the Vulkan GS on fixed workloads. "small" flushes after every few primitives (submit / copy overhead),
// "large" keeps big batches (shader cost). "upload" streams a texture between draws; "game" shows one frame buffer
// while the next is drawn and burns CPU time per frame, as the rest of the emulator would (try AVOPS2_VK_ASYNC=0).
// Usage: gs_vk_bench [frames]
#include "../src/ps2.hpp"
#include "../src/vk/gs_vulkan.hpp"
#include <chrono>
using namespace ps2;

static u32 fbits(float f) { u32 b; std::memcpy(&b, &f, 4); return b; }

struct Load { const char* name; int size; bool sprite, tme, linear, abe; int per_sync; int upload_every; double cpu_ms; };

// A new 64x64 texture tile from the host, over the texture being drawn with
static void upload(Gs& g, int n) {
    g.write(0x50, (u64)0x3800 << 32 | 4ull << 48);
    g.write(0x51, (u64)(n % 4 * 64) << 32);
    g.write(0x52, 64 | 64ull << 32);
    g.write(0x53, 0);
    for (int i = 0; i < 64 * 64 / 2; i++) g.write(0x54, 0x8060809080406070ull + (u64)(i + n));
}

static void frame(Gs& g, const Load& l, int buffer) {
    g.write(0x4C, (u64)buffer * 140 | (u64)10 << 16);              // FRAME: 640 wide, PSMCT32
    g.write(0x4E, 280);                                            // ZBUF
    g.write(0x40, (u64)639 << 16 | (u64)447 << 48);                // SCISSOR
    g.write(0x47, 1ull << 16 | 2ull << 17);                        // TEST: z >= 
    g.write(0x42, 0x44); g.write(0x46, 1); g.write(0x1A, 1);
    g.write(0x06, 0x3800 | 4ull << 14 | 8ull << 26 | 8ull << 30 | 1ull << 34);   // 256x256 PSMCT32
    g.write(0x08, 0); g.write(0x14, l.linear ? 1u << 5 : 0);
    g.write(0x00, (l.sprite ? 6 : 3) | 1u << 3 | (u64)l.tme << 4 | (u64)l.abe << 6 | 1u << 8);
    int n = 0;
    auto vertex = [&](int x, int y, int u, int v) {
        g.write(0x03, (u64)(u * 16 + 4) | (u64)(v * 16 + 4) << 16);
        g.write(0x01, 0x80608090u | (u64)fbits(1.0f) << 32);
        g.write(0x05, (u64)(x * 16) | (u64)(y * 16) << 16 | (u64)1000 << 32);
    };
    for (int y = 0; y + l.size <= 448; y += l.size)
        for (int x = 0; x + l.size <= 640; x += l.size) {
            vertex(x, y, 0, 0);
            if (l.sprite) vertex(x + l.size, y + l.size, l.size, l.size);
            else {
                vertex(x + l.size, y, l.size, 0); vertex(x, y + l.size, 0, l.size);
                vertex(x + l.size, y, l.size, 0); vertex(x + l.size, y + l.size, l.size, l.size); vertex(x, y + l.size, 0, l.size);
            }
            n++;
            if (l.per_sync && n % l.per_sync == 0) g.sync();
            if (l.upload_every && n % l.upload_every == 0) upload(g, n / l.upload_every);
        }
}

// Draws one frame; without cpu_ms it is then waited for, with it only the other buffer is shown
static void step(Gs& g, const Load& l, int n, std::vector<u32>& picture) {
    const int buffer = l.cpu_ms > 0 ? n & 1 : 0;
    frame(g, l, buffer);
    if (l.cpu_ms <= 0) { g.sync(); return; }
    int w, h;
    g.pmode = 1; g.dispfb1 = (u64)(buffer ^ 1) * 140 | 10ull << 9; g.display1 = 3ull << 23 | 2559ull << 32 | 447ull << 44;
    g.render(picture, w, h);
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(l.cpu_ms);
    while (std::chrono::steady_clock::now() < until) {}
}

int main(int argc, char** argv) {
    const int frames = argc > 1 ? std::atoi(argv[1]) : 30;
    auto s = std::make_unique<System>();
    s->gs.reset();
    std::string msg;
    if (!s->gs.set_vulkan(true, msg)) { std::printf("gs_vk_bench: skipped, %s\n", msg.c_str()); return 77; }
    std::printf("device: %s\n", msg.c_str());
    static const Load loads[] = {
        {"flat triangles 16px", 16, false, false, false, false, 0, 0, 0},
        {"textured triangles 64px", 64, false, true, false, false, 0, 0, 0},
        {"textured bilinear blend 64px", 64, false, true, true, true, 0, 0, 0},
        {"textured sprites 32px", 32, true, true, false, false, 0, 0, 0},
        {"small batches (sync every 4)", 32, true, true, false, false, 4, 0, 0},
        {"upload every 8 sprites", 32, true, true, false, false, 0, 8, 0},
        {"game: bilinear + 10 ms CPU", 64, false, true, true, true, 0, 0, 10},
        {"game: sprites + 5 ms CPU", 32, true, true, false, false, 0, 0, 5},
    };
    std::vector<u32> picture(1024 * 1024);
    for (const Load& l : loads) {
        for (int i = 0; i < 2; i++) step(s->gs, l, i, picture);   // warm up: pipelines, caches
        s->gs.sync();
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < frames; i++) step(s->gs, l, i, picture);
        s->gs.sync();
        std::printf("%-30s %8.2f ms/frame\n", l.name,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / frames);
    }
    return s->gs.vk->failed;
}
