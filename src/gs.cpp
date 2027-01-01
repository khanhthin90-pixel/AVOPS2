// GS rasterizer and display circuit. Behaviour follows ps2tek; VRAM uses the page/block/column layout.
#include "gs_jit.hpp"
#include "vk/gs_vulkan.hpp"
#include <chrono>
#include <array>
#include <atomic>
#include <condition_variable>
#include <emmintrin.h>
#include <functional>
#include <mutex>
#include <thread>
#ifdef _MSC_VER
#define PS2_INLINE __forceinline
#else
#define PS2_INLINE inline __attribute__((always_inline))
#endif
namespace ps2 {
namespace {
enum { PIX_ANY = -2, PIX_FLAT = -1 };   // texture kind unknown until run time / untextured
// Persistent workers that split the rows of a large primitive between cores
class Pool {
public:
    Pool() {
        const unsigned n = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
        for (unsigned k = 1; k < n; k++) workers.emplace_back([this] { run(); });
    }
    ~Pool() {
        { std::lock_guard<std::mutex> l(m); quit = true; }
        wake.notify_all();
        for (auto& t : workers) t.join();
    }
    void rows(int y0, int y1, const std::function<void(int, int)>& f) {   // f(first, end)
        if (workers.empty()) { f(y0, y1); return; }
        std::unique_lock<std::mutex> l(m);
        job = &f; next = y0; end = y1; step = std::max(1, (y1 - y0) / (int)(4 * (workers.size() + 1))); busy = (int)workers.size(); ticket++;
        l.unlock();
        wake.notify_all();
        work();
        l.lock();
        done.wait(l, [this] { return busy == 0; });
    }
private:
    void work() { for (int y; (y = next.fetch_add(step)) < end;) (*job)(y, std::min(y + step, end)); }
    void run() {
        unsigned seen = 0;
        std::unique_lock<std::mutex> l(m);
        for (;;) {
            wake.wait(l, [&] { return quit || ticket != seen; });
            if (quit) return;
            seen = ticket;
            l.unlock();
            work();
            l.lock();
            if (--busy == 0) done.notify_one();
        }
    }
    std::vector<std::thread> workers;
    std::mutex m;
    std::condition_variable wake, done;
    const std::function<void(int, int)>* job = nullptr;
    std::atomic<int> next{0};
    int end = 0, step = 1, busy = 0;
    unsigned ticket = 0;
    bool quit = false;
};
Pool& pool() { static Pool p; return p; }   // one set of workers, whatever calls for_rows
template <class F> void for_rows(int y0, int y1, int width, const F& f) {
    if ((long long)(y1 - y0) * width < 6000) { f(y0, y1); return; }
    pool().rows(y0, y1, std::function<void(int, int)>(std::cref(f)));
}

const u8 BLOCK32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
const u8 BLOCK16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
const u8 BLOCK16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
bool is16s(u32 psm) { return (psm & 0xF) == 0xA; }
const u8 COL32[8][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}, {16, 17, 20, 21, 24, 25, 28, 29}, {18, 19, 22, 23, 26, 27, 30, 31},
                        {32, 33, 36, 37, 40, 41, 44, 45}, {34, 35, 38, 39, 42, 43, 46, 47}, {48, 49, 52, 53, 56, 57, 60, 61}, {50, 51, 54, 55, 58, 59, 62, 63}};
const u8 COL16[4][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31},
                         {32, 34, 40, 42, 48, 50, 56, 58, 33, 35, 41, 43, 49, 51, 57, 59}, {36, 38, 44, 46, 52, 54, 60, 62, 37, 39, 45, 47, 53, 55, 61, 63}};
