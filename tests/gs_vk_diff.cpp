// Draws random primitives with random drawing state twice, with the C++ rasterizer and with the Vulkan compute
// shader, and compares the whole VRAM. Depth of sloped triangles is computed in fixed point by the shader and in
// double by the CPU, so a few depth words may differ by one. Usage: gs_vk_diff [cases] [seed]
// gs_vk_diff copy [cases] [seed]: the same comparison for sprites that copy between buffers (screen effects).
// gs_vk_diff async [steps] [seed]: long runs without a sync, mixing draws with uploads, VRAM copies and picture
// output, on the Vulkan GS that waits after every batch and on the one that does not. Must match bit for bit.
#include "../src/ps2.hpp"
#include "../src/vk/gs_vulkan.hpp"
using namespace ps2;

static u64 seed = 1;
static u32 rnd() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (u32)(seed >> 16); }
static u32 pick(u32 n) { return rnd() % n; }
static u32 fbits(float f) { u32 b; std::memcpy(&b, &f, 4); return b; }

struct Cmd { u32 r; u64 v; };

static std::vector<Cmd> make_case() {
    std::vector<Cmd> c;
    auto ad = [&](u32 r, u64 v) { c.push_back({r, v}); };
    const u32 fbw = pick(8) ? 4 : 1 + pick(4);
    const u64 fpsm = pick(12) == 0 ? 2 : pick(3) == 0 ? 1 : 0;
    const u64 msk = pick(4) ? 0 : pick(2) ? 0xFF000000u : rnd();
    ad(0x4C, (u64)pick(3) | (u64)fbw << 16 | fpsm << 24 | msk << 32);
    const u64 zpsm = pick(10) == 0 ? 2 : pick(2);
    ad(0x4E, (u64)(pick(12) ? 64 + pick(3) : pick(3)) | zpsm << 24 | (u64)(pick(4) == 0) << 32);
    const u32 sx0 = pick(4) ? 0 : pick(40), sy0 = pick(4) ? 0 : pick(40);
    ad(0x40, (u64)sx0 | (u64)(pick(5) ? fbw * 64 - 1 : pick(400)) << 16 | (u64)sy0 << 32 | (u64)(64 + pick(100)) << 48);
    u64 test = (u64)pick(2) | (u64)pick(8) << 1 | (u64)pick(256) << 4 | (u64)pick(4) << 12;
    if (pick(5) == 0) test |= 1ull << 14 | (u64)pick(2) << 15;
    if (pick(4)) test |= 1ull << 16 | (u64)(pick(20) ? 1 + pick(3) : 0) << 17;
    ad(0x47, test);
    ad(0x42, (u64)(rnd() & 0xFF) | (u64)pick(256) << 32);
    ad(0x3D, rnd() & 0xFFFFFF);
    ad(0x3B, (u64)pick(256) | (u64)pick(2) << 15 | (u64)pick(256) << 32);
    ad(0x49, pick(6) == 0); ad(0x4A, pick(6) == 0); ad(0x46, pick(3) != 0); ad(0x1A, 1);

    const u32 prim = pick(3) == 0 ? 6 : pick(4) ? 3 + pick(3) : pick(3);   // every kind, points and lines too
    const bool tme = pick(4) != 0, uv = pick(3) == 0;
    if (tme) {
        static const u64 formats[] = {0x00, 0x01, 0x02, 0x0A, 0x13, 0x14, 0x1B, 0x24, 0x2C, 0x31};
        const u64 tpsm = formats[pick(10)], tw = pick(9), th = pick(9);
        const u64 tbp = pick(25) ? 0x2800 + 32 * pick(4) : pick(3) * 32;   // sometimes the frame itself (feedback)
        const u64 cpsm = pick(2) ? 0 : 2;
        ad(0x06, tbp | (u64)(2 + pick(3)) << 14 | tpsm << 20 | tw << 26 | th << 30 | (u64)pick(2) << 34 | (u64)pick(4) << 35
                 | (u64)0x3000 << 37 | cpsm << 51 | (u64)pick(2) << 56);
        ad(0x08, (u64)pick(4) | (u64)pick(4) << 2 | (u64)pick(64) << 4 | (u64)pick(200) << 14 | (u64)pick(64) << 24 | (u64)pick(200) << 34);
        ad(0x14, (u64)pick(2) << 5);
    }
    const bool iip = pick(2), fge = pick(4) == 0, abe = pick(2), aa = pick(5) == 0;
    ad(0x00, prim | (u64)iip << 3 | (u64)tme << 4 | (u64)fge << 5 | (u64)abe << 6 | (u64)aa << 7 | (u64)uv << 8);
    const int verts = prim < 3 ? 2 * (1 + pick(3)) : prim == 6 ? 2 * (1 + pick(3)) : prim == 3 ? 3 * (1 + pick(3)) : 3 + pick(5);
    const bool same_z = pick(4) == 0, big_z = pick(5) == 0;
    const u32 z0 = rnd() & 0xFFFFFF;
    for (int i = 0; i < verts; i++) {
        const float q = pick(4) == 0 ? 1.0f : (1 + pick(1000)) / 200.0f;
        if (uv) ad(0x03, (u64)pick(512 * 16) | (u64)pick(512 * 16) << 16);
        else ad(0x02, (u64)fbits(((int)pick(3000) - 1000) / 1000.0f * q) << 32 | fbits(((int)pick(3000) - 1000) / 1000.0f * q));
        ad(0x01, rnd() | (u64)fbits(q) << 32);
        const u32 z = same_z ? z0 : big_z ? rnd() : rnd() & 0xFFFFFF;
        const u64 x = (u64)pick((pick(8) ? 260 : 700) * 16), y = (u64)pick(180 * 16);
        if (fge) ad(0x04, x | y << 16 | (u64)(z & 0xFFFFFF) << 32 | (u64)pick(256) << 56);
        else ad(0x05, x | y << 16 | (u64)z << 32);
    }
    return c;
}

