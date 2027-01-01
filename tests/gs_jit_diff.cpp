// Draws random primitives with random drawing state twice, with the C++ rasterizer and with the generated
// code, and requires the whole VRAM to be identical. Usage: gs_jit_diff [cases] [threads] [seed]
#include "../src/ps2.hpp"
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

    // Now and then a 1:1 copy: sprites whose texel coordinates fall exactly on texel centres, which the
    // generated code filters with a shortcut
    const bool exact = pick(8) == 0;
    const u32 prim = exact || pick(2) ? 6 : 3 + pick(3);
    const bool tme = exact || pick(4) != 0, uv = exact || pick(3) == 0;
    if (tme) {
        static const u64 formats[] = {0x00, 0x01, 0x02, 0x0A, 0x13, 0x14, 0x1B, 0x24, 0x2C, 0x31, 0x30};
        const bool large = pick(6) == 0;   // big texture, small pieces: decoded only once enough add up
        const u64 tpsm = formats[pick(11)], tw = large ? 10 : pick(9), th = large ? 8 : pick(9);
        const u64 tbp = pick(25) ? 0x2800 + 32 * pick(4) : pick(3) * 32;   // sometimes the frame itself (feedback)
        const u64 cpsm = pick(2) ? 0 : 2;
        ad(0x06, tbp | (u64)(2 + pick(3)) << 14 | tpsm << 20 | tw << 26 | th << 30 | (u64)pick(2) << 34 | (u64)pick(4) << 35
                 | (u64)0x3000 << 37 | cpsm << 51 | (u64)pick(2) << 56);
        ad(0x08, (u64)pick(4) | (u64)pick(4) << 2 | (u64)pick(64) << 4 | (u64)pick(200) << 14 | (u64)pick(64) << 24 | (u64)pick(200) << 34);
        ad(0x14, (u64)pick(2) << 5);
    }
    const bool iip = pick(2), fge = pick(4) == 0, abe = pick(2);
    ad(0x00, prim | (u64)iip << 3 | (u64)tme << 4 | (u64)fge << 5 | (u64)abe << 6 | (u64)uv << 8);
    const int verts = prim == 6 ? 2 * (1 + pick(3)) : prim == 3 ? 3 * (1 + pick(3)) : 3 + pick(5);
    const bool same_z = pick(4) == 0, big_z = pick(5) == 0;
    const u32 z0 = rnd() & 0xFFFFFF;
    if (exact) for (int i = 0; i < verts / 2; i++) {
        const u64 x = pick(200), y = pick(150), u = pick(256), v = pick(256), w = 1 + pick(60), h = 1 + pick(30);
        ad(0x14, 1 << 5);   // bilinear
        ad(0x01, rnd() | (u64)fbits(1.0f) << 32);
        ad(0x03, (u * 16 + 8) | (v * 16 + 8) << 16); ad(0x05, x * 16 | (y * 16) << 16 | (u64)z0 << 32);
        ad(0x03, ((u + w) * 16 + 8) | ((v + h) * 16 + 8) << 16); ad(0x05, (x + w) * 16 | ((y + h) * 16) << 16 | (u64)z0 << 32);
    }
    else for (int i = 0; i < verts; i++) {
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

int main(int argc, char** argv) {
    const int cases = argc > 1 ? std::atoi(argv[1]) : 3000, threads = argc > 2 ? std::atoi(argv[2]) : 0;
    if (argc > 3) seed = std::strtoull(argv[3], nullptr, 0);
    auto a = std::make_unique<System>(), b = std::make_unique<System>();
    a->gs.reset(); b->gs.reset();
    a->gs.set_jit(false); b->gs.set_jit(true);
    a->gs.set_threads(0); b->gs.set_threads(threads);
    const int min_area = 0;   // compare the generated code on small primitives too
    std::vector<u32> start(a->gs.vram.size());
    for (auto& w : start) { w = rnd(); if (pick(4) == 0) w &= 0xFF000000u; }   // black texels: TEXA.AEM
    u64 generated = 0;
    for (int n = 0; n < cases; n++) {
        // fresh random memory now and then, otherwise the result of earlier cases is the background
        if (n % 64 == 0) {
            a->gs.sync(); b->gs.sync();
            a->gs.reset(); b->gs.reset();   // drops cached textures of the old contents
            a->gs.vram = start; b->gs.vram = start;
            b->gs.jit_min_area = min_area;
            std::rotate(start.begin(), start.begin() + 997, start.end());
        }
        const auto c = make_case();
        const u64 before = b->gs.jit_prims;
        for (const Cmd& k : c) a->gs.write(k.r, k.v);
        for (const Cmd& k : c) b->gs.write(k.r, k.v);
        a->gs.sync(); b->gs.sync();
        generated += b->gs.jit_prims - before;
        if (std::memcmp(a->gs.vram.data(), b->gs.vram.data(), a->gs.vram.size() * 4)) {
            size_t first = 0, count = 0;
            for (size_t i = 0; i < a->gs.vram.size(); i++) if (a->gs.vram[i] != b->gs.vram[i]) { if (!count++) first = i; }
            std::printf("KHAC o ca %d: %zu word, dau tien %zX: C++ %08X JIT %08X\n", n, count, first, a->gs.vram[first], b->gs.vram[first]);
            for (const Cmd& k : c) std::printf("  reg %02X = %016llX\n", k.r, (unsigned long long)k.v);
            return 1;
        }
    }
    std::printf("gs_jit_diff: %d ca giong het, %llu hinh ve bang ma sinh ra (threads %d)\n", cases, (unsigned long long)generated, threads);
    return generated ? 0 : 2;
}