const u8 COL8[8][16] = {{0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54}, {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
                        {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23}, {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
                        {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86}, {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
                        {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119}, {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127}};

// Addresses: base is in 256-byte blocks, bw in units of 64 pixels. z flips the block order for depth formats.
u32 addr32(u32 base, u32 bw, u32 x, u32 y, bool z = false) {   // word index
    const u32 page = (base >> 5) + (y >> 5) * bw + (x >> 6), block = (base & 31) + (BLOCK32[(y >> 3) & 3][(x >> 3) & 7] ^ (z ? 24 : 0));
    return ((page * 32 + block) * 64 + COL32[y & 7][x & 7]) & 0xFFFFF;
}
u32 addr16(u32 base, u32 bw, u32 x, u32 y, bool z = false, bool sv = false) {   // halfword index
    const u32 page = (base >> 5) + (y >> 6) * bw + (x >> 6), block = (base & 31) + ((sv ? BLOCK16S : BLOCK16)[(y >> 3) & 7][(x >> 4) & 3] ^ (z ? 24 : 0));
    return ((page * 32 + block) * 128 + COL16[y & 3][x & 15] + ((y >> 2) & 1) * 64) & 0x1FFFFF;
}
u32 addr8(u32 base, u32 bw, u32 x, u32 y) {   // byte index
    const u32 page = (base >> 5) + (y >> 6) * (bw >> 1) + (x >> 7), block = (base & 31) + BLOCK32[(y >> 4) & 3][(x >> 4) & 7];
    return ((page * 32 + block) * 256 + COL8[y & 7][x & 15] + ((y >> 3) & 1) * 128) & 0x3FFFFF;
}
// Nibble order inside a 32x16 PSMT4 block: four 32x4 columns of 128 nibbles. Odd columns swap row pairs and neighbours.
u32 col4(u32 x, u32 y) {
    static const u8 first[2][8] = {{0, 8, 32, 40, 64, 72, 96, 104}, {65, 73, 97, 105, 1, 9, 33, 41}};
    const u32 column = (y >> 2) & 3, r = (y & 3) ^ ((column & 1) << 1);
    const u32 n = first[r >> 1][x & 7] + 2 * ((x >> 3) & 3) + 16 * (r & 1);
    return (n ^ (column & 1)) + column * 128;
}
u32 addr4(u32 base, u32 bw, u32 x, u32 y) {   // nibble index
    const u32 page = (base >> 5) + (y >> 7) * (bw >> 1) + (x >> 7), block = (base & 31) + BLOCK16[(y >> 4) & 7][(x >> 5) & 3];
    return ((page * 32 + block) * 512 + col4(x, y)) & 0x7FFFFF;
}
// Every address above splits into a part that depends on x only (tabulated here) and a part that depends on y,
// so a scanline needs one row computation and a table lookup per pixel. x must be below 2048.
struct Columns {
    u32 c32[2][2048], c16[2][2048], s16[2][2048], c8[8][1024], c4[16][1024];
    Columns() {
        for (u32 x = 0; x < 2048; x++) {
            for (int z = 0; z < 2; z++) {
                c32[z][x] = ((x >> 6) * 32 + (BLOCK32[0][(x >> 3) & 7] ^ (z ? 16 : 0))) * 64 + COL32[0][x & 7];
                c16[z][x] = ((x >> 6) * 32 + (BLOCK16[0][(x >> 4) & 3] ^ (z ? 8 : 0))) * 128 + COL16[0][x & 15];
                s16[z][x] = ((x >> 6) * 32 + (BLOCK16S[0][(x >> 4) & 3] ^ (z ? 16 : 0))) * 128 + COL16[0][x & 15];
            }
        }
        for (u32 x = 0; x < 1024; x++) {
            for (u32 y = 0; y < 8; y++) c8[y][x] = ((x >> 7) * 32 + BLOCK32[0][(x >> 4) & 7]) * 256 + COL8[y][x & 15];
            for (u32 y = 0; y < 16; y++) c4[y][x] = ((x >> 7) * 32 + BLOCK16[0][(x >> 5) & 3]) * 512 + col4(x, y);
        }
    }
};
const Columns COLUMNS;
u32 row32(u32 base, u32 bw, u32 y, bool z) {
    return (((base >> 5) + (y >> 5) * bw) * 32 + (base & 31) + (BLOCK32[(y >> 3) & 3][0] ^ (z ? 8 : 0))) * 64 + COL32[y & 7][0];
}
u32 row16(u32 base, u32 bw, u32 y, bool z, bool sv = false) {
    return (((base >> 5) + (y >> 6) * bw) * 32 + (base & 31) + (sv ? BLOCK16S[(y >> 3) & 7][0] ^ (z ? 8 : 0) : BLOCK16[(y >> 3) & 7][0] ^ (z ? 16 : 0))) * 128 + COL16[y & 3][0] + ((y >> 2) & 1) * 64;
}
bool is16(u32 psm) { return (psm & 0xF) == 2 || (psm & 0xF) == 0xA; }
u32 wide(u16 c) { return ((c & 31u) << 3) | ((c & 0x3E0u) << 6) | ((c & 0x7C00u) << 9) | ((c & 0x8000u) << 16); }
u16 narrow(u32 c) { return (u16)(((c >> 3) & 31) | ((c >> 6) & 0x3E0) | ((c >> 9) & 0x7C00) | ((c >> 16) & 0x8000)); }
}
struct GsDraw {
    u32 fb, z, width, fbmsk, zmax, fpsm; bool z16, f16, zs, fs, fz;
    int sx0, sx1, sy0, sy1;
    bool gouraud, tme, abe, aa, pabe, fba, clamp_colour;
    bool ate, date, datm, ztest_on, zwrite; int atst, aref, afail, ztst;
    int a, b, c, d, fix;
    bool feedback = false, fog = false; u32 fogcol = 0;
    bool serial = false;   // two rows share memory: one thread draws them in order
    int tkind;   // TEX_*, chosen once instead of per texel
    u32 tpsm, tbase, twidth, tcc, tfx; int tw, th, wms, wmt, minu, maxu, minv, maxv; bool linear, aem; u32 ta0, ta1;
    const u32* pal; u64 pal_hash = 0;
    struct Wrap { int lo, hi, mask, set; int operator()(int c) const { return (std::min(std::max(c, lo), hi) & mask) | set; } } wu, wv;
    const u32 *fcol, *zcol;   // column tables of the frame and depth buffers
    const u32* lin = nullptr; int lw = 0;   // decoded copy of the texture (TEX_LIN)
    const u32* tmem = nullptr;              // where texels are read from: VRAM, or the snapshot for feedback
    GsSpanFn jit = nullptr;                 // generated span function; needs no texture or lin
    u32 frow(int y) const { return f16 ? row16(fb, width, y, fz, fs) : row32(fb, width, y, fz); }
    u32 zrow(int y) const { return z16 ? row16(z, width, y, true, zs) : row32(z, width, y, true); }
};

enum { TEX_8, TEX_4, TEX_16, TEX_32, TEX_LIN };
// A texel is found in two steps, so that bilinear filtering works out each of its two rows only once
template <int K> PS2_INLINE u32 tex_row(const GsDraw& d, u32 v) {
    if (K == TEX_LIN) return v * d.lw;
    if (K == TEX_8) return (((d.tbase >> 5) + (v >> 6) * (d.twidth >> 1)) * 32 + (d.tbase & 31) + BLOCK32[(v >> 4) & 3][0]) * 256 + ((v >> 3) & 1) * 128;
    if (K == TEX_4) return (((d.tbase >> 5) + (v >> 7) * (d.twidth >> 1)) * 32 + (d.tbase & 31) + BLOCK16[(v >> 4) & 7][0]) * 512;
    if (K == TEX_16) return row16(d.tbase, d.twidth, v, d.tpsm >= 0x30, is16s(d.tpsm));
    return row32(d.tbase, d.twidth, v, d.tpsm >= 0x30);
}
template <int K> PS2_INLINE u32 texel(const u32* vram, const GsDraw& d, u32 row, u32 u, u32 v) {
    if (K == TEX_LIN) return d.lin[row + u];
    if (K == TEX_8) return d.pal[((const u8*)vram)[(row + COLUMNS.c8[v & 7][u]) & 0x3FFFFF]];
    if (K == TEX_4) {
        const u32 n = (row + COLUMNS.c4[v & 15][u]) & 0x7FFFFF;
        return d.pal[(((const u8*)vram)[n / 2] >> ((n & 1) * 4)) & 15];
    }
    if (K == TEX_16) {
        const u32 c = wide(((const u16*)vram)[(row + (is16s(d.tpsm) ? COLUMNS.s16 : COLUMNS.c16)[d.tpsm >= 0x30][u]) & 0x1FFFFF]);
        return (c & 0xFFFFFF) | ((c & 0x80000000u) ? d.ta1 << 24 : (d.aem && !(c & 0xFFFFFF)) ? 0 : d.ta0 << 24);
    }
    const u32 w = vram[(row + COLUMNS.c32[d.tpsm >= 0x30][u]) & 0xFFFFF];
    switch (d.tpsm) {
    case 0x1B: return d.pal[w >> 24];
    case 0x24: return d.pal[(w >> 24) & 15];
    case 0x2C: return d.pal[w >> 28];
    case 0x01: case 0x31: return (w & 0xFFFFFF) | ((d.aem && !(w & 0xFFFFFF)) ? 0 : d.ta0 << 24);
    default: return w;
    }
}
template <int K> u32 filter(const u32* vram, const GsDraw& d, float u, float v) {
    auto one = [&](int x, int y) { x = d.wu(x); y = d.wv(y); return texel<K>(vram, d, tex_row<K>(d, y), x, y); };
    if (!d.linear) return one((int)std::floor(u), (int)std::floor(v));
    u -= 0.5f; v -= 0.5f;
    const int iu = (int)std::floor(u), iv = (int)std::floor(v);
    const int fu = (int)(u32)((u - iu) * 16), fv = (int)(u32)((v - iv) * 16);
    if (!fu && !fv) return one(iu, iv);
    const int x0 = d.wu(iu), x1 = d.wu(iu + 1), y0 = d.wv(iv), y1 = d.wv(iv + 1);
    const u32 r0 = tex_row<K>(d, y0), r1 = tex_row<K>(d, y1);
    const __m128i zero = _mm_setzero_si128();
    auto pair = [&](u32 p, u32 q) { return _mm_unpacklo_epi8(_mm_unpacklo_epi32(_mm_cvtsi32_si128((int)p), _mm_cvtsi32_si128((int)q)), zero); };
    const __m128i top = pair(texel<K>(vram, d, r0, x0, y0), texel<K>(vram, d, r0, x1, y0));
    const __m128i bot = pair(texel<K>(vram, d, r1, x0, y1), texel<K>(vram, d, r1, x1, y1));
    const short a = (short)((16 - fu) * (16 - fv)), b = (short)(fu * (16 - fv)), c = (short)((16 - fu) * fv), e = (short)(fu * fv);
    __m128i sum = _mm_add_epi16(_mm_mullo_epi16(top, _mm_set_epi16(b, b, b, b, a, a, a, a)), _mm_mullo_epi16(bot, _mm_set_epi16(e, e, e, e, c, c, c, c)));
    sum = _mm_srli_epi16(_mm_add_epi16(sum, _mm_srli_si128(sum, 8)), 8);
    return (u32)_mm_cvtsi128_si32(_mm_packus_epi16(sum, sum));
}

// Palettes of recent primitives. An entry stays good until the VRAM pages it came from are written.
// A texture decoded to plain 32-bit (PCSX2's GSTextureCacheSW): workers sample the copy, so the game can overwrite
// the VRAM it came from without waiting for them
// have: one bit per 32x32 tile already decoded, one word per row of tiles (a texture is at most 1024 wide)
struct GsTexture { u64 stamp = 0; std::vector<u32> px; std::vector<u64> have; };
struct GsCache {
    std::map<std::array<u64, 3>, std::shared_ptr<GsTexture>> textures;
    size_t texels = 0;
    // Pixels drawn so far from a texture that no single primitive made worth decoding
    struct Demand { u64 stamp; size_t covered; };
    std::map<std::array<u64, 3>, Demand> wanted;
    std::shared_ptr<GsTexture> scratch = std::make_shared<GsTexture>();   // feedback draws: decoded, never cached
    struct Clut { u64 key; u64 stamp; u32 first, last; u32 pal[256]; u64 hash; } clut[8]{};
    u64 written[512]{}, stamp = 1;
    u32 next = 0;
    void touch(u32 page) { written[page & 511] = stamp; }
    void touch(u32 first, u32 last) {
        if (last - first >= 511) { first = 0; last = 511; }
        for (u32 p = first; p <= last; p++) written[p & 511] = stamp;
    }
};

// The threaded rasterizer, after PCSX2's GSRendererSW / GSRasterizerList: the emulation thread decodes the state and
// queues the primitive; every worker walks the whole queue in order but draws only its own 16-row bands, so each pixel
// has one owner and blending / depth order is kept. VRAM pages read or written by queued work are tracked, and the
// emulation thread waits only when something else wants one of those pages.
struct GsRaster {
    struct Job { GsDraw d; Gs::V v[3]; int type; bool uv; u32 pal[256]; std::shared_ptr<GsTexture> tex; };
    static constexpr u32 SIZE = 2048;
    struct alignas(64) Count { std::atomic<u64> n{0}; };
    Gs* gs;
    const int count;
    std::vector<Job> ring = std::vector<Job>(SIZE);
    Count head;
    std::unique_ptr<Count[]> tail;
    std::vector<std::thread> threads;
    std::mutex m;
    std::condition_variable wake;
    std::atomic<int> sleeping{0};
    std::atomic<bool> quit{false};
    // producer only
    GsPages written, read, colour, zbuf, older;   // written = colour + zbuf; older = written under an earlier buffer layout
    u64 key[2]{};
    bool busy = false;
    u32 unannounced = 0;

    GsRaster(Gs* g, int n) : gs(g), count(n), tail(new Count[n]) {
        for (int k = 0; k < n; k++) threads.emplace_back([this, k] { run(k); });
    }
    ~GsRaster() {
        quit = true;
        { std::lock_guard<std::mutex> l(m); }
        wake.notify_all();
        for (auto& t : threads) t.join();
    }
    u64 slowest() const {
        u64 low = tail[0].n.load(std::memory_order_acquire);
        for (int k = 1; k < count; k++) low = std::min(low, tail[k].n.load(std::memory_order_acquire));
        return low;
    }
    template <class F> static void wait_for(const F& done) {
        for (u32 spin = 0; !done(); spin++) if (spin < 64) _mm_pause(); else std::this_thread::yield();
    }
    Job& slot() {   // blocks while the queue is full
        const u64 h = head.n.load(std::memory_order_relaxed);
        wait_for([&] { return h - slowest() < SIZE; });
        return ring[h % SIZE];
    }
    void publish() {
        head.n.fetch_add(1);
        busy = true;
        if (++unannounced >= 32) flush();   // waking a thread is a system call: not for every primitive
    }
    void flush() {
        unannounced = 0;
        if (sleeping.load()) { { std::lock_guard<std::mutex> l(m); } wake.notify_all(); }
    }
    void sync() {
        if (!busy) return;
        flush();
        const u64 h = head.n.load(std::memory_order_relaxed);
        wait_for([&] { return slowest() >= h; });
        written = GsPages{}; read = GsPages{}; colour = GsPages{}; zbuf = GsPages{}; older = GsPages{}; busy = false;
    }
    void run(int id) {
        u64 at = 0;
        for (u32 spin = 0;;) {
            if (at == head.n.load()) {
                if (quit) return;
                if (++spin < 64) { _mm_pause(); continue; }
                std::unique_lock<std::mutex> l(m);
                sleeping++;
                wake.wait(l, [&] { return quit || head.n.load() != at; });
                sleeping--;
                continue;
            }
            spin = 0;
            const Job& j = ring[at % SIZE];
            gs->raster_prim(j.d, j.type, j.v, j.uv, id, count);
            tail[id].n.store(++at, std::memory_order_release);
        }
    }
};

void Gs::set_threads(int n) {
    sync();
    raster.reset();
    if (n > 0) raster = std::make_shared<GsRaster>(this, std::min(n, 16));
}
// While an F9 capture runs, adds the time spent waiting for the GPU in fn() to the report
template <class F> void Gs::vk_waited(const char* why, const F& fn) const {
    const double before = capture > 0 ? vk->wait_seconds : 0;
    fn();
    if (capture > 0) const_cast<Gs*>(this)->report[std::string("STAT VK cho GPU (us) khi ") + why] += (u64)((vk->wait_seconds - before) * 1e6);
}
bool Gs::vk_skip(const char* why) {
    if (capture > 0) report[std::string("STAT VK ve bu bang CPU: ") + why]++;
    return false;
}
void Gs::sync() const {
    if (raster) raster->sync();
    if (vk) vk->flush(const_cast<u32*>(vram.data()));
}
bool Gs::set_vulkan(bool on, std::string& msg) {
    sync();
    if (!on) { vk.reset(); return true; }
    if (!vk) vk = GsVulkan::create(msg);
    return vk != nullptr;
}
// An upload may not overtake queued drawing that reads or writes the pages of its destination rectangle
void Gs::guard_upload() {
    const bool queued = raster && raster->busy, gpu = vk && vk->pending();
    if (!queued && !gpu) return;
    if (upload_key[0] != reg[0x50] || upload_key[1] != reg[0x51] || upload_key[2] != reg[0x52]) {
        upload_key[0] = reg[0x50]; upload_key[1] = reg[0x51]; upload_key[2] = reg[0x52];
        const u32 base = (u32)(reg[0x50] >> 32) & 0x3FFF, bw = (u32)(reg[0x50] >> 48) & 0x3F, psm = (u32)(reg[0x50] >> 56) & 0x3F;
        const u32 x = (u32)(reg[0x51] >> 32) & 0x7FF, y = (u32)(reg[0x51] >> 48) & 0x7FF, w = (u32)reg[0x52] & 0xFFF, h = (u32)(reg[0x52] >> 32) & 0xFFF;
        const bool idx = psm == 0x13 || psm == 0x14;
        const int pw = idx ? 7 : 6, ph = psm == 0x14 ? 7 : (psm == 0x13 || is16(psm)) ? 6 : 5;
        const u32 across = idx ? bw >> 1 : bw;
        upload = GsPages{};
        if (w && h)
            for (u32 row = y >> ph; row <= (y + h - 1) >> ph; row++)
                for (u32 c = x >> pw; c <= (x + w - 1) >> pw; c++) {
                    const u32 p = (base >> 5) + row * across + c;
                    upload.add(p); if (base & 31) upload.add(p + 1);
                }
    }
    if (queued && (upload.hits(raster->written) || upload.hits(raster->read))) raster->sync();
    if (gpu) vk_waited("nap texture", [&] { vk->acquire(vram.data(), upload, true); });
}

void Gs::reset() {
    sync();
    System* s = sys; auto threads = std::move(raster); auto code = std::move(jit); const bool on = use_jit; const int area = jit_min_area; auto gpu = std::move(vk);
    *this = Gs{};
    sys = s; raster = std::move(threads); jit = std::move(code); use_jit = on; jit_min_area = area; vk = std::move(gpu); cache = std::make_shared<GsCache>(); reg[0x1A] = 1; reg[0x46] = 1;
}

void Gs::gif(const Q& q) {
    if (capture > 0) dump_quad(q);
    if (!nloop) {
        nloop = q.w[0] & 0x7FFF; qreg = 1.0f;
        flg = (q.d[0] >> 58) & 3; nreg = (int)(q.d[0] >> 60); if (!nreg) nreg = 16;
        regs = q.d[1]; ridx = 0; packets++;
        if (nloop && flg == 0 && ((q.d[0] >> 46) & 1)) write(0, (q.d[0] >> 47) & 0x7FF);
        return;
    }
    if (flg >= 2) { hwreg(q.d[0]); hwreg(q.d[1]); nloop--; return; }
    for (int half = 0; half < (flg == 1 ? 2 : 1) && nloop; half++) {
        const u32 d = (regs >> (4 * ridx)) & 15;
        if (flg == 1) { if (d < 0xE) write(d, q.d[half]); }
        else if (d == 1) { u32 qb; std::memcpy(&qb, &qreg, 4); write(1, (q.w[0] & 255) | ((q.w[1] & 255) << 8) | ((q.w[2] & 255) << 16) | ((u64)(q.w[3] & 255) << 24) | ((u64)qb << 32)); }
        else if (d == 2) { write(2, q.d[0]); std::memcpy(&qreg, &q.w[2], 4); }
        else if (d == 3) write(3, (q.w[0] & 0x3FFF) | ((q.w[1] & 0x3FFF) << 16));
        else if (d == 0xA) sys->fogv = (u8)(q.w[3] >> 4);
        else if (d == 4 || d == 5 || d == 0xC || d == 0xD) {
            if ((d & 7) == 4) sys->fogv = (u8)(q.w[3] >> 4);
            vertex((q.w[0] & 0xFFFF) | ((q.w[1] & 0xFFFF) << 16), (d & 7) == 4 ? (q.w[2] >> 4) & 0xFFFFFF : q.w[2], d < 8 && !(q.w[3] & 0x8000)); }
        else if (d == 0xE) write(q.d[1] & 0xFF, q.d[0]);
        else if (d != 0xF) write(d, q.d[0]);
        if (++ridx == nreg) { ridx = 0; nloop--; }
    }
}

void Gs::write(u32 r, u64 v) {
    if (r & 0x1100) {   // privileged registers, keyed by address
        switch (r & 0x10F0) {
        case 0x0000: pmode = v; break;
        case 0x0020: smode2 = v; break;
        case 0x0070: dispfb1 = v; break;
        case 0x0080: display1 = v; break;
        case 0x0090: dispfb2 = v; break;
        case 0x00A0: display2 = v; break;
        case 0x00E0: bgcolor = v; break;
        case 0x1000: csr &= ~(v & 0x1F); break;
        case 0x1010: imr = v; break;
        }
        return;
    }
    if (r >= 0x64) return;
    reg[r] = v;
    switch (r) {
    case 0x0A: sys->fogv = (u8)(v >> 56); break;
    case 0x00: vn = 0; break;
    case 0x04: sys->fogv = (u8)(v >> 56); vertex((u32)v, (u32)(v >> 32) & 0xFFFFFF, true); break;
    case 0x05: vertex((u32)v, (u32)(v >> 32), true); break;
    case 0x0C: sys->fogv = (u8)(v >> 56); vertex((u32)v, (u32)(v >> 32) & 0xFFFFFF, false); break;
    case 0x0D: vertex((u32)v, (u32)(v >> 32), false); break;
    case 0x16: case 0x17: { const u64 m = (0x3Full << 20) | (~0ull << 37); reg[r - 0x10] = (reg[r - 0x10] & ~m) | (v & m); } break;
    case 0x53:
        if (capture > 0) {
            char line[160];
            std::snprintf(line, sizeof line, "XFER dir=%u BITBLTBUF=%016llX TRXPOS=%016llX TRXREG=%016llX", (unsigned)(v & 3),
                          (unsigned long long)reg[0x50], (unsigned long long)reg[0x51], (unsigned long long)reg[0x52]);
            report[line]++;
        }
        tx = ty = 0; pack = 0; packed_bits = 0; xfer = (v & 3) == 0; if (xfer) uploads++; if ((v & 3) == 2) copy_local(); else if ((v & 3) == 1 && sys->ps1_mode) read_local(); break;
    case 0x54: hwreg(v); break;
    case 0x61: csr |= 2; if (!(imr & 0x200)) sys->ee_irq(0); break;
    }
}

// VRAM to VRAM transfer (TRXDIR = 2). The source is read in full first, so overlapping areas copy correctly
void Gs::copy_local() {
    const u64 buf = reg[0x50], pos = reg[0x51], size = reg[0x52];
    const u32 sb = buf & 0x3FFF, sw = (buf >> 16) & 0x3F, sp = (buf >> 24) & 0x3F;
    const u32 db = (buf >> 32) & 0x3FFF, dw = (u32)((buf >> 48) & 0x3F) * 64, dp = (buf >> 56) & 0x3F;
    const u32 sx = pos & 0x7FF, sy = (pos >> 16) & 0x7FF, dx = (pos >> 32) & 0x7FF, dy = (pos >> 48) & 0x7FF;
    const u32 w = size & 0xFFF, h = (size >> 32) & 0xFFF;
    if (!w || !h || w > 2048 || h > 2048) return;
    if (vk) vk_waited("chep VRAM", [&] { sync(); });
    else sync();
    std::vector<u32> tmp((size_t)w * h);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) tmp[(size_t)y * w + x] = get(sp, sb, sw, (sx + x) & 0x7FF, (sy + y) & 0x7FF);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) put(dp, db, dw, (dx + x) & 0x7FF, (dy + y) & 0x7FF, tmp[(size_t)y * w + x]);
}

// One pixel as a transfer sees it; width in units of 64
u32 Gs::get(u32 psm, u32 base, u32 width, u32 x, u32 y) const {
    const u8* bytes = (const u8*)vram.data();
    const u16* halves = (const u16*)vram.data();
    if (is16(psm)) return halves[addr16(base, width, x, y, psm >= 0x30, is16s(psm))];
    if (psm == 0x13) return bytes[addr8(base, width, x, y)];
    if (psm == 0x14) { const u32 n = addr4(base, width, x, y); return (bytes[n / 2] >> ((n & 1) * 4)) & 15; }
    const u32 p = vram[addr32(base, width, x, y, psm >= 0x30)];
    return psm == 0x1B ? p >> 24 : psm == 0x24 ? (p >> 24) & 15 : psm == 0x2C ? p >> 28 : p;
}

// VRAM to the host (TRXDIR = 1): the whole rectangle is packed at once, in quadwords
void Gs::read_local() {
    const u64 buf = reg[0x50], pos = reg[0x51], size = reg[0x52];
    const u32 base = buf & 0x3FFF, width = (buf >> 16) & 0x3F, psm = (buf >> 24) & 0x3F;
    const u32 x0 = pos & 0x7FF, y0 = (pos >> 16) & 0x7FF, w = size & 0xFFF, h = (size >> 32) & 0xFFF;
    down.clear(); down_at = 0;
    if (!w || !h || w > 2048 || h > 2048) return;
    if (vk) vk_waited("doc VRAM", [&] { sync(); });
    else sync();
    const u32 bits = (psm == 0x00 || psm == 0x30) ? 32 : (psm == 0x01 || psm == 0x31) ? 24
                   : is16(psm) ? 16 : (psm == 0x13 || psm == 0x1B) ? 8 : 4;
    down.assign(((size_t)w * h * bits + 127) / 128 * 16, 0);
    size_t at = 0;   // in bits
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++, at += bits) {
            const u32 p = get(psm, base, width, (x0 + x) & 0x7FF, (y0 + y) & 0x7FF);
            if (bits == 4) down[at / 8] |= (u8)((p & 15) << (at & 4));
            else for (u32 k = 0; k < bits; k += 8) down[(at + k) / 8] = (u8)(p >> k);
        }
}