// Host-to-VRAM transfer or VRAM-to-VRAM copy, aimed at textures, palettes, frame and depth buffers
static std::vector<Cmd> make_transfer() {
    std::vector<Cmd> c;
    auto ad = [&](u32 r, u64 v) { c.push_back({r, v}); };
    static const u32 bases[] = {0x2800, 0x2820, 0x2840, 0x2860, 0x3000, 0, 32, 64, 2048};
    static const u64 formats[] = {0x00, 0x01, 0x02, 0x13, 0x14};
    const u64 psm = formats[pick(5)], w = 16 << pick(4), h = 1 + pick(32);
    const bool copy = pick(4) == 0;
    ad(0x50, (u64)bases[pick(9)] | 4ull << 16 | psm << 24 | (u64)bases[pick(9)] << 32 | 4ull << 48 | psm << 56);
    ad(0x51, (u64)pick(64) | (u64)pick(64) << 16 | (u64)pick(64) << 32 | (u64)pick(64) << 48);
    ad(0x52, w | h << 32);
    ad(0x53, copy ? 2 : 0);
    if (!copy) {
        const u32 bits = psm == 0 ? 32 : psm == 1 ? 24 : psm == 2 ? 16 : psm == 0x13 ? 8 : 4;
        for (u32 i = 0; i < (w * h * bits + 63) / 64; i++) ad(0x54, (u64)rnd() << 32 | rnd());
    }
    return c;
}