bool Gs::down_pop(Q& q) {
    if (down_at + 16 > down.size()) return false;
    std::memcpy(&q, &down[down_at], 16);
    down_at += 16;
    return true;
}

// One pixel of a host upload
PS2_INLINE void Gs::put(u32 psm, u32 base, u32 width, u32 x, u32 y, u32 val) {
    const u32 bw = width / 64;
    u8* bytes = (u8*)vram.data();
    u16* halves = (u16*)vram.data();
    const bool z = psm >= 0x30;
    if (is16(psm)) { const u32 n = addr16(base, bw, x, y, z, is16s(psm)); halves[n] = (u16)val; cache->touch(n >> 12); return; }
    if (psm == 0x13) { const u32 n = addr8(base, bw, x, y); bytes[n] = (u8)val; cache->touch(n >> 13); return; }
    if (psm == 0x14) {
        const u32 n = addr4(base, bw, x, y);
        u8& d = bytes[n / 2];
        cache->touch(n >> 14);
        d = (n & 1) ? (d & 0x0F) | (val << 4) : (d & 0xF0) | (val & 15);
        return;
    }
    const u32 n = addr32(base, bw, x, y, z);
    u32& d = vram[n];
    cache->touch(n >> 11);
    switch (psm & 0x2F) {
    case 0x00: d = val; break;
    case 0x01: d = (d & 0xFF000000) | (val & 0xFFFFFF); break;
    default:
        if (psm == 0x1B) d = (d & 0x00FFFFFF) | (val << 24);
        else if (psm == 0x24) d = (d & 0xF0FFFFFF) | ((val & 15) << 24);
        else if (psm == 0x2C) d = (d & 0x0FFFFFFF) | ((val & 15) << 28);
    }
}

void Gs::hwreg(u64 v) {
    if (!xfer) return;
    const u64 buf = reg[0x50], pos = reg[0x51], size = reg[0x52];
    const u32 base = (u32)(buf >> 32) & 0x3FFF, width = (u32)((buf >> 48) & 0x3F) * 64, psm = (u32)(buf >> 56) & 0x3F;
    const u32 w = size & 0xFFF, h = (size >> 32) & 0xFFF, x0 = (pos >> 32) & 0x7FF, y0 = (pos >> 48) & 0x7FF;
    const int bits = (psm == 0x00 || psm == 0x30) ? 32 : (psm == 0x01 || psm == 0x31) ? 24
                   : (psm == 2 || psm == 0xA || psm == 0x32 || psm == 0x3A) ? 16 : (psm == 0x13 || psm == 0x1B) ? 8 : 4;
    if (raster || vk) guard_upload();
    for (int got = 0; got < 64 && ty < h;) {
        const int take = std::min(bits - packed_bits, 64 - got);
        pack |= (u32)((v >> got) & ((1ull << take) - 1)) << packed_bits;
        got += take; packed_bits += take;
        if (packed_bits < bits) break;
        put(psm, base, width, x0 + tx, y0 + ty, pack);
        pack = 0; packed_bits = 0;
        if (++tx >= w) { tx = 0; ty++; }
    }
    if (ty >= h) xfer = false;
}

bool Gs::setup(GsDraw& d) const {
    const u32 a = attr(), ctx = (a >> 9) & 1;
    const u64 fr = reg[0x4C + ctx], zb = reg[0x4E + ctx], sc = reg[0x40 + ctx], test = reg[0x47 + ctx], al = reg[0x42 + ctx];
    d.fb = (u32)(fr & 0x1FF) * 32; d.width = (u32)((fr >> 16) & 0x3F); d.fbmsk = (u32)(fr >> 32); d.fpsm = (fr >> 24) & 0x3F;
    d.z = (u32)(zb & 0x1FF) * 32;
    const u32 zpsm = (zb >> 24) & 15;
    d.zmax = zpsm == 0 ? 0xFFFFFFFFu : zpsm == 1 ? 0xFFFFFF : 0xFFFF;
    d.z16 = zpsm >= 2;
    d.sx0 = sc & 0x7FF; d.sx1 = (sc >> 16) & 0x7FF; d.sy0 = (sc >> 32) & 0x7FF; d.sy1 = (sc >> 48) & 0x7FF;
    d.fog = a & 0x20; d.fogcol = (u32)reg[0x3D] & 0xFFFFFF;
    d.gouraud = a & 8; d.tme = a & 0x10; d.aa = a & 0x80; d.abe = a & 0x40;
    d.pabe = reg[0x49] & 1; d.fba = reg[0x4A + ctx] & 1; d.clamp_colour = reg[0x46] & 1;
    d.ate = test & 1; d.atst = (test >> 1) & 7; d.aref = (test >> 4) & 255; d.afail = (test >> 12) & 3;
    d.date = (test >> 14) & 1; d.datm = (test >> 15) & 1;
    d.ztst = ((test >> 16) & 1) ? (int)((test >> 17) & 3) : 1;
    d.zwrite = !((zb >> 32) & 1) && ((test >> 16) & 1);
    d.ztest_on = d.ztst >= 2;
    d.f16 = is16(d.fpsm);
    d.fs = is16s(d.fpsm); d.zs = zpsm == 0xA;
    d.fz = (d.fpsm & 0x30) == 0x30;   // PSMZ frame: depth block order
    d.fcol = d.f16 ? (d.fs ? COLUMNS.s16[d.fz] : COLUMNS.c16[d.fz]) : COLUMNS.c32[d.fz];
    d.zcol = d.z16 ? (d.zs ? COLUMNS.s16[1] : COLUMNS.c16[1]) : COLUMNS.c32[1];
    d.a = al & 3; d.b = (al >> 2) & 3; d.c = (al >> 4) & 3; d.d = (al >> 6) & 3; d.fix = (al >> 32) & 255;
    if (d.tme) {
        const u64 t = reg[0x06 + ctx], cl = reg[0x08 + ctx], t1 = reg[0x14 + ctx], texa = reg[0x3B];
        d.tbase = t & 0x3FFF; d.twidth = (u32)((t >> 14) & 0x3F); d.tpsm = (t >> 20) & 0x3F;
        d.tw = 1 << std::min((int)((t >> 26) & 15), 10); d.th = 1 << std::min((int)((t >> 30) & 15), 10);
        d.tcc = (t >> 34) & 1; d.tfx = (t >> 35) & 3;
        d.wms = cl & 3; d.wmt = (cl >> 2) & 3;
        d.minu = (cl >> 4) & 1023; d.maxu = (cl >> 14) & 1023; d.minv = (cl >> 24) & 1023; d.maxv = (cl >> 34) & 1023;
        d.linear = (t1 >> 5) & 1;   // MMAG; mipmaps are not modelled
        d.ta0 = texa & 255; d.aem = (texa >> 15) & 1; d.ta1 = (texa >> 32) & 255;
        auto wrap = [](int mode, int size, int mn, int mx) -> GsDraw::Wrap {
            switch (mode) {
            case 0: return {INT32_MIN, INT32_MAX, size - 1, 0};
            case 1: return {0, size - 1, -1, 0};
            case 2: return {mn, std::max(mn, mx), -1, 0};
            default: return {INT32_MIN, INT32_MAX, mn, mx};
            }
        };
        d.wu = wrap(d.wms, d.tw, d.minu, d.maxu); d.wv = wrap(d.wmt, d.th, d.minv, d.maxv);
        d.tkind = d.tpsm == 0x13 ? TEX_8 : d.tpsm == 0x14 ? TEX_4 : is16(d.tpsm) ? TEX_16 : TEX_32;
        const bool eight = d.tpsm == 0x13 || d.tpsm == 0x1B, four = d.tpsm == 0x14 || d.tpsm == 0x24 || d.tpsm == 0x2C;
        if (eight || four) {   // load the CLUT once per primitive (CSM1 layout)
            const u32 cbp = (u32)((t >> 37) & 0x3FFF), cpsm = (t >> 51) & 15, csa = (u32)(t >> 56) & 31;
            GsCache& k = *cache;
            const u64 key = 1ull << 63 | cbp | (u64)cpsm << 14 | (u64)csa << 18 | (u64)eight << 23
                          | (cpsm < 2 ? 0 : (u64)d.aem << 24 | (u64)d.ta0 << 25 | (u64)d.ta1 << 33);
            GsCache::Clut* hit = nullptr;
            for (auto& e : k.clut) {
                if (e.key != key) continue;
                hit = &e;
                for (u32 p = e.first; p <= e.last; p++) if (k.written[p & 511] >= e.stamp) { hit = nullptr; e.key = 0; break; }
                break;
            }
            if (!hit) {
                if (raster && raster->busy) for (u32 p = cbp >> 5; p <= (cbp + 31) >> 5; p++) if (raster->written.has(p)) { raster->sync(); break; }
                if (vk && vk->pending()) {
                    GsPages clut;
                    for (u32 p = cbp >> 5; p <= (cbp + 31) >> 5; p++) clut.add(p);
                    vk_waited("nap bang mau", [&] { vk->acquire(const_cast<u32*>(vram.data()), clut, false); });
                }
                hit = &k.clut[k.next++ & 7];
                hit->key = key; hit->first = cbp >> 5; hit->last = (cbp + 31) >> 5;
                hit->stamp = ++k.stamp;   // any write from here on gets this stamp and invalidates the entry
                for (u32 i = 0; i < (eight ? 256u : 16u); i++) {
                    u32 x, y;
                    if (four) { x = (csa & 1) * 8 + i % 8; y = (csa / 2) * 2 + i / 8; }
                    else { const u32 p = (i & 0xE7) | ((i & 8) << 1) | ((i & 16) >> 1); x = p % 16; y = p / 16; }
                    u32 v;
                    if (cpsm < 2) v = vram[addr32(cbp, 1, x, y)];
                    else {
                        v = wide(((const u16*)vram.data())[addr16(cbp, 1, x, y, false, cpsm == 0xA)]);
                        v = (v & 0xFFFFFF) | ((v & 0x80000000u) ? d.ta1 << 24 : (d.aem && !(v & 0xFFFFFF)) ? 0 : d.ta0 << 24);
                    }
                    hit->pal[i] = v;
                }
                hit->hash = 1469598103934665603ull;   // FNV-1a of the contents: part of the decoded textures' key
                for (u32 i = 0; i < (eight ? 256u : 16u); i++) hit->hash = (hit->hash ^ hit->pal[i]) * 1099511628211ull;
            }
            d.pal = hit->pal; d.pal_hash = hit->hash;
        }
    }
    d.tmem = vram.data();
    return d.width != 0;
}

u32 Gs::sample(const GsDraw& d, float u, float v) const {
    switch (d.tkind) {
    case TEX_LIN: return filter<TEX_LIN>(vram.data(), d, u, v);
    case TEX_8: return filter<TEX_8>(d.tmem, d, u, v);
    case TEX_4: return filter<TEX_4>(d.tmem, d, u, v);
    case TEX_16: return filter<TEX_16>(d.tmem, d, u, v);
    default: return filter<TEX_32>(d.tmem, d, u, v);
    }
}

// Texture, tests, depth and blending for one pixel. frow / zrow are d.frow(y) / d.zrow(y).
// cover < 256 marks an anti-aliased edge pixel whose alpha is its coverage
template <int TK> PS2_INLINE void Gs::pixel(const GsDraw& d, u32 frow, u32 zrow, int x, u32 z, u32 c, float u, float v, int cover, int fg) {
    // Destination and depth tests do not depend on the source colour: reject before texturing
    u16* halves = (u16*)vram.data();
    const u32 at = (frow + d.fcol[x]) & (d.f16 ? 0x1FFFFF : 0xFFFFF);
    u32 dst = d.f16 ? wide(halves[at]) : vram[at];
    if (d.date && (d.fpsm & 0xF) != 1 && (int)(dst >> 31) != (int)d.datm) return;
    if (d.ztst == 0) return;
    z = std::min(z, d.zmax);
    u32 za = 0;
    if (d.ztest_on || d.zwrite) {
        za = (zrow + d.zcol[x]) & (d.z16 ? 0x1FFFFF : 0xFFFFF);
        const u32 old = d.z16 ? halves[za] : vram[za] & d.zmax;
        if (d.ztest_on && (d.ztst == 2 ? z < old : z <= old)) return;
    }
    if (TK == PIX_ANY ? d.tme : TK != PIX_FLAT) {
        u32 t;
        if constexpr (TK >= 0) t = filter<TK>(d.tmem, d, u, v);
        else t = sample(d, u, v);
        const int va = c >> 24, ta = t >> 24;
        u32 out = t;
        if (d.tfx != 1) {   // modulate, highlight: min(255, (texel * vertex >> 7) [+ vertex alpha])
            const __m128i zero = _mm_setzero_si128();
            __m128i m = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)t), zero), _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)c), zero));
            m = _mm_srli_epi16(m, 7);
            if (d.tfx >= 2) m = _mm_add_epi16(m, _mm_set1_epi16((short)va));
            out = (u32)_mm_cvtsi128_si32(_mm_packus_epi16(m, m));
        }
        const int oa = !d.tcc ? va : d.tfx == 0 ? std::min(255, (ta * va) >> 7) : d.tfx == 2 ? std::min(255, ta + va) : ta;
        c = (out & 0xFFFFFF) | ((u32)oa << 24);
    }
    if (d.fog) {   // mix towards FOGCOL: F = 255 keeps the pixel, F = 0 is all fog; alpha is not touched
        const __m128i zero = _mm_setzero_si128();
        auto wide8 = [&](u32 n) { return _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)n), zero); };
        __m128i m = _mm_add_epi16(_mm_mullo_epi16(wide8(c), _mm_set1_epi16((short)fg)), _mm_mullo_epi16(wide8(d.fogcol), _mm_set1_epi16((short)(255 - fg))));
        m = _mm_srli_epi16(_mm_add_epi16(m, _mm_set1_epi16(255)), 8);
        c = (c & 0xFF000000) | ((u32)_mm_cvtsi128_si32(_mm_packus_epi16(m, m)) & 0xFFFFFF);
    }
    bool write_fb = true, write_z = d.zwrite, keep_alpha = false;
    if (d.ate) {
        const int sa = c >> 24, ref = d.aref, m = d.atst;
        const bool pass = m == 1 || (m == 2 && sa < ref) || (m == 3 && sa <= ref) || (m == 4 && sa == ref) ||
                          (m == 5 && sa >= ref) || (m == 6 && sa > ref) || (m == 7 && sa != ref);
        if (!pass) {
            if (d.afail == 0) return;
            if (d.afail == 1) write_z = false; else if (d.afail == 2) write_fb = false; else { write_z = false; keep_alpha = true; }
        }
    }
    if (write_z) {
        if (d.z16) halves[za] = (u16)z;
        else vram[za] = (vram[za] & ~d.zmax) | z;
    }
    if (!write_fb) return;
    if ((d.fpsm & 0xF) == 1) { dst = (dst & 0xFFFFFF) | 0x80000000u; keep_alpha = true; }   // 24-bit: destination alpha reads as 1.0
    const bool aa_blend = d.aa && cover < 256;
    if (aa_blend) c = (c & 0xFFFFFF) | ((u32)(cover >> 1) << 24);
    if ((d.abe || aa_blend) && !(d.pabe && !(c >> 31))) {   // ((A - B) * C >> 7) + D
        const int f = d.c == 0 ? (int)(c >> 24) : d.c == 1 ? (int)(dst >> 24) : d.fix;
        const __m128i zero = _mm_setzero_si128();
        auto widen = [&](u32 n) { return _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)n), zero), zero); };
        const __m128i cs = widen(c), cd = widen(dst);
        auto term = [&](int s) { return s == 0 ? cs : s == 1 ? cd : zero; };
        // madd multiplies the low halves as signed 16-bit and adds high * 0: a 32-bit product of diff and f
        __m128i r = _mm_madd_epi16(_mm_sub_epi32(term(d.a), term(d.b)), _mm_set1_epi32(f));
        r = _mm_add_epi32(_mm_srai_epi32(r, 7), term(d.d));
        if (!d.clamp_colour) r = _mm_and_si128(r, _mm_set1_epi32(255));
        r = _mm_packs_epi32(r, r);
        c = (c & 0xFF000000) | ((u32)_mm_cvtsi128_si32(_mm_packus_epi16(r, r)) & 0xFFFFFF);
    }
    if (d.fba) c |= 0x80000000u;
    const u32 m = d.fbmsk | (keep_alpha ? 0xFF000000u : 0);
    if (d.f16) halves[at] = narrow((dst & m) | (c & ~m));
    else vram[at] = (vram[at] & m) | (c & ~m);
}

void Gs::vertex(u32 xy, u32 z, bool kick) {
    const u32 prim = reg[0] & 7, a = attr(), ctx = (a >> 9) & 1;
    const u64 off = reg[0x18 + ctx], tex = reg[0x06 + ctx];
    V v{(int)(xy & 0xFFFF) - (int)(off & 0xFFFF), (int)(xy >> 16) - (int)((off >> 32) & 0xFFFF), z, (u32)reg[1], 0, 0, 1, sys->fogv};
    if (a & 0x100) { v.s = (reg[3] & 0x3FFF) / 16.0f; v.t = ((reg[3] >> 16) & 0x3FFF) / 16.0f; }
    else {
        u32 sb = (u32)reg[2], tb = (u32)(reg[2] >> 32), qb = (u32)(reg[1] >> 32);
        std::memcpy(&v.s, &sb, 4); std::memcpy(&v.t, &tb, 4); std::memcpy(&v.q, &qb, 4);
        v.s *= (float)(1 << std::min((int)((tex >> 26) & 15), 10)); v.t *= (float)(1 << std::min((int)((tex >> 30) & 15), 10));
        if (!(std::fabs(v.q) > 1e-30f)) v.q = 1;
    }
    const int need = prim == 0 ? 1 : (prim == 1 || prim == 2 || prim == 6) ? 2 : 3;
    if (vn == need) {   // strips and fans keep earlier vertices
        if (prim == 4 || prim == 2) vq[0] = vq[1];
        if (prim == 4 || prim == 5) vq[1] = vq[2];
        vn--;
    }
    vq[vn++] = v;
    if (vn < need) return;
    if (kick && prim != 7) draw((int)prim);
    if (prim == 0 || prim == 1 || prim == 3 || prim == 6) vn = 0;
}

template <class F> static void by_kind(const GsDraw& d, const F& f) {
    if (!d.tme) return f(std::integral_constant<int, PIX_FLAT>{});
    switch (d.tkind) {
    case TEX_LIN: return f(std::integral_constant<int, TEX_LIN>{});
    case TEX_8: return f(std::integral_constant<int, TEX_8>{});
    case TEX_4: return f(std::integral_constant<int, TEX_4>{});
    case TEX_16: return f(std::integral_constant<int, TEX_16>{});
    default: return f(std::integral_constant<int, TEX_32>{});
    }
}

void Gs::draw(int type) {
    struct Capture {   // F9: total time in draw(), and triangles larger than the screen
        Gs& g; bool on; std::chrono::steady_clock::time_point t;
        ~Capture() { if (on) g.sys->cap_draw_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count(); }
    } cap{*this, capture > 0, capture > 0 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}};
    if (cap.on && type >= 3 && type <= 5) note_triangle(type);
    prims++;
    const Ticks timing(sys->prof_gs);
    GsDraw d;
    if (!setup(d)) return;
    {   // note which pages this primitive can write, for the palette cache
        const int used = type == 0 ? 1 : type <= 2 || type == 6 ? 2 : 3;
        int left = vq[0].x, right = vq[0].x, up = vq[0].y, down = vq[0].y;
        for (int k = 1; k < used; k++) {
            left = std::min(left, vq[k].x); right = std::max(right, vq[k].x);
            up = std::min(up, vq[k].y); down = std::max(down, vq[k].y);
        }
        const int x1 = std::min((right >> 4) + 2, d.sx1), y0 = std::max((up >> 4) - 1, d.sy0), y1 = std::min((down >> 4) + 2, d.sy1);
        if ((left >> 4) - 1 <= x1 && y0 <= y1) {
            // Which field this buffer is drawn for. The two are half a line apart, so the fraction of the vertical
            // offset is below 8/16 for one and not for the other (0 and 8, or GT4's 4 and 12). Large textured
            // draws decide: GT4 draws its text and clears at 8/16 whatever the field.
            const u32 octx = (attr() >> 9) & 1;
            const u64 area = (u64)(std::max(x1 - std::max(left >> 4, d.sx0), 0) + 1) * (u64)(y1 - y0 + 1);
            votes[reg[0x4C + octx] & 511][((reg[0x18 + octx] >> 32) & 15) >= 8] += d.tme ? area : 1;
            auto mark = [&](u32 base, bool half) {
                const int shift = half ? 6 : 5;
                cache->touch((base >> 5) + (y0 >> shift) * d.width, (base >> 5) + (y1 >> shift) * d.width + (std::max(x1, 0) >> 6) + 1);
            };
            mark(d.fb, d.f16);
            if (d.zwrite) mark(d.z, d.z16);
            if (d.tme) {   // texturing from memory this primitive writes: rows must be drawn in order, on one thread
                const u32 psm = d.tpsm;
                const bool idx8 = psm == 0x13, idx4 = psm == 0x14;
                const int ph = idx4 ? 7 : (idx8 || is16(psm)) ? 6 : 5;   // log2 of the page height
                const u32 wide_pages = std::max<u32>(1, (idx8 || idx4) ? d.twidth >> 1 : d.twidth);
                const u32 first = d.tbase, last = d.tbase + ((((u32)d.th - 1) >> ph) + 1) * wide_pages * 32;
                auto hits = [&](u32 base, bool half) {
                    const int shift = half ? 6 : 5;
                    return first < base + ((y1 >> shift) + 1) * d.width * 32 && last > base + (y0 >> shift) * d.width * 32;
                };
                d.feedback = hits(d.fb, d.f16) || (d.zwrite && hits(d.z, d.z16));
            }
        }
    }
    const u32 ctx = (attr() >> 9) & 1;
    if (capture > 0) {
        const u64 t = d.tme ? reg[0x06 + ctx] : 0;
        char line[256];
        std::snprintf(line, sizeof line, "DRAW prim=%d FRAME fbp=%03X fbw=%u psm=%02X msk=%08X ZBUF zbp=%03X psm=%X write=%d test=%llX alpha=%llX abe=%d "
                      "TEX tbp=%04X tbw=%u psm=%02X %ux%u cbp=%04X feedback=%d",
                      type, d.fb / 32, d.width, d.fpsm, d.fbmsk, d.z / 32, (unsigned)((reg[0x4E + ctx] >> 24) & 15), (int)d.zwrite,
                      (unsigned long long)reg[0x47 + ctx], (unsigned long long)reg[0x42 + ctx], (int)d.abe,
                      (unsigned)(t & 0x3FFF), (unsigned)((t >> 14) & 0x3F), (unsigned)((t >> 20) & 0x3F),
                      d.tme ? d.tw : 0, d.tme ? d.th : 0, (unsigned)((t >> 37) & 0x3FFF), (int)d.feedback);
        report[line]++;
    }
    const bool uv = attr() & 0x100;

    if (vk && !vk->failed && (type >= 3 ? vk_draw(d, type, uv) : vk_line(d, type, uv))) return;
    if (vk) vk->cpu_prims++;
    if (!vk && raster && type >= 3 && !d.feedback && enqueue(d, type, uv)) return;
    // points, lines, feedback effects and aliasing buffers are drawn here, in order
    if (vk) vk_waited("ve bu bang CPU", [&] { vk_before_cpu_draw(d, type); });
    else sync();
    // The GS reads textures through a page cache, so a draw that textures from its own target (colour
    // filters, blur) does not see the pixels it has just written. Reading VRAM directly smears them
    // across the screen, so such a draw reads from a copy taken before it.
    if (d.feedback && d.tme) {
        snapshot(d, type, uv); d.tmem = snap.data();
        // texels come from the copy now, so rows can be shared between threads as long as no two rows share memory
        const u32 rows = ((u32)(d.sy1 >> 5) + 1) * d.width * 32;
        const bool apart = (d.fb > d.z ? d.fb - d.z : d.z - d.fb) >= rows;
        if (!d.zwrite && (!d.ztest_on || apart) && d.sx1 < (int)d.width * 64) d.feedback = false;
    }
    std::shared_ptr<GsTexture> hold;
    prepare_jit(d, type, uv, hold);   // feedback draws read the snapshot, so they can use generated code too
    if (type >= 3) d.serial = rows_share_memory(d, type);
    raster_prim(d, type, vq, uv, 0, 1);
}

// PSMCT32 / 24 (and Z32 / Z24): an 8x8 block is 64 consecutive words, two texel rows in every run of 16,
// so a whole block converts with SSE2 instead of one table look-up and format test per texel
static void decode_block32(const u32* vram, const GsDraw& d, int stride, int x, int y, u32* to) {
    const u32 page = (d.tbase >> 5) + (y >> 5) * d.twidth + (x >> 6);
    const u32 block = (d.tbase & 31) + (BLOCK32[(y >> 3) & 3][(x >> 3) & 7] ^ (d.tpsm >= 0x30 ? 24 : 0));
    const __m128i* src = reinterpret_cast<const __m128i*>(vram + (((page * 32 + block) * 64) & 0xFFFFF));
    const bool rgb24 = (d.tpsm & 0xF) == 1;
    const __m128i colour = _mm_set1_epi32(0xFFFFFF), alpha = _mm_set1_epi32((int)((u32)d.ta0 << 24)), zero = _mm_setzero_si128();
    auto put = [&](u32* at, __m128i v) {
        if (rgb24) {
            v = _mm_and_si128(v, colour);
            v = _mm_or_si128(v, d.aem ? _mm_andnot_si128(_mm_cmpeq_epi32(v, zero), alpha) : alpha);
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(at), v);
    };
    u32* out = to + (size_t)y * stride + x;
    for (int pair = 0; pair < 4; pair++, src += 4, out += 2 * stride) {
        const __m128i a = _mm_loadu_si128(src), b = _mm_loadu_si128(src + 1), c = _mm_loadu_si128(src + 2), e = _mm_loadu_si128(src + 3);
        put(out, _mm_unpacklo_epi64(a, b)); put(out + 4, _mm_unpacklo_epi64(c, e));
        put(out + stride, _mm_unpackhi_epi64(a, b)); put(out + stride + 4, _mm_unpackhi_epi64(c, e));
    }
}

// Texels [ua, ub] x [va, vb] one at a time. K is a parameter of this function, not a
// constant local to a generic lambda: MSVC cannot use the latter inside a nested lambda.
template <int K> static void decode_plain(const GsDraw& d, int stride, int ua, int va, int ub, int vb, u32* to) {
    for (int v = va; v <= vb; v++) {
        const u32 row = tex_row<K>(d, v);
        u32* const out = to + (size_t)v * stride;
        for (int u = ua; u <= ub; u++) out[u] = texel<K>(d.tmem, d, row, u, v);
    }
}

void Gs::decode_texture(const GsDraw& d, int stride, int x0, int y0, int x1, int y1, u32* to) const {
    auto go = [&](auto kind) {
        constexpr int K = decltype(kind)::value;
        if constexpr (K != PIX_FLAT) {   // an untextured draw has nothing to decode
            if (K == TEX_32 && ((d.tpsm & ~0x30u) == 0 || (d.tpsm & ~0x30u) == 1)) {
                for (int by = y0 & ~7; by <= y1; by += 8)
                    for (int bx = x0 & ~7; bx <= x1; bx += 8) {
                        if (bx >= x0 && by >= y0 && bx + 7 <= x1 && by + 7 <= y1) decode_block32(d.tmem, d, stride, bx, by, to);
                        else decode_plain<decltype(kind)::value>(d, stride, std::max(bx, x0), std::max(by, y0), std::min(bx + 7, x1), std::min(by + 7, y1), to);
                    }
            } else decode_plain<decltype(kind)::value>(d, stride, x0, y0, x1, y1, to);
        }
    };
    by_kind(d, go);
}

// Pages of a frame or depth buffer that a rectangle of pixels falls in
static void area_pages(GsPages& p, const GsDraw& d, u32 base, bool half, int x0, int y0, int x1, int y1) {
    const int ph = half ? 6 : 5;
    for (int row = y0 >> ph; row <= y1 >> ph; row++)
        for (int c = x0 >> 6; c <= x1 >> 6; c++) p.add((base >> 5) + row * d.width + c);
}
// Size of the part of the texture the wrap modes can reach, and the pages it is stored in
static void texture_pages(const GsDraw& d, int& tex_w, int& tex_h, GsPages& in) {
    const bool idx = d.tpsm == 0x13 || d.tpsm == 0x14;
    const int pw = idx ? 7 : 6, ph = d.tpsm == 0x14 ? 7 : (d.tpsm == 0x13 || is16(d.tpsm)) ? 6 : 5;
    const u32 across = std::max<u32>(1, idx ? d.twidth >> 1 : d.twidth);
    auto last = [](int mode, int size, int mn, int mx) { return mode < 2 ? size - 1 : mode == 2 ? std::max(mn, mx) : mn | mx; };
    tex_w = last(d.wms, d.tw, d.minu, d.maxu) + 1; tex_h = last(d.wmt, d.th, d.minv, d.maxv) + 1;
    const int cols = (tex_w - 1) >> pw, rows = (tex_h - 1) >> ph;
    for (int row = 0; row <= rows; row++)
        for (int c = 0; c <= cols; c++) {
            const u32 p = (d.tbase >> 5) + row * across + c;
            in.add(p); if (d.tbase & 31) in.add(p + 1);
        }
}