// Sprites that copy from one part of memory to another, as screen effects do: a texture declared far larger than
// what is sampled, close to or on top of the frame buffer, so the GPU path must know exactly which pages are read
static std::vector<Cmd> make_copy() {
    std::vector<Cmd> c;
    auto ad = [&](u32 r, u64 v) { c.push_back({r, v}); };
    const u32 fbp = pick(3) * 8;
    ad(0x4C, (u64)fbp | 4ull << 16);
    ad(0x4E, (u64)200 | 1ull << 24 | 1ull << 32);   // depth out of the way, not written
    ad(0x40, (u64)255 << 16 | (u64)191 << 48);
    ad(0x47, 1ull << 16 | 1ull << 17);
    ad(0x42, (u64)(rnd() & 0xFF) | (u64)pick(256) << 32);
    ad(0x49, 0); ad(0x4A, 0); ad(0x46, 1); ad(0x1A, 1); ad(0x3B, 0x80ull << 32);
    static const u64 formats[] = {0x00, 0x00, 0x01, 0x02, 0x13, 0x14};
    // Nothing is sampled outside the declared size or wider than the buffer. Past that, the CPU reference does not
    // notice a draw sampling its own target, draws its rows on several threads and gives a different picture from
    // one run to the next.
    const u64 tbw = pick(2) ? 4 : 16;
    const u64 tpsm = formats[pick(6)], tw = 6 + pick(tbw == 4 ? 3 : 5), th = 6 + pick(5);
    const u64 tbp = pick(40) * 32 + (pick(6) ? 0 : pick(32));   // anywhere near the frame buffers
    ad(0x06, tbp | tbw << 14 | tpsm << 20 | tw << 26 | th << 30 | 1ull << 34 | 1ull << 35 | (u64)0x3000 << 37);
    const u64 wms = pick(3) ? 0 : pick(4), wmt = pick(3) ? 0 : pick(4);
    const u32 reach_u = (u32)std::min<u64>(600, 1ull << tw), reach_v = (u32)std::min<u64>(600, 1ull << th);
    ad(0x08, wms | wmt << 2 | (u64)pick(64) << 4 | (u64)pick(reach_u) << 14 | (u64)pick(64) << 24 | (u64)pick(reach_v) << 34);
    ad(0x14, (u64)pick(2) << 5);
    ad(0x00, 6 | 1ull << 4 | (u64)pick(2) << 6 | 1ull << 8);
    for (int i = 0; i < 1 + (int)pick(4); i++) {
        const u32 x = pick(200), y = pick(150), w = 1 + pick(256 - x), h = 1 + pick(192 - y);
        // mostly from texel 0 or a texel centre, sometimes far enough to wrap around
        u32 u = pick(3) == 0 ? 0 : pick(pick(8) ? 300 : 2000) * 16 + (pick(2) ? 8 : pick(16));
        u32 v = pick(3) == 0 ? 0 : pick(pick(8) ? 200 : 1000) * 16 + (pick(2) ? 8 : pick(16));
        const u32 du = pick(3) ? w * 16 : pick(w * 40 + 1), dv = pick(3) ? h * 16 : pick(h * 40 + 1);
        ad(0x01, 0x80808080u | (u64)fbits(1.0f) << 32);
        ad(0x03, (u64)(u & 0x3FFF) | (u64)(v & 0x3FFF) << 16);
        ad(0x05, (u64)(x * 16) | (u64)(y * 16) << 16);
        ad(0x03, (u64)((u + du) & 0x3FFF) | (u64)((v + dv) & 0x3FFF) << 16);
        ad(0x05, (u64)((x + w) * 16) | (u64)((y + h) * 16) << 16);
    }
    return c;
}