// Texels a primitive can sample (first u, last u, first v, last v), one wider each way for the bilinear filter.
// Perspective coordinates stay inside the hull of the vertex ratios while every q is positive.
static void sample_rect(const GsDraw& d, const Gs::V* vq, int type, bool uv, int (&rect)[4]) {
    const int used = type == 0 ? 1 : type <= 2 || type == 6 ? 2 : 3;
    float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
    bool bounded = true;
    for (int k = 0; k < used; k++) {
        const Gs::V& p = vq[k];
        const float q = uv ? 1 : type == 6 ? vq[1].q : p.q;
        if (!(q > 0)) { bounded = false; break; }
        if (!std::isfinite(p.s / q) || !std::isfinite(p.t / q)) { bounded = false; break; }
        u0 = std::min(u0, p.s / q); u1 = std::max(u1, p.s / q);
        v0 = std::min(v0, p.t / q); v1 = std::max(v1, p.t / q);
    }
    // texel range of one axis, one texel wider for the bilinear filter
    auto range = [&](float lo, float hi, int mode, int size, int mn, int mx, int& from, int& to) {
        const bool known = bounded && lo > -4096 && hi < 4096;
        // unknown means anything the wrap mode can produce: a region clamp may reach past the texture's size
        from = known ? (int)std::floor(lo) - 1 : -0x10000; to = known ? (int)std::floor(hi) + 2 : 0x10000;
        if (mode == 1) { from = std::clamp(from, 0, size - 1); to = std::clamp(to, 0, size - 1); }
        else if (mode == 2) { const int top = std::max(mn, mx); from = std::clamp(from, mn, top); to = std::clamp(to, mn, top); }
        else if (mode == 3) { from = 0; to = mn | mx; }
        else if (from < 0 || to >= size) { from = 0; to = size - 1; }   // repeats
    };
    int ua, ub, va, vb;
    range(u0, u1, d.wms, d.tw, d.minu, d.maxu, ua, ub);
    range(v0, v1, d.wmt, d.th, d.minv, d.maxv, va, vb);
    rect[0] = ua; rect[1] = ub; rect[2] = va; rect[3] = vb;
}

// The pages of the texels a primitive can actually sample. A texture is often declared far larger than the part one
// draw uses (the BIOS declares 1024x1024 for a screen copy); taking all of it makes unrelated buffers look shared.
static void sampled_pages(const GsDraw& d, const Gs::V* vq, int type, bool uv, GsPages& in) {
    // lines and antialiased edges may reach a little outside their corners: keep the whole texture for them
    if (type <= 2 || d.aa) { int w, h; texture_pages(d, w, h, in); return; }
    int rect[4];
    sample_rect(d, vq, type, uv, rect);
    const bool idx = d.tpsm == 0x13 || d.tpsm == 0x14;
    const int pw = idx ? 7 : 6, ph = d.tpsm == 0x14 ? 7 : (d.tpsm == 0x13 || is16(d.tpsm)) ? 6 : 5;
    const u32 across = std::max<u32>(1, idx ? d.twidth >> 1 : d.twidth);
    for (int row = rect[2] >> ph; row <= rect[3] >> ph; row++)
        for (int c = rect[0] >> pw; c <= rect[1] >> pw; c++) {
            const u32 p = (d.tbase >> 5) + row * across + c;
            in.add(p); if (d.tbase & 31) in.add(p + 1);
        }
}

// The same for a sprite drawn by the GPU, whose texels are known exactly: u from the first and last column (the very
// values the shader gets), v from the first and last row with the shader's arithmetic. The wider guess above would
// make a sprite that starts at texel 0 of a repeating texture look as if it read the far edge as well.
static void sprite_pages(const GsDraw& d, float u0, float u1, float v0, float v1, GsPages& in) {
    struct Spans { int n, from[2], to[2]; };
    auto axis = [&](float a, float b, int mode, int size, int mn, int mx) {
        if (a > b) std::swap(a, b);
        if (d.linear) { a -= 0.5f; b -= 0.5f; }
        if (!(a > -30000.0f && b < 30000.0f)) { a = -30000.0f; b = 30000.0f; }
        int lo = (int)std::floor(a), hi = (int)std::floor(b);
        if (d.linear && (b - (float)hi) * 16.0f >= 1.0f) hi++;   // the next texel only counts with a weight above zero
        if (mode == 1) return Spans{1, {std::clamp(lo, 0, size - 1)}, {std::clamp(hi, 0, size - 1)}};
        if (mode == 2) { const int top = std::max(mn, mx); return Spans{1, {std::clamp(lo, mn, top)}, {std::clamp(hi, mn, top)}}; }
        if (mode == 3) return Spans{1, {0}, {mn | mx}};
        if (hi - lo + 1 >= size) return Spans{1, {0}, {size - 1}};
        const int from = lo & (size - 1), to = hi & (size - 1);
        if (from <= to) return Spans{1, {from}, {to}};
        return Spans{2, {from, 0}, {size - 1, to}};
    };
    const Spans u = axis(u0, u1, d.wms, d.tw, d.minu, d.maxu), v = axis(v0, v1, d.wmt, d.th, d.minv, d.maxv);
    const bool idx = d.tpsm == 0x13 || d.tpsm == 0x14;
    const int pw = idx ? 7 : 6, ph = d.tpsm == 0x14 ? 7 : (d.tpsm == 0x13 || is16(d.tpsm)) ? 6 : 5;
    const u32 across = std::max<u32>(1, idx ? d.twidth >> 1 : d.twidth);
    for (int i = 0; i < v.n; i++)
        for (int j = 0; j < u.n; j++)
            for (int row = v.from[i] >> ph; row <= v.to[i] >> ph; row++)
                for (int c = u.from[j] >> pw; c <= u.to[j] >> pw; c++) {
                    const u32 p = (d.tbase >> 5) + row * across + c;
                    in.add(p); if (d.tbase & 31) in.add(p + 1);
                }
}

// The decoded copy of the texture this draw samples; empty if it is too large to be worth decoding
std::shared_ptr<GsTexture> Gs::cached_texture(const GsDraw& d, int tex_w, int tex_h, const GsPages& in, size_t covered, int type, bool uv) {
    const bool eight = d.tpsm == 0x13 || d.tpsm == 0x1B, four = d.tpsm == 0x14 || d.tpsm == 0x24 || d.tpsm == 0x2C;
    u64 colours = 0;   // palette contents, or the alpha expansion of 16 / 24-bit texels
    if (eight || four) colours = d.pal_hash;
    else colours = (u64)d.ta0 | (u64)d.ta1 << 8 | (u64)d.aem << 16;
    const std::array<u64, 3> key{(u64)d.tbase | (u64)d.twidth << 16 | (u64)d.tpsm << 24, (u64)tex_w | (u64)tex_h << 32, colours};
    GsCache& k = *cache;
    std::shared_ptr<GsTexture> tex;
    auto found = k.textures.find(key);
    if (found != k.textures.end()) {
        tex = found->second;
        for (u32 w = 0; w < 8 && tex; w++)
            for (u32 p = w * 64, bits = 0; p < w * 64 + 64 && (in.bit[w] >> bits); p++, bits++)
                if (((in.bit[w] >> bits) & 1) && k.written[p] >= tex->stamp) { tex.reset(); break; }
    }
    if (!tex) {
        const size_t size = (size_t)tex_w * tex_h;
        // Not worth decoding a large texture for a handful of pixels, unless many primitives add up to enough of
        // them: text and screen effects draw thousands of small pieces from one big texture
        size_t total = covered;
        if (size > 65536 && size > covered * 16) {
            if (k.wanted.size() > 1024) k.wanted.clear();
            GsCache::Demand& want = k.wanted[key];
            bool stale = want.stamp == 0;
            for (u32 p = 0; p < 512 && !stale; p++) stale = in.has(p) && k.written[p] >= want.stamp;
            if (stale) want = {++k.stamp, 0};
            total = want.covered += covered;
        }
        if (size <= 65536 || size <= total * 16) {
            k.wanted.erase(key);
            if (raster && raster->busy && in.hits(raster->written)) raster->sync();
            if (k.texels > (16u << 20)) { k.textures.clear(); k.texels = 0; }
            tex = std::make_shared<GsTexture>();
            tex->stamp = ++k.stamp;
            tex->px.resize(size);
            tex->have.assign((tex_h + 31) / 32, 0);
            auto& slot = k.textures[key];
            if (slot) k.texels -= slot->px.size();
            slot = tex; k.texels += size;
        }
    }
    if (tex) {   // decode only the tiles this primitive can sample and no earlier one has
        int r[4];
        sample_rect(d, vq, type, uv, r);
        const int u0 = std::clamp(r[0], 0, tex_w - 1) / 32, u1 = std::clamp(r[1], 0, tex_w - 1) / 32;
        const int v0 = std::clamp(r[2], 0, tex_h - 1) / 32, v1 = std::clamp(r[3], 0, tex_h - 1) / 32;
        for (int ty = v0; ty <= v1; ty++)
            for (int tx = u0; tx <= u1; tx++) {
                if ((tex->have[ty] >> tx) & 1) continue;
                int end = tx;   // decode a run of missing tiles at once
                while (end < u1 && !((tex->have[ty] >> (end + 1)) & 1)) end++;
                for (int b = tx; b <= end; b++) tex->have[ty] |= 1ull << b;
                decode_texture(d, tex_w, tx * 32, ty * 32, std::min(end * 32 + 31, tex_w - 1), std::min(ty * 32 + 31, tex_h - 1), tex->px.data());
                tx = end;
            }
    }
    return tex;
}

void* Gs::span_fn(const GsDraw& d, int type, bool uv) {
    // 16-bit frame or depth buffers, points and lines are not generated yet
    if (!use_jit || type < 3 || d.f16 || d.ztst == 0 || (d.z16 && (d.ztest_on || d.zwrite))) return nullptr;
    // setting up a generated span costs more than a few pixels: tiny primitives stay in C++
    const int used = type == 6 ? 2 : 3;
    int l = vq[0].x, r = vq[0].x, t = vq[0].y, b = vq[0].y;
    for (int k = 1; k < used; k++) { l = std::min(l, vq[k].x); r = std::max(r, vq[k].x); t = std::min(t, vq[k].y); b = std::max(b, vq[k].y); }
    if ((long long)(((r - l) >> 4) + 1) * (((b - t) >> 4) + 1) < jit_min_area) return nullptr;
    if (!jit) jit = std::make_shared<GsJit>();
    if (!jit->usable()) return nullptr;
    if (jit->full()) { sync(); jit->flush(); }   // queued jobs hold pointers into the code
    GsKey k;
    k.sprite = type == 6; k.tme = d.tme; k.fog = d.fog;
    k.gouraud = type != 6 && d.gouraud;
    if (d.tme) { k.linear = d.linear; k.fst = type != 6 && uv; k.tfx = d.tfx; k.tcc = d.tcc; }
    k.date = d.date && (d.fpsm & 0xF) != 1; k.datm = k.date && d.datm;
    k.ztest = d.ztest_on; k.zgreater = d.ztest_on && d.ztst == 3; k.zwrite = d.zwrite;
    if (d.ate && d.atst != 1) { k.ate = 1; k.atst = d.atst; k.afail = d.afail; }
    if (d.abe) {
        k.abe = 1; k.a = std::min(d.a, 2); k.b = std::min(d.b, 2); k.c = std::min(d.c, 2); k.d = std::min(d.d, 2);
        k.pabe = d.pabe; k.clamp = d.clamp_colour;
    }
    k.fba = d.fba; k.f24 = (d.fpsm & 0xF) == 1;
    k.nodst = !d.abe && !k.date && !k.f24 && !d.fbmsk && !(k.ate && k.afail == 3);
    const GsSpanFn fn = jit->get(k);
    if (fn) jit_prims++;
    return reinterpret_cast<void*>(fn);
}

// For a draw on the emulation thread. Generated code works on 8 pixels at once, so it is only used where no pixel
// can depend on an earlier one: frame, depth and texture pages all apart, and no wrap into the next page row.
void Gs::prepare_jit(GsDraw& d, int type, bool uv, std::shared_ptr<GsTexture>& hold) {
    if (!use_jit || type < 3) return;
    const int used = type == 6 ? 2 : 3;
    int l = vq[0].x, r = vq[0].x, t = vq[0].y, b = vq[0].y;
    for (int k = 1; k < used; k++) { l = std::min(l, vq[k].x); r = std::max(r, vq[k].x); t = std::min(t, vq[k].y); b = std::max(b, vq[k].y); }
    const int x0 = std::max({(l + 15) >> 4, d.sx0, 0}), x1 = std::min((r + 15) >> 4, d.sx1);
    const int y0 = std::max({(t + 15) >> 4, d.sy0, 0}), y1 = std::min((b + 15) >> 4, d.sy1);
    if (x0 > x1 || y0 > y1 || x1 >= (int)d.width * 64) return;
    if ((long long)(x1 - x0 + 1) * (y1 - y0 + 1) < jit_min_area) return;
    GsPages out, depth, in;
    area_pages(out, d, d.fb, d.f16, x0, y0, x1, y1);
    if (d.ztest_on || d.zwrite) area_pages(depth, d, d.z, d.z16, x0, y0, x1, y1);
    if (out.hits(depth)) return;
    out.merge(depth);
    int tex_w = 0, tex_h = 0;
    const bool copied = d.tme && d.tmem != vram.data();   // texels come from snapshot(): output cannot change them
    if (d.tme) {
        texture_pages(d, tex_w, tex_h, in);
        if (!copied && out.hits(in)) return;
    }
    void* const fn = span_fn(d, type, uv);
    if (!fn) return;
    if (d.tme) {
        const size_t covered = (size_t)(x1 - x0 + 1) * (y1 - y0 + 1);
        if (copied) {
            // Decode only what this draw can sample. The copy is not cached: the draw overwrites its own source
            const int ua = std::clamp(snap_rect[0], 0, tex_w - 1), ub = std::clamp(snap_rect[1], 0, tex_w - 1);
            const int va = std::clamp(snap_rect[2], 0, tex_h - 1), vb = std::clamp(snap_rect[3], 0, tex_h - 1);
            const size_t area = (size_t)(ub - ua + 1) * (vb - va + 1);
            if (area > covered * 8) return;   // decoding would cost more than drawing in C++
            hold = cache->scratch;
            if (hold->px.size() < (size_t)tex_w * tex_h) hold->px.resize((size_t)tex_w * tex_h);
            decode_texture(d, tex_w, ua, va, ub, vb, hold->px.data());
        } else hold = cached_texture(d, tex_w, tex_h, in, covered, type, uv);
        if (!hold) return;
        d.tkind = TEX_LIN; d.lin = hold->px.data(); d.lw = tex_w;
    }
    d.jit = reinterpret_cast<GsSpanFn>(fn);
}

// True if two rows of this triangle or sprite can touch the same memory: it is wider than its buffer (and wraps into
// the next page row), or the frame and depth buffers overlap. Such rows must not be drawn on different threads.
bool Gs::rows_share_memory(const GsDraw& d, int type) const {
    const int used = type == 6 ? 2 : 3;
    int l = vq[0].x, r = vq[0].x, t = vq[0].y, b = vq[0].y;
    for (int k = 1; k < used; k++) { l = std::min(l, vq[k].x); r = std::max(r, vq[k].x); t = std::min(t, vq[k].y); b = std::max(b, vq[k].y); }
    const int x0 = std::max({(l + 15) >> 4, d.sx0, 0}), x1 = std::min((r + 15) >> 4, d.sx1);
    const int y0 = std::max({(t + 15) >> 4, d.sy0, 0}), y1 = std::min((b + 15) >> 4, d.sy1);
    if (x0 > x1 || y0 > y1) return false;
    if (x1 >= (int)d.width * 64) return true;
    if (!d.ztest_on && !d.zwrite) return false;
    GsPages frame, depth;
    area_pages(frame, d, d.fb, d.f16, x0, y0, x1, y1);
    area_pages(depth, d, d.z, d.z16, x0, y0, x1, y1);
    return frame.hits(depth);
}

// The CPU is about to draw a primitive the GPU cannot: wait only for the pages this one reads or writes
void Gs::vk_before_cpu_draw(const GsDraw& d, int type) {
    const int used = type == 0 ? 1 : type <= 2 || type == 6 ? 2 : 3;
    int l = vq[0].x, r = vq[0].x, t = vq[0].y, b = vq[0].y;
    for (int k = 1; k < used; k++) { l = std::min(l, vq[k].x); r = std::max(r, vq[k].x); t = std::min(t, vq[k].y); b = std::max(b, vq[k].y); }
    // a pixel wider than the primitive on every side: rounding and antialiased lines
    const int x0 = std::max({(l >> 4) - 1, d.sx0, 0}), x1 = std::min((r >> 4) + 2, d.sx1);
    const int y0 = std::max({(t >> 4) - 1, d.sy0, 0}), y1 = std::min((b >> 4) + 2, d.sy1);
    GsPages writes, reads;
    if (x0 <= x1 && y0 <= y1) {
        area_pages(writes, d, d.fb, d.f16, x0, y0, x1, y1);
        if (d.ztest_on || d.zwrite) area_pages(d.zwrite ? writes : reads, d, d.z, d.z16, x0, y0, x1, y1);
    }
    if (d.tme) sampled_pages(d, vq, type, attr() & 0x100, reads);
    vk->acquire(vram.data(), writes, true);
    vk->acquire(vram.data(), reads, false);
}
// Queues a triangle or sprite for the worker threads. False if it cannot be split into bands safely.
bool Gs::enqueue(const GsDraw& d, int type, bool uv) {
    const int used = type == 6 ? 2 : 3;
    int l = vq[0].x, r = vq[0].x, t = vq[0].y, b = vq[0].y;
    for (int k = 1; k < used; k++) { l = std::min(l, vq[k].x); r = std::max(r, vq[k].x); t = std::min(t, vq[k].y); b = std::max(b, vq[k].y); }
    const int x0 = std::max({(l + 15) >> 4, d.sx0, 0}), x1 = std::min((r + 15) >> 4, d.sx1);
    const int y0 = std::max({(t + 15) >> 4, d.sy0, 0}), y1 = std::min((b + 15) >> 4, d.sy1);
    if (x0 > x1 || y0 > y1) return true;   // nothing to draw
    if (x1 >= (int)d.width * 64) return false;   // wraps into the next page row: two rows would share memory

    GsPages out, depth, in;
    area_pages(out, d, d.fb, d.f16, x0, y0, x1, y1);
    if (d.ztest_on || d.zwrite) area_pages(depth, d, d.z, d.z16, x0, y0, x1, y1);
    if (out.hits(depth)) return false;
    const GsPages frame = out;
    out.merge(depth);
    int tex_w = 0, tex_h = 0;
    if (d.tme) {
        texture_pages(d, tex_w, tex_h, in);
        if (out.hits(in)) return false;
    }

    GsRaster& q = *raster;
    const u64 k0 = (u64)d.fb | (u64)d.z << 16 | (u64)d.width << 32 | (u64)d.fpsm << 40, k1 = (u64)d.z16 | (u64)d.zs << 1;
    // Within one layout (frame, depth, width, formats) a byte belongs to one band. Pages written under an earlier
    // layout stay off limits until the queue drains, however many layout changes happen in between.
    std::shared_ptr<GsTexture> tex;
    if (d.tme) {
        tex = cached_texture(d, tex_w, tex_h, in, (size_t)(x1 - x0 + 1) * (y1 - y0 + 1), type, uv);
        if (tex) in = GsPages{};   // the workers no longer read these pages
    }
    const GsSpanFn fn = !d.tme || tex ? reinterpret_cast<GsSpanFn>(span_fn(d, type, uv)) : nullptr;
    if (q.busy && (k0 != q.key[0] || k1 != q.key[1])) q.older.merge(q.written);
    if (q.busy && (in.hits(q.written) || out.hits(q.read) || out.hits(q.older) || frame.hits(q.zbuf) || depth.hits(q.colour))) q.sync();
    GsRaster::Job& j = q.slot();
    j.d = d; j.type = type; j.uv = uv;
    std::copy_n(vq, 3, j.v);
    j.tex = tex;
    j.d.jit = fn;
    if (tex) { j.d.tkind = TEX_LIN; j.d.lin = tex->px.data(); j.d.lw = tex_w; j.d.pal = nullptr; }
    else if (d.tme && (d.tpsm == 0x13 || d.tpsm == 0x1B)) { std::memcpy(j.pal, d.pal, 1024); j.d.pal = j.pal; }
    else if (d.tme && (d.tpsm == 0x14 || d.tpsm == 0x24 || d.tpsm == 0x2C)) { std::memcpy(j.pal, d.pal, 64); j.d.pal = j.pal; }
    q.written.merge(out); q.read.merge(in); q.colour.merge(frame); q.zbuf.merge(depth); q.key[0] = k0; q.key[1] = k1;
    q.publish();
    return true;
}

// v modulo 2^32 as 32.32 fixed point; the shader adds these with wrap-around and keeps the high word
static void fixed64(u32 (&out)[2], double v) {
    v = std::fmod(v, 4294967296.0);
    if (v < 0) v += 4294967296.0;
    const double whole = std::floor(v);
    out[0] = (u32)(u64)((v - whole) * 4294967296.0); out[1] = (u32)(u64)whole;
}

// Drawing state of a primitive as the compute shader reads it; returns the palette it needs
static const u32* vk_state(VkPrim& p, const GsDraw& d, bool uv, u32& npal) {
    p.fb = d.fb; p.z = d.z; p.width = d.width; p.fbmsk = d.fbmsk; p.zmax = d.zmax;
    p.atst = d.atst; p.aref = d.aref; p.afail = d.afail; p.ztst = d.ztst;
    p.blend = d.a | d.b << 2 | d.c << 4 | d.d << 6; p.fix = d.fix; p.fogcol = d.fogcol;
    u32 f = (d.f16 ? VKP_F16 : 0) | (d.z16 ? VKP_Z16 : 0) | (d.fs ? VKP_FS : 0) | (d.zs ? VKP_ZS : 0) |
            (d.fz ? VKP_FZ : 0) | (d.gouraud ? VKP_GOURAUD : 0) | (d.abe ? VKP_ABE : 0) | (d.pabe ? VKP_PABE : 0) | (d.fba ? VKP_FBA : 0) |
            (d.clamp_colour ? VKP_CLAMP : 0) | (d.ate ? VKP_ATE : 0) | (d.date ? VKP_DATE : 0) | (d.datm ? VKP_DATM : 0) |
            (d.ztest_on ? VKP_ZTEST : 0) | (d.zwrite ? VKP_ZWRITE : 0) | (uv ? VKP_UV : 0) | (d.aa ? VKP_AA : 0) | (d.fog ? VKP_FOG : 0) |
            ((d.fpsm & 0xF) == 1 ? VKP_F24 : 0);
    const u32* pal = nullptr; npal = 0;
    if (d.tme) {
        f |= VKP_TME | (d.tcc ? VKP_TCC : 0) | (d.linear ? VKP_LINEAR : 0) | (d.aem ? VKP_AEM : 0);
        p.tpsm = d.tpsm; p.tbase = d.tbase; p.twidth = d.twidth; p.tfx = d.tfx; p.ta0 = d.ta0; p.ta1 = d.ta1;
        p.wu[0] = d.wu.lo; p.wu[1] = d.wu.hi; p.wu[2] = d.wu.mask; p.wu[3] = d.wu.set;
        p.wv[0] = d.wv.lo; p.wv[1] = d.wv.hi; p.wv[2] = d.wv.mask; p.wv[3] = d.wv.set;
        if (d.tpsm == 0x13 || d.tpsm == 0x1B) { pal = d.pal; npal = 256; }
        else if (d.tpsm == 0x14 || d.tpsm == 0x24 || d.tpsm == 0x2C) { pal = d.pal; npal = 16; }
    }
    p.flags = f;
    return pal;
}

// Points and lines: the CPU steps them with the arithmetic of raster_prim, in pieces of 16 steps so that each piece
// has a small bounding box; the shader only applies the pixel pipeline.
bool Gs::vk_line(const GsDraw& d, int type, bool uv) {
    struct Step { int x, minor, c0, c1; u32 col, z; float u, v; };
    static thread_local std::vector<Step> steps;
    steps.clear();
    const V a = vq[0], b = vq[type ? 1 : 0];
    bool xmajor = true;
    u8 fog = b.fog;
    if (type == 0) steps.push_back({(a.x + 8) >> 4, (a.y + 8) >> 4, 256, 0, a.rgba, a.z, uv ? a.s : a.s / a.q, uv ? a.t : a.t / a.q});
    else {
        xmajor = std::abs(b.x - a.x) >= std::abs(b.y - a.y);
        const int m0 = xmajor ? a.x : a.y, m1 = xmajor ? b.x : b.y;
        if (m0 == m1) return true;
        const int from = (std::min(m0, m1) + 15) >> 4, to = (std::max(m0, m1) + 15) >> 4;
        for (int p = std::max(from, 0); p < std::min(to, 2048); p++) {
            const float t = (float)(p * 16 - m0) / (m1 - m0);
            const float minor = ((xmajor ? a.y : a.x) + t * (xmajor ? b.y - a.y : b.x - a.x)) / 16.0f;
            u32 col = b.rgba;
            if (d.gouraud) {
                col = 0;
                for (int k = 0; k < 32; k += 8)
                    col |= (u32)std::clamp((int)(((a.rgba >> k) & 255) * (1 - t) + ((b.rgba >> k) & 255) * t), 0, 255) << k;
            }
            const u32 z = (u32)((double)a.z + t * ((double)b.z - (double)a.z));
            const float q = uv ? 1 : a.q + t * (b.q - a.q);
            Step s{p, 0, 256, 0, col, z, (a.s + t * (b.s - a.s)) / q, (a.t + t * (b.t - a.t)) / q};
            if (d.aa) { s.minor = (int)std::floor(minor); const int f = (int)((minor - s.minor) * 256); s.c0 = 256 - f; s.c1 = f; }
            else s.minor = (int)std::floor(minor + 0.5f);
            steps.push_back(s);
        }
    }
    const u64 layout = (u64)d.fb | (u64)d.z << 16 | (u64)d.width << 32 | (u64)d.fpsm << 40 | (u64)d.z16 << 48 | (u64)d.zs << 49;
    struct Piece { VkPrim p; u32 words[16 * 7]; u32 n; GsPages frame, depth, in; };
    static thread_local std::vector<Piece> pieces;
    pieces.clear();
    u32 npal = 0; const u32* pal = nullptr;
    VkPrim base{};
    pal = vk_state(base, d, uv, npal);
    base.flags |= VKP_LINE | (xmajor ? VKP_XMAJOR : 0);
    base.fog[0] = fog;
    for (size_t first = 0; first < steps.size(); first += 16) {
        Piece c{}; c.p = base;
        const size_t last = std::min(steps.size(), first + 16);
        int lo = INT32_MAX, hi = INT32_MIN;
        for (size_t i = first; i < last; i++) {
            const Step& s = steps[i];
            const u32 w[7] = {(u32)s.minor, (u32)s.c0, (u32)s.c1, s.col, s.z, 0, 0};
            std::memcpy(&c.words[c.n], w, sizeof w);
            std::memcpy(&c.words[c.n + 5], &s.u, 4); std::memcpy(&c.words[c.n + 6], &s.v, 4);
            c.n += 7;
            lo = std::min(lo, s.minor); hi = std::max(hi, s.minor + (s.c1 > 0 ? 1 : 0));
        }
        const int m0 = steps[first].x, m1 = steps[last - 1].x;
        c.p.x0 = std::max({xmajor ? m0 : lo, d.sx0, 0}); c.p.x1 = std::min(xmajor ? m1 : hi, d.sx1);
        c.p.y0 = std::max({xmajor ? lo : m0, d.sy0, 0}); c.p.y1 = std::min(xmajor ? hi : m1, d.sy1);
        c.p.ay = m0; c.p.sz = (u32)(last - first);
        if (c.p.x0 > c.p.x1 || c.p.y0 > c.p.y1) continue;
        if (c.p.x1 >= (int)d.width * 64 || c.p.x1 >= 2048 || c.p.y1 >= 2048) return vk_skip("duong rong hon bo dem");
        area_pages(c.frame, d, d.fb, d.f16, c.p.x0, c.p.y0, c.p.x1, c.p.y1);
        if (d.ztest_on || d.zwrite) area_pages(c.depth, d, d.z, d.z16, c.p.x0, c.p.y0, c.p.x1, c.p.y1);
        if (c.frame.hits(c.depth)) return vk_skip("Z chong len frame");
        if (d.tme) {
            int tw, th;
            texture_pages(d, tw, th, c.in);
            if (c.in.hits(c.frame) || c.in.hits(c.depth)) return vk_skip("duong lay texture tu dich");
        }
        pieces.push_back(c);
    }
    for (Piece& c : pieces) vk->add(vram.data(), c.p, pal, npal, c.words, c.n, c.frame, c.depth, c.in, layout);
    return true;
}