static int stress(int steps) {
    auto a = std::make_unique<System>(), b = std::make_unique<System>();
    std::string msg;
    auto use = [&](System& s, const char* async) {
#ifdef _WIN32
        _putenv_s("AVOPS2_VK_ASYNC", async);
#else
        setenv("AVOPS2_VK_ASYNC", async, 1);
#endif
        s.gs.reset();
        return s.gs.set_vulkan(true, msg);
    };
    if (!use(*a, "0") || !use(*b, "1")) { std::printf("gs_vk_diff async: skipped, %s\n", msg.c_str()); return 77; }
    std::printf("device: %s\n", msg.c_str());
    for (auto& w : a->gs.vram) w = rnd();
    b->gs.vram = a->gs.vram;
    std::vector<u32> pa(1024 * 1024), pb(1024 * 1024);   // render() writes into what it is given
    int bad = 0, compares = 0;
    for (int n = 1; n <= steps; n++) {
        if (pick(3) == 0) b->gs.vk->kick(b->gs.vram.data());   // put batches in flight at arbitrary points
        const u32 what = pick(10);
        if (what < 8) {
            const auto c = what < 5 ? make_case() : make_transfer();
            for (const Cmd& k : c) a->gs.write(k.r, k.v);
            for (const Cmd& k : c) b->gs.write(k.r, k.v);
        } else if (what == 8) {   // show one of the frame buffers
            const u64 dispfb = (u64)pick(3) | 4ull << 9, display = 3ull << 23 | 1023ull << 32 | 223ull << 44;
            int w = 0, h = 0, w2 = 0, h2 = 0;
            for (System* s : {a.get(), b.get()}) { s->gs.pmode = 1; s->gs.dispfb1 = dispfb; s->gs.display1 = display; }
            a->gs.render(pa, w, h); b->gs.render(pb, w2, h2);
            if (pa != pb || w != w2 || h != h2) { if (bad++ < 3) std::printf("step %d: pictures differ\n", n); }
        }
        if (n % 64 == 0 || n == steps) {
            a->gs.sync(); b->gs.sync(); compares++;
            if (a->gs.vram != b->gs.vram) {
                if (bad++ < 3) std::printf("step %d: VRAM differs\n", n);
                b->gs.vram = a->gs.vram;
            }
        }
    }
    const auto* v = b->gs.vk.get();
    std::printf("gs_vk_diff async: %d steps, %d compares, %d wrong; vulkan prims %llu, batches %llu%s\n", steps, compares, bad,
                (unsigned long long)v->prims, (unsigned long long)v->batches, v->failed ? " FAILED" : "");
    return bad || v->failed || !v->prims;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "async") {
        if (argc > 3) seed = std::strtoull(argv[3], nullptr, 0);
        return stress(argc > 2 ? std::atoi(argv[2]) : 3000);
    }
    const bool copies = argc > 1 && std::string(argv[1]) == "copy";
    const int cases = copies ? (argc > 2 ? std::atoi(argv[2]) : 600) : argc > 1 ? std::atoi(argv[1]) : 600;
    if (copies) { argv++; argc--; }
    if (argc > 2) seed = std::strtoull(argv[2], nullptr, 0);
    auto a = std::make_unique<System>(), b = std::make_unique<System>();
    a->gs.reset(); b->gs.reset();
    a->gs.set_jit(false); a->gs.set_threads(0);
    std::string msg;
    if (!b->gs.set_vulkan(true, msg)) { std::printf("gs_vk_diff: skipped, %s\n", msg.c_str()); return 77; }
    std::printf("device: %s\n", msg.c_str());
    std::vector<u32> start(a->gs.vram.size());
    for (auto& w : start) w = rnd();
    int bad = 0, off_by_one = 0;
    size_t off_words = 0;
    for (int n = 0; n < cases; n++) {
        a->gs.sync(); b->gs.sync();
        if (n % 16 == 0) {
            a->gs.reset(); b->gs.reset();
            a->gs.vram = start; b->gs.vram = start;
            std::rotate(start.begin(), start.begin() + 997, start.end());
        }
        const auto c = copies ? make_copy() : make_case();
        for (const Cmd& k : c) a->gs.write(k.r, k.v);
        for (const Cmd& k : c) b->gs.write(k.r, k.v);
        a->gs.sync(); b->gs.sync();
        if (!std::memcmp(a->gs.vram.data(), b->gs.vram.data(), a->gs.vram.size() * 4)) continue;
        size_t first = 0, count = 0, big = 0;
        for (size_t i = 0; i < a->gs.vram.size(); i++) {
            const u32 x = a->gs.vram[i], y = b->gs.vram[i];
            if (x == y) continue;
            if (!count++) first = i;
            // one step apart as a 32-bit word or as either 16-bit half
            const s64 d32 = (s64)x - y, lo = (s64)(x & 0xFFFF) - (s64)(y & 0xFFFF), hi = (s64)(x >> 16) - (s64)(y >> 16);
            if (!(std::llabs(d32) <= 1 || (std::llabs(lo) <= 1 && std::llabs(hi) <= 1))) big++;
        }
        if (big) {
            if (bad++ < 3) {
                std::printf("case %d: %zu words differ (%zu by more than one), first %zX: CPU %08X Vulkan %08X\n", n, count, big, first, a->gs.vram[first], b->gs.vram[first]);
                for (const Cmd& k : c) std::printf("  reg %02X = %016llX\n", k.r, (unsigned long long)k.v);
            }
        } else { off_by_one++; off_words += count; }
        b->gs.vram = a->gs.vram;   // one difference must not be counted again
    }
    const auto* v = b->gs.vk.get();
    std::printf("gs_vk_diff: %d cases, %d wrong, %d off by one (%zu words); vulkan prims %llu, left to CPU %llu%s\n", cases, bad, off_by_one,
                off_words, (unsigned long long)v->prims, (unsigned long long)v->cpu_prims, v->failed ? " FAILED" : "");
    return bad || v->failed || !v->prims;
}