// Packs a triangle or sprite for the compute rasterizer, with the same setup as raster_prim.
// false: this one has to be drawn by the CPU (memory that aliases in a way parallel tiles cannot reproduce).
bool Gs::vk_draw(const GsDraw& d, int type, bool uv) {
    VkPrim p{};
    V a = vq[0], b = vq[1], c = vq[type == 6 ? 1 : 2];
    const u32 flat = type == 6 ? b.rgba : c.rgba;
    s64 area = 0;
    int x0, x1, y0, y1;
    if (type == 6) {
        x0 = std::max({(std::min(a.x, b.x) + 15) >> 4, d.sx0, 0}); x1 = std::min((std::max(a.x, b.x) + 15) >> 4, d.sx1 + 1) - 1;
        y0 = std::max({(std::min(a.y, b.y) + 15) >> 4, d.sy0, 0}); y1 = std::min((std::max(a.y, b.y) + 15) >> 4, d.sy1 + 1) - 1;
    } else {
        area = (s64)(b.x - a.x) * (c.y - a.y) - (s64)(b.y - a.y) * (c.x - a.x);
        if (!area) return true;
        if (area < 0) { std::swap(b, c); area = -area; }
        x0 = std::max({(std::min({a.x, b.x, c.x}) + 15) >> 4, d.sx0, 0}); x1 = std::min(std::max({a.x, b.x, c.x}) >> 4, d.sx1);
        y0 = std::max({(std::min({a.y, b.y, c.y}) + 15) >> 4, d.sy0, 0}); y1 = std::min(std::max({a.y, b.y, c.y}) >> 4, d.sy1);
    }
    if (x0 > x1 || y0 > y1) return true;
    if (x1 >= (int)d.width * 64 || x1 >= 2048 || y1 >= 2048) return vk_skip("rong hon bo dem");

    GsPages frame, depth, in;
    area_pages(frame, d, d.fb, d.f16, x0, y0, x1, y1);
    if (d.ztest_on || d.zwrite) area_pages(depth, d, d.z, d.z16, x0, y0, x1, y1);
    if (frame.hits(depth)) return vk_skip("Z chong len frame");
    static thread_local std::vector<u32> line;
    line.clear();
    float sprite_av = 0, sprite_dv = 0;
    if (type == 6 && d.tme) {   // u stepped exactly as the CPU loop steps it
        const float au = uv ? a.s : a.s / b.q, bu = uv ? b.s : b.s / b.q, av = uv ? a.t : a.t / b.q, bv = uv ? b.t : b.t / b.q;
        const float du = b.x != a.x ? (bu - au) / (b.x - a.x) : 0;
        sprite_av = av; sprite_dv = b.y != a.y ? (bv - av) / (b.y - a.y) : 0;
        float u = au + du * (x0 * 16 - a.x), first = u, last = u;
        for (int x = x0; x <= x1; x++, u += du * 16) { u32 bits; std::memcpy(&bits, &u, 4); line.push_back(bits); last = u; }
        const float top = sprite_av + sprite_dv * (float)(y0 * 16 - a.y), bottom = sprite_av + sprite_dv * (float)(y1 * 16 - a.y);
        sprite_pages(d, first, last, top, bottom, in);
    }
    bool feedback = false;
    if (d.tme) {
        if (type != 6) sampled_pages(d, vq, type, uv, in);
        if (in.hits(frame) || in.hits(depth)) {
            // d.feedback: the draw samples a copy taken before it. Otherwise the CPU loop would see its own pixels.
            if (!d.feedback) return vk_skip("texture trung dich");
            feedback = true;
        }
    }

    u32 npal = 0;
    const u32* pal = vk_state(p, d, uv, npal);
    p.flags |= (type == 6 ? VKP_SPRITE : 0) | (feedback ? VKP_FEEDBACK : 0);
    p.x0 = x0; p.x1 = x1; p.y0 = y0; p.y1 = y1;
    p.flat = flat;

    if (type == 6) {
        p.av = sprite_av; p.dv = sprite_dv; p.ay = a.y;
        p.sz = b.z; p.fog[0] = b.fog;
    } else {
        const V* from[3] = {&b, &c, &a};
        const V* to[3] = {&c, &a, &b};
        s64 row[3];
        for (int k = 0; k < 3; k++) {
            const s64 dx = to[k]->x - from[k]->x, dy = to[k]->y - from[k]->y;
            row[k] = dx * (y0 * 16 - from[k]->y) - dy * (x0 * 16 - from[k]->x);
            p.esx[k] = (s32)(-dy * 16); p.esy[k] = (s32)(dx * 16); p.ebias[k] = ((dy == 0 && dx > 0) || dy < 0) ? 0 : -1;
            // an edge function is linear: if it fits 32 bits at the corners, it does everywhere in the box
            for (int corner = 0; corner < 4; corner++) {
                const s64 w = row[k] + (corner & 1 ? (s64)p.esx[k] * (x1 - x0) : 0) + (corner & 2 ? (s64)p.esy[k] * (y1 - y0) : 0);
                if (w > INT32_MAX - 1 || w < INT32_MIN + 1) return vk_skip("tam giac qua lon");
            }
            p.erow[k] = (s32)row[k];
        }
        p.inv = 1.0f / (float)area;
        const double dzb = ((double)b.z - (double)a.z) / (double)area, dzc = ((double)c.z - (double)a.z) / (double)area;
        // 2^-16 keeps depths that are whole numbers from truncating one too low
        fixed64(p.z0, (double)a.z + (double)row[1] * dzb + (double)row[2] * dzc + 1.0 / 65536);
        fixed64(p.zdx, p.esx[1] * dzb + p.esx[2] * dzc);
        fixed64(p.zdy, p.esy[1] * dzb + p.esy[2] * dzc);
        const V* const vs[3] = {&a, &b, &c};
        for (int k = 0; k < 3; k++) { p.s[k] = vs[k]->s; p.t[k] = vs[k]->t; p.q[k] = vs[k]->q; p.col[k] = vs[k]->rgba; p.fog[k] = vs[k]->fog; }
    }
    const u64 layout = (u64)d.fb | (u64)d.z << 16 | (u64)d.width << 32 | (u64)d.fpsm << 40 | (u64)d.z16 << 48 | (u64)d.zs << 49;
    vk->add(vram.data(), p, pal, npal, line.data(), (u32)line.size(), frame, depth, in, layout);
    return true;
}

// The part of a span context that comes from the drawing state
static void span_state(GsSpan& s, const GsDraw& d) {
    s.lin = d.lin;
    for (int i = 0; i < 8; i++) {
        s.zmax[i] = d.zmax; s.aref[i] = (u32)d.aref; s.fix[i] = (u32)d.fix; s.fbmsk[i] = d.fbmsk; s.lw[i] = (u32)d.lw;
        for (int ch = 0; ch < 3; ch++) s.fogc[ch][i] = (d.fogcol >> (8 * ch)) & 255;
        if (d.tme) {
            s.wrap[0][0][i] = d.wu.lo; s.wrap[0][1][i] = d.wu.hi; s.wrap[0][2][i] = d.wu.mask; s.wrap[0][3][i] = d.wu.set;
            s.wrap[1][0][i] = d.wv.lo; s.wrap[1][1][i] = d.wv.hi; s.wrap[1][2][i] = d.wv.mask; s.wrap[1][3][i] = d.wv.set;
        }
    }
}

// Rasterizes one primitive; with bands > 1 only the 16-row bands that belong to this thread
void Gs::raster_prim(const GsDraw& d, int type, const V* vq, bool uv, int band, int bands) {
    auto mine = [&](int y) { return bands == 1 || (y >> 4) % bands == band; };
    if (type == 0) {
        const V& a = vq[0];
        const int x = (a.x + 8) >> 4, y = (a.y + 8) >> 4;
        if (x >= d.sx0 && x <= d.sx1 && y >= d.sy0 && y <= d.sy1) pixel<PIX_ANY>(d, d.frow(y), d.zrow(y), x, a.z, a.rgba, uv ? a.s : a.s / a.q, uv ? a.t : a.t / a.q, 256, a.fog);
        return;
    }
    if (type == 1 || type == 2) {
        const V a = vq[0], b = vq[1];
        const bool xmajor = std::abs(b.x - a.x) >= std::abs(b.y - a.y);
        const int m0 = xmajor ? a.x : a.y, m1 = xmajor ? b.x : b.y;
        if (m0 == m1) return;
        const int from = (std::min(m0, m1) + 15) >> 4, to = (std::max(m0, m1) + 15) >> 4;
        for (int p = std::max(from, 0); p < std::min(to, 2048); p++) {
            const float t = (float)(p * 16 - m0) / (m1 - m0);
            const float minor = ((xmajor ? a.y : a.x) + t * (xmajor ? b.y - a.y : b.x - a.x)) / 16.0f;
            u32 col = b.rgba;
            if (d.gouraud) {
                col = 0;
                for (int k = 0; k < 32; k += 8)
                    col |= (u32)std::clamp((int)(((a.rgba >> k) & 255) * (1 - t) + ((b.rgba >> k) & 255) * t), 0, 255) << k;
            }
            const u32 z = (u32)((double)a.z + t * ((double)b.z - (double)a.z));
            const float q = uv ? 1 : a.q + t * (b.q - a.q);
            const float u = (a.s + t * (b.s - a.s)) / q, v = (a.t + t * (b.t - a.t)) / q;
            auto plot = [&](int n, int cover) {
                const int x = xmajor ? p : n, y = xmajor ? n : p;
                if (cover > 0 && x >= d.sx0 && x <= d.sx1 && y >= d.sy0 && y <= d.sy1) pixel<PIX_ANY>(d, d.frow(y), d.zrow(y), x, z, col, u, v, cover, b.fog);
            };
            if (d.aa) {
                const int n = (int)std::floor(minor), f = (int)((minor - n) * 256);
                plot(n, 256 - f); plot(n + 1, f);
            } else plot((int)std::floor(minor + 0.5f), 256);
        }
        return;
    }
    if (type == 6) {
        const V a = vq[0], b = vq[1];
        const float au = uv ? a.s : a.s / b.q, av = uv ? a.t : a.t / b.q, bu = uv ? b.s : b.s / b.q, bv = uv ? b.t : b.t / b.q;
        const int x0 = std::max({(std::min(a.x, b.x) + 15) >> 4, d.sx0, 0}), x1 = std::min((std::max(a.x, b.x) + 15) >> 4, d.sx1 + 1);
        const int y0 = std::max({(std::min(a.y, b.y) + 15) >> 4, d.sy0, 0}), y1 = std::min((std::max(a.y, b.y) + 15) >> 4, d.sy1 + 1);
        const float du = b.x != a.x ? (bu - au) / (b.x - a.x) : 0, dv = b.y != a.y ? (bv - av) / (b.y - a.y) : 0;
        if (d.jit) {
            if (x0 >= x1 || y0 >= y1) return;
            static thread_local std::vector<float> line;
            static thread_local GsSpan base = [] { GsSpan s{}; s.constants(); return s; }();
            span_state(base, d); base.vram = vram.data();
            if (d.tme) {   // stepped exactly as the C++ loop steps it, once for all rows
                line.assign((size_t)(x1 - x0) + 8, 0.0f);
                float u = au + du * (x0 * 16 - a.x);
                for (int x = x0; x < x1; x++, u += du * 16) line[x - x0] = u;
            }
            for (int i = 0; i < 8; i++) {
                base.z[i] = b.z; base.fog[i] = b.fog;
                for (int ch = 0; ch < 4; ch++) base.flat[ch][i] = (b.rgba >> (8 * ch)) & 255;
            }
            const float* const uline = line.data();
            GsSpan* const proto = &base;   // this thread's context, also seen by the pool threads
            for_rows(y0, y1, d.feedback || d.serial || bands > 1 ? 0 : x1 - x0, [&](int first, int last) {
                GsSpan local; GsSpan* use = proto;   // a part of the rows means another thread may run too: copy
                if (first != y0 || last != y1) { local = *proto; use = &local; }
                GsSpan& s = *use;
                for (int y = first; y < last; y++) {
                    if (!mine(y)) continue;
                    const float v = av + dv * (y * 16 - a.y);
                    for (int i = 0; i < 8; i++) { s.v[i] = v; s.frow[i] = d.frow(y); s.zrow[i] = d.zrow(y); }
                    s.count = x1 - x0; s.fcol = d.fcol + x0; s.zcol = d.zcol + x0; s.uline = uline;
                    d.jit(&s);
                }
            });
            return;
        }
        // one copy of the inner loop per texture kind, so that the choice is made once per primitive
        auto fill = [&](auto kind) { if (x0 < x1 && y0 < y1) for_rows(y0, y1, d.feedback || d.serial || bands > 1 ? 0 : x1 - x0, [&](int first, int last) {
            for (int y = first; y < last; y++) {
                if (!mine(y)) continue;
                const float v = av + dv * (y * 16 - a.y);
                float u = au + du * (x0 * 16 - a.x);
                const u32 fr = d.frow(y), zr = d.zrow(y);
                for (int x = x0; x < x1; x++, u += du * 16) pixel<decltype(kind)::value>(d, fr, zr, x, b.z, b.rgba, u, v, 256, b.fog);
            }
        }); };
        by_kind(d, fill);
        return;
    }
    V a = vq[0], b = vq[1], c = vq[2];
    const u32 flat = c.rgba;
    s64 area = (s64)(b.x - a.x) * (c.y - a.y) - (s64)(b.y - a.y) * (c.x - a.x);
    if (!area) return;
    if (area < 0) { std::swap(b, c); area = -area; }
    const int x0 = std::max({(std::min({a.x, b.x, c.x}) + 15) >> 4, d.sx0, 0}), x1 = std::min(std::max({a.x, b.x, c.x}) >> 4, d.sx1);
    const int y0 = std::max({(std::min({a.y, b.y, c.y}) + 15) >> 4, d.sy0, 0}), y1 = std::min(std::max({a.y, b.y, c.y}) >> 4, d.sy1);
    if (x0 > x1 || y0 > y1) return;
    struct Edge { s64 row, sx, sy; int bias; } e[3];
    const V* from[3] = {&b, &c, &a};
    const V* to[3] = {&c, &a, &b};
    for (int k = 0; k < 3; k++) {
        const s64 dx = to[k]->x - from[k]->x, dy = to[k]->y - from[k]->y;
        e[k] = {dx * (y0 * 16 - from[k]->y) - dy * (x0 * 16 - from[k]->x), -dy * 16, dx * 16, ((dy == 0 && dx > 0) || dy < 0) ? 0 : -1};
    }
    const float inv = 1.0f / (float)area;
    const double dzb = ((double)b.z - (double)a.z) / (double)area, dzc = ((double)c.z - (double)a.z) / (double)area;   // per unit of edge weight
    auto channels = [](u32 n) {
        const __m128i zero = _mm_setzero_si128();
        return _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)n), zero), zero));
    };
    const __m128 ca = channels(a.rgba), cb = channels(b.rgba), cc = channels(c.rgba);
    if (d.jit) {
        static thread_local GsSpan base = [] { GsSpan s{}; s.constants(); return s; }();
        span_state(base, d); base.vram = vram.data();
        const V* const vs[3] = {&a, &b, &c};
        for (int i = 0; i < 8; i++) {
            base.inv[i] = inv;
            for (int k = 0; k < 3; k++) { base.s[k][i] = vs[k]->s; base.t[k][i] = vs[k]->t; base.q[k][i] = vs[k]->q; base.ff[k][i] = (float)vs[k]->fog; }
            for (int ch = 0; ch < 4; ch++) {
                base.ca[ch][i] = (float)((a.rgba >> (8 * ch)) & 255); base.cb[ch][i] = (float)((b.rgba >> (8 * ch)) & 255);
                base.cc[ch][i] = (float)((c.rgba >> (8 * ch)) & 255); base.flat[ch][i] = (flat >> (8 * ch)) & 255;
            }
        }
        for (int i = 0; i < 4; i++) {
            base.za[i] = (double)a.z; base.dzb[i] = dzb; base.dzc[i] = dzc;
            for (int k = 0; k < 3; k++) base.wstep[k][i] = (double)(e[k].sx * 8);
        }
        GsSpan* const proto = &base;
        for_rows(y0, y1 + 1, d.feedback || d.serial || bands > 1 ? 0 : (x1 - x0 + 1) / 2, [&](int first, int last) {
            GsSpan local; GsSpan* use = proto;   // a part of the rows means another thread may run too: copy
            if (first != y0 || last != y1 + 1) { local = *proto; use = &local; }
            GsSpan& s = *use;
            for (int y = first; y < last; y++) {
                if (!mine(y)) continue;
                // the run of pixels inside all three edges, from the same integers the C++ loop tests
                s64 w[3], lo = 0, hi = x1 - x0;
                for (int k = 0; k < 3; k++) {
                    w[k] = e[k].row + e[k].sy * (y - y0);
                    const s64 at = w[k] + e[k].bias, step = e[k].sx;
                    if (step > 0) { if (at < 0) lo = std::max(lo, (-at + step - 1) / step); }
                    else if (at < 0) hi = -1;
                    else if (step < 0) hi = std::min(hi, at / -step);
                }
                if (lo > hi) continue;
                for (int k = 0; k < 3; k++) for (int i = 0; i < 8; i++) s.w[k][i] = (double)(w[k] + e[k].sx * (lo + i));
                const u32 fr = d.frow(y), zr = d.zrow(y);
                for (int i = 0; i < 8; i++) { s.frow[i] = fr; s.zrow[i] = zr; }
                s.count = (s32)(hi - lo + 1); s.fcol = d.fcol + x0 + lo; s.zcol = d.zcol + x0 + lo;
                d.jit(&s);
            }
        });
        return;
    }
    auto fill = [&](auto kind) { for_rows(y0, y1 + 1, d.feedback || d.serial || bands > 1 ? 0 : (x1 - x0 + 1) / 2, [&](int first, int last) { for (int y = first; y < last; y++) {
        if (!mine(y)) continue;
        const u32 fr = d.frow(y), zr = d.zrow(y);
        s64 w[3] = {e[0].row + e[0].sy * (y - y0), e[1].row + e[1].sy * (y - y0), e[2].row + e[2].sy * (y - y0)};
        bool inside = false;
        for (int x = x0; x <= x1; x++, w[0] += e[0].sx, w[1] += e[1].sx, w[2] += e[2].sx) {
            if (((w[0] + e[0].bias) | (w[1] + e[1].bias) | (w[2] + e[2].bias)) < 0) { if (inside) break; continue; }
            inside = true;
            const float l0 = w[0] * inv, l1 = w[1] * inv, l2 = 1 - l0 - l1;
            // Depth is stepped from vertex a with exact integer weights: a flat triangle must give exactly its own Z.
            // Float weights gave Z - 0.004, truncated to Z - 1, so GEQUAL rejected a stripe pattern of overlapping 2D layers.
            const u32 z = (u32)std::clamp((double)a.z + (double)w[1] * dzb + (double)w[2] * dzc, 0.0, 4294967295.0);
            if (d.ztest_on) {   // hidden: skip the colour and texture coordinate work too
                const u32 za = (zr + d.zcol[x]) & (d.z16 ? 0x1FFFFF : 0xFFFFF);
                const u32 old = d.z16 ? ((const u16*)vram.data())[za] : vram[za] & d.zmax, nz = std::min(z, d.zmax);
                if (d.ztst == 2 ? nz < old : nz <= old) continue;
            }
            u32 col = flat;
            if (d.gouraud) {
                __m128 f = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(l0), ca), _mm_mul_ps(_mm_set1_ps(l1), cb)), _mm_mul_ps(_mm_set1_ps(l2), cc));
                __m128i n = _mm_cvttps_epi32(_mm_add_ps(f, _mm_set1_ps(0.5f)));
                n = _mm_packs_epi32(n, n);
                col = (u32)_mm_cvtsi128_si32(_mm_packus_epi16(n, n));
            }
            float u = 0, v = 0;
            if (d.tme) {
                const float q = uv ? 1.0f : l0 * a.q + l1 * b.q + l2 * c.q;
                u = (l0 * a.s + l1 * b.s + l2 * c.s) / q; v = (l0 * a.t + l1 * b.t + l2 * c.t) / q;
            }
            const int fg = d.fog ? (int)std::clamp(l0 * a.fog + l1 * b.fog + l2 * c.fog + 0.5f, 0.0f, 255.0f) : 255;
            pixel<decltype(kind)::value>(d, fr, zr, x, z, col, u, v, 256, fg);
        }
    } }); };
    by_kind(d, fill);
}

// Interlaced output is woven from the two fields; moving areas fall back to interpolation
template <class T> static void dput(std::vector<u8>& d, const T& v) {
    const u8* p = (const u8*)&v; d.insert(d.end(), p, p + sizeof v);
}
constexpr size_t DUMP_LIMIT = 28u << 20;   // stays small enough to send

void Gs::dump_begin() {
    if (!dump.empty()) return;
    sync();
    const char magic[8] = {'A', 'V', 'D', 'U', 'M', 'P', '1', '\n'};
    dput(dump, magic);
    dput(dump, reg); dput(dump, nloop); dput(dump, nreg); dput(dump, ridx); dput(dump, flg); dput(dump, regs);
    dput(dump, vq); dput(dump, vn); dput(dump, qreg); dput(dump, pack); dput(dump, packed_bits); dput(dump, tx); dput(dump, ty);
    dput(dump, (u32)xfer); dput(dump, (u32)sys->fogv);
    const u8* v = (const u8*)vram.data(); dump.insert(dump.end(), v, v + vram.size() * 4);
}
void Gs::dump_quad(const Q& q) {
    dump_begin();
    if (dump.size() > DUMP_LIMIT) return;
    dump.push_back(sys->cap_in_kick ? 'K' : 'G');
    dput(dump, q.d);
}
// VU1 memory (micro + data, 32 KB) is stored as the quadwords that changed since the last record
void Gs::dump_vu(u32 start) {
    dump_begin();
    if (dump.size() > DUMP_LIMIT) return;
    if (shadow.size() != 0x8000) shadow.assign(0x8000, 0);
    dump.push_back('U');
    dput(dump, start); dput(dump, sys->vu1); dput(dump, sys->vif[1].top); dput(dump, sys->vif[1].itop); dput(dump, (u32)sys->vu_flag_hack);
    const u8* mem = sys->vu.data() + 0x8000;
    const size_t count_at = dump.size();
    u32 count = 0;
    dput(dump, count);
    for (u32 k = 0; k < 0x800; k++) {
        if (!std::memcmp(mem + k * 16, shadow.data() + k * 16, 16)) continue;
        std::memcpy(shadow.data() + k * 16, mem + k * 16, 16);
        dput(dump, (u16)k); dump.insert(dump.end(), mem + k * 16, mem + k * 16 + 16); count++;
    }
    std::memcpy(dump.data() + count_at, &count, 4);
}
void Gs::dump_end() {
    if (dump.empty()) return;
    dump.push_back('P');
    dput(dump, pmode); dput(dump, smode2); dput(dump, dispfb1); dput(dump, display1); dput(dump, dispfb2); dput(dump, display2); dput(dump, bgcolor);
}

// Copies the texture pages one primitive can sample, as they are before it draws
void Gs::snapshot(const GsDraw& d, int type, bool uv) {
    sample_rect(d, vq, type, uv, snap_rect);
    const int ua = snap_rect[0], ub = snap_rect[1], va = snap_rect[2], vb = snap_rect[3];
    const bool idx = d.tpsm == 0x13 || d.tpsm == 0x14;
    const int pw = idx ? 7 : 6, ph = d.tpsm == 0x14 ? 7 : (d.tpsm == 0x13 || is16(d.tpsm)) ? 6 : 5;
    const u32 across = std::max<u32>(1, idx ? d.twidth >> 1 : d.twidth);
    snap.resize(vram.size());
    auto copy = [&](u32 page) { std::memcpy(snap.data() + (page & 511) * 2048, vram.data() + (page & 511) * 2048, 8192); };
    for (int row = va >> ph; row <= vb >> ph; row++)
        for (int c = ua >> pw; c <= ub >> pw; c++) {
            const u32 page = (d.tbase >> 5) + row * across + c;
            copy(page); if (d.tbase & 31) copy(page + 1);
        }
}

// A stretched triangle shows up as one far larger than the screen: log its corners and who sent it
void Gs::note_triangle(int type) {
    report["STAT tam giac"]++;
    const int w = std::max({vq[0].x, vq[1].x, vq[2].x}) - std::min({vq[0].x, vq[1].x, vq[2].x});
    const int h = std::max({vq[0].y, vq[1].y, vq[2].y}) - std::min({vq[0].y, vq[1].y, vq[2].y});
    if (w <= 640 * 16 && h <= 448 * 16) return;
    report["STAT tam giac lon hon man hinh"]++;
    if (sys->cap_big >= 40) return;
    sys->cap_big++;
    char m[320];
    int n = std::snprintf(m, sizeof m, "BIG prim=%d tu=%s prog=%04X", type, sys->cap_in_kick ? "VU1" : "PATH2/3", sys->cap_in_kick ? sys->cap_prog : 0);
    for (const V& v : vq) n += std::snprintf(m + n, sizeof m - n, " | x=%.1f y=%.1f z=%u q=%g", v.x / 16.0, v.y / 16.0, v.z, v.q);
    report[m]++;
}

std::string Gs::take_report() {
    char head[256];
    std::snprintf(head, sizeof head, "PMODE=%llX SMODE2=%llX DISPFB1=%llX DISPFB2=%llX DISPLAY2=%llX\n",
                  (unsigned long long)pmode, (unsigned long long)smode2, (unsigned long long)dispfb1, (unsigned long long)dispfb2, (unsigned long long)display2);
    std::string out = head;
    for (const auto& r : report) out += std::to_string(r.second) + "x " + r.first + "\n";
    report.clear(); report_ready = false; sys->cap_big = 0;
    return out;
}

void Gs::render(std::vector<u32>& out, int& w, int& h) {
    if (raster) raster->flush();   // once per frame nothing stays queued behind sleeping threads
    if (capture > 0) {
        report["STAT so khung da ghi"]++;
        report["STAT cai dat flag_hack=" + std::to_string((int)sys->vu_flag_hack) + " jit=" + std::to_string((int)sys->ee.use_jit) + " (dem theo khung)"]++;
        if (--capture == 0) { report_ready = true; dump_end(); }
    }
    const bool second = pmode & 2;
    const u64 fb = second ? dispfb2 : dispfb1, dp = second ? display2 : display1;
    const u32 magh = ((dp >> 23) & 15) + 1;
    w = std::clamp((int)((((dp >> 32) & 0xFFF) + 1) / magh), 1, 1024);
    h = std::clamp((int)((dp >> 44) & 0x7FF) + 1, 1, 1024);
    if (!(pmode & 3)) { w = 640; h = 448; shown_field = -1; std::fill_n(out.begin(), w * h, 0); if (vk) vk->kick(vram.data()); return; }
    const u32 fbp = fb & 0x1FF, base = fbp * 32, width = (u32)((fb >> 9) & 0x3F), psm = (fb >> 15) & 0x1F, x0 = (fb >> 32) & 0x7FF, y0 = (fb >> 43) & 0x7FF;
    // Wait only if the picture being shown is still being drawn (double buffering avoids it)
    if ((raster && raster->busy) || (vk && vk->pending())) {
        const u32 ph = is16(psm) ? 6 : 5;
        GsPages shown;
        for (u32 r = y0 >> ph; r <= (y0 + h - 1) >> ph; r++) for (u32 c = x0 >> 6; c <= (x0 + w - 1) >> 6; c++) shown.add(fbp + r * width + c);
        if (raster && raster->busy && shown.hits(raster->written)) raster->sync();
        if (vk) {
            vk_waited("xuat hinh", [&] { vk->acquire(vram.data(), shown, false); });
            vk->kick(vram.data());   // the GPU draws the rest while the next frame is being emulated
        }
    }
    // Each scanline: the row start once, then a column table, the same split the rasterizer uses
    const bool half_words = is16(psm);
    const u32* const column = half_words ? (is16s(psm) ? COLUMNS.s16[0] : COLUMNS.c16[0]) : COLUMNS.c32[0];
    const u32 across = std::min(2048u - std::min(x0, 2048u), (u32)w);   // columns the table covers
    auto rgb = [](u32 c) { return ((c & 255) << 16) | (c & 0xFF00) | ((c >> 16) & 255); };
    auto line = [&](int src, int dst) {
        u32* const to = &out[dst * w];
        if (half_words) {
            const u32 row = row16(base, width, y0 + src, false, is16s(psm));
            const u16* const from = (const u16*)vram.data();
            for (u32 x = 0; x < across; x++) to[x] = rgb(wide(from[(row + column[x0 + x]) & 0x1FFFFF]));
            for (u32 x = across; x < (u32)w; x++) to[x] = rgb(wide(from[addr16(base, width, x0 + x, y0 + src, false, is16s(psm))]));
        } else {
            const u32 row = row32(base, width, y0 + src, false);
            for (u32 x = 0; x < across; x++) to[x] = rgb(vram[(row + column[x0 + x]) & 0xFFFFF]);
            for (u32 x = across; x < (u32)w; x++) to[x] = rgb(vram[addr32(base, width, x0 + x, y0 + src)]);
        }
    };
    if ((smode2 & 3) != 3) {
        shown_field = -1;
        for (int y = 0; y < h; y++) line(y, y);
        return;
    }
    const bool drawn = votes[fbp][0] || votes[fbp][1];
    if (drawn) last_field[fbp] = votes[fbp][1] > votes[fbp][0];
    votes[fbp][0] = votes[fbp][1] = 0;
    const int f = last_field[fbp], half = h / 2;
    // The other field's lines are woven in only if they hold the picture just before this one. A field that
    // repeats (a game missing a vertical blank) would otherwise leave lines of a much older screen in place:
    // the motion test below only looks at this field's lines, so a slow fade never counted as motion.
    if (drawn || (int)fbp != shown_fbp || w != shown_w || h != shown_h || shown_field < 0) {   // a new picture
        weave = shown_field == 1 - f && w == shown_w && h == shown_h;
        shown_field = f; shown_fbp = (int)fbp; shown_w = w; shown_h = h;
    }
    std::vector<u8> moving((size_t)w * half);
    std::vector<u32> old(w);
    for (int y = 0; y < half; y++) {
        std::copy_n(&out[(2 * y + f) * w], w, old.begin());
        line(y, 2 * y + f);
        for (int x = 0; x < w; x++) {
            const u32 a = old[x], b = out[(2 * y + f) * w + x];
            moving[y * w + x] = std::abs((int)((a >> 16) & 255) - (int)((b >> 16) & 255)) + std::abs((int)((a >> 8) & 255) - (int)((b >> 8) & 255)) +
                                    std::abs((int)(a & 255) - (int)(b & 255)) > 24;
        }
    }
    for (int m = 1 - f; m < half * 2; m += 2) {
        const int up = m > 0 ? m - 1 : m + 1, down = m + 1 < half * 2 ? m + 1 : m - 1;
        for (int x = 0; x < w; x++) {
            const u32 a = out[up * w + x], b = out[down * w + x];
            const int above = m / 2, below = std::min(half - 1, above + 1), prior = std::max(0, above - 1);
            if (!weave || moving[above * w + x] || moving[below * w + x] || moving[prior * w + x]) out[m * w + x] = ((a & 0xFEFEFE) >> 1) + ((b & 0xFEFEFE) >> 1);
        }
    }
}
} // namespace ps2
