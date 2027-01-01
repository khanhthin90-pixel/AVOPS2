// AVOPS2: a PlayStation 2 BIOS bring-up core. Reference: ps2tek.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#if defined(_M_X64)
#include <intrin.h>
#elif defined(__x86_64__)
#include <x86intrin.h>
#endif

namespace ps2 {
using u8 = uint8_t;  using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using s8 = int8_t;   using s16 = int16_t;  using s32 = int32_t;  using s64 = int64_t;
union Q { u64 d[2]; u32 w[4]; u16 h[8]; u8 b[16]; s64 sd[2]; s32 sw[4]; s16 sh[8]; s8 sb[16]; float f[4]; };

struct System;
struct Jit;   // EE recompiler (jit.cpp)
} // namespace ps2
#include "ipu.hpp"
namespace ps2 {

// Time-stamp counter, only ever used as a ratio against the time of a whole frame
inline u64 ticks() {
#if defined(_M_X64) || defined(__x86_64__)
    return __rdtsc();
#else
    return 0;
#endif
}
struct Ticks {   // adds the life time of the object to a counter
    u64& total; const u64 start;
    explicit Ticks(u64& t) : total(t), start(ticks()) {}
    ~Ticks() { total += ticks() - start; }
};

struct Ee {
    System* sys{};
    Q r[32]{}, hi{}, lo{}, vf[32]{}, acc{};
    u16 vi[16]{}; u32 vctl[32]{};
    u32 pc{0xBFC00000}, npc{0xBFC00004}, cur{}, sa{};
    bool branch{}, delay{};
    u32 cop0[32]{};
    u32 pccr{}, pcr_base[2]{};   // performance counters (MFPS/MFPC, COP0 register 25)
    u32 di_shadow{1};            // address right after the last DI, where Status.EIE still reads as set (1: none)
    float f[32]{}, facc{}; u32 fcr31{};
    struct Tlb { u32 mask, hi, lo0, lo1; } tlb[48]{};
    std::vector<u32> vmap;
    std::map<u32, u64> unknown;
    struct Syscall { u32 no, a0, pc, ra; } calls[8]{}; u32 ncalls{}; bool bad_syscall{};
    // Flight recorder for the first fault: where control went (jump targets / JIT block starts) and why
    struct Hop { u32 pc, ra, v1, sp; } hops[512]{}; u32 nhops{}, next_pc{};
    struct Exc { u32 code, at, epc, status, v1; } excs[16]{}; u32 nexcs{};
    void trace() { if (pc != next_pc && (!nhops || hops[(nhops - 1) & 511].pc != pc)) hops[nhops++ & 511] = {pc, r[31].w[0], r[3].w[0], r[29].w[0]}; next_pc = pc + 4; }   // most recent, for the stall report
    u64 fault_count{}; std::string first_fault;
    void reset();
    void run(u32 n);
    void check_irq();
    bool use_jit{true};   // recompile RAM code to x64; false = interpreter only
private:
    friend struct Jit;
    std::shared_ptr<Jit> jit; u32 debt{};
    s32 jit_left{}; u8 jit_stale{};   // used by the generated code: cycles left in the slice, "source changed"
    void run_jit(u32 n);
    bool nop_loop_at(u32 at) const;
    void step();
    void exception(u32 code, u32 off);
    void fault_dump();
    bool xlat(u32 va, u32& pa, bool store);
    void map_tlb(int i, bool add);
    void cop0_op(u32 i);
    void cop1_op(u32 i);
    void cop2_op(u32 i);
    void mmi(u32 i);
    void bad(u32 i);
    void syscall_op();
    void jump(u32 t, bool taken) { branch = true; if (taken) npc = t; }
    void likely(u32 t, bool taken) { if (taken) { branch = true; npc = t; } else { pc = npc; npc += 4; } }
};

struct Iop {
    System* sys{};
    u32 r[32]{}, hi{}, lo{}, pc{0xBFC00000}, npc{0xBFC00004}, cur{};
    u32 sr{}, cause{}, epc{}, badv{}, ld_reg{}, ld_val{};
    bool branch{}, delay_slot{};
    void reset();
    void step();
    void exception(u32 code, u32 cop = 0);
};

// Graphics Synthesizer: GIF unpacking and software rasterizer.
struct GsDraw;   // register state decoded once per primitive
class GsVulkan;
// A set of the 512 pages (8 KiB each) of GS memory, used to find hazards between queued drawing and other accesses
struct GsPages {
    u64 bit[8]{};
    void add(u32 p) { bit[(p & 511) >> 6] |= 1ull << (p & 63); }
    bool has(u32 p) const { return (bit[(p & 511) >> 6] >> (p & 63)) & 1; }
    bool hits(const GsPages& o) const { u64 r = 0; for (int i = 0; i < 8; i++) r |= bit[i] & o.bit[i]; return r != 0; }
    void merge(const GsPages& o) { for (int i = 0; i < 8; i++) bit[i] |= o.bit[i]; }
};
struct GsCache;  // palettes and the VRAM pages written since they were read
struct GsRaster; // rasterizer threads and the primitives queued for them (gs.cpp)
struct GsJit;    // scanline recompiler (gs_jit.cpp)
struct GsTexture; struct GsPages;
struct Gs {
    System* sys{};
    std::vector<u32> vram = std::vector<u32>(1024 * 1024);
    u64 reg[0x64]{}, pmode{}, smode2{}, dispfb1{}, display1{}, dispfb2{}, display2{}, bgcolor{}, csr{}, imr{0x7F00};
    u64 prims{}, packets{}, uploads{};
    // VRAM on its way to the EE (TRXDIR = 1), only kept while the machine is a PlayStation: PS1DRV reads its VRAM this way
    std::vector<u8> down; size_t down_at{}; bool fdr{};   // fdr: VIF1_STAT bit 23, the FIFO runs towards the EE
    bool down_pop(Q& q);
    u32 down_left() const { return (u32)((down.size() - down_at) / 16); }   // quadwords
    int nloop{}, nreg{}, ridx{}, flg{}; u64 regs{};
    struct V { int x, y; u32 z, rgba; float s, t, q; u8 fog; } vq[3]{}; int vn{};   // x, y in 1/16 pixel
    float qreg{1.0f}; u32 pack{}; int packed_bits{};
    u32 tx{}, ty{}; bool xfer{};
    std::shared_ptr<GsCache> cache;
    GsPages upload; u64 upload_key[3]{~0ull, 0, 0};   // pages of the current host upload
    // Diagnostics: while capture > 0, every distinct drawing state is counted (F9 in the Windows UI)
    std::map<std::string, u64> report; int capture{}; bool report_ready{};
    std::string take_report();
    // texture memory as it was before a draw that textures from its own target (see draw())
    std::vector<u32> snap;
    void note_triangle(int type);
    void snapshot(const GsDraw& d, int type, bool uv);
    // F9 also records the frame (GS state, VRAM, every GIF quadword, the input of every VU1 run) so that
    // tools/replay.cpp can draw it again elsewhere
    std::vector<u8> dump, shadow;
    void dump_begin();
    void dump_quad(const Q& q);
    void dump_vu(u32 start);
    void dump_end();
    std::vector<u8> take_dump() { std::vector<u8> d; d.swap(dump); shadow.clear(); return d; }
    u64 votes[512][2]{}; u8 last_field[512]{};   // which interlace field each frame buffer was drawn for
    // The last interlaced picture shown, and whether the other field's lines in the output are the picture before it
    int shown_field = -1, shown_fbp = -1, shown_w = 0, shown_h = 0; bool weave = false;
    void reset();
    void gif(const Q& q);
    void write(u32 r, u64 v);
    void render(std::vector<u32>& out, int& w, int& h);
    // n > 0: triangles and sprites are drawn by n threads while emulation carries on; 0: draw at once.
    // Call sync() before reading vram from outside this class.
    void set_threads(int n);
    void sync() const;
    // Triangles and sprites are drawn by a Vulkan compute shader instead (points, lines and the rare cases it cannot
    // reproduce stay on the CPU). false: not available, msg says why. On success msg names the device.
    bool set_vulkan(bool on, std::string& msg);
    std::shared_ptr<GsVulkan> vk;
    // Triangles and sprites are drawn by generated AVX2 code where it supports the state; false = C++ only
    void set_jit(bool on) { sync(); use_jit = on; }
    u64 jit_prims{};   // primitives that were given to generated code
    int jit_min_area = 40;   // bounding box in pixels below which C++ draws
private:
    friend struct GsRaster;
    void raster_prim(const GsDraw& d, int type, const V* v, bool uv, int band, int bands);
    u32 attr() const { return (reg[0x1A] & 1) ? (u32)reg[0] : (u32)((reg[0x1B] & ~7ull) | (reg[0] & 7)); }
    void vertex(u32 xy, u32 z, bool kick);
    void hwreg(u64 v);
    void put(u32 psm, u32 base, u32 width, u32 x, u32 y, u32 val);
    void draw(int type);
    bool enqueue(const GsDraw& d, int type, bool uv);
    bool rows_share_memory(const GsDraw& d, int type) const;
    void vk_before_cpu_draw(const GsDraw& d, int type);
    template <class F> void vk_waited(const char* why, const F& fn) const;
    bool vk_skip(const char* why);
    bool vk_draw(const GsDraw& d, int type, bool uv);
    bool vk_line(const GsDraw& d, int type, bool uv);
    // Decodes texels x0..x1, y0..y1 of the texture into a linear image that is `stride` texels wide
    void decode_texture(const GsDraw& d, int stride, int x0, int y0, int x1, int y1, u32* to) const;
    int snap_rect[4]{};   // texels the last snapshot() covers: first u, last u, first v, last v
    bool setup(GsDraw& d) const;
    u32 sample(const GsDraw& d, float u, float v) const;
    void copy_local();
    void read_local();
    u32 get(u32 psm, u32 base, u32 width, u32 x, u32 y) const;
    void guard_upload();   // wait if queued drawing uses the pages being uploaded to
    template <int TK> void pixel(const GsDraw& d, u32 frow, u32 zrow, int x, u32 z, u32 c, float u, float v, int cover, int fg = 255);
    std::shared_ptr<GsTexture> cached_texture(const GsDraw& d, int w, int h, const GsPages& in, size_t covered, int type, bool uv);
    void prepare_jit(GsDraw& d, int type, bool uv, std::shared_ptr<GsTexture>& hold);
    void* span_fn(const GsDraw& d, int type, bool uv);   // nullptr: draw with the C++ path
    bool use_jit = true;
    std::shared_ptr<GsJit> jit;          // before raster: the threads that run its code stop first
    std::shared_ptr<GsRaster> raster;   // keep last: its threads must stop before vram is destroyed
};

// A disc image: .iso, raw .bin or a .cue with any number of files and tracks (disc.cpp)
struct Disc {
    struct Span {   // consecutive sectors stored the same way
        u32 lba, count;
        std::shared_ptr<std::ifstream> file;   // null: a PREGAP / POSTGAP that no file holds
        u64 offset;                            // byte position of the first sector
        u16 size;                              // bytes per sector in the file: 2048, 2336 or 2352
        bool audio;
    };
    struct Track { u8 number; bool audio; u32 pregap, start; };   // LBAs where the pregap and INDEX 01 begin
    std::vector<Span> spans;    // in LBA order
    std::vector<Track> tracks;
    u32 sectors{};
    u8 type{};            // 0 none, 0x10 PS1 CD, 0x11 PS1 CD with audio, 0x12 PS2 CD, 0x14 PS2 DVD
    u32 layer1{};         // start LSN of layer 1 on a dual-layer DVD, 0 = single layer
    std::string boot;     // BOOT2 (PS2) or BOOT (PS1) path from SYSTEM.CNF
    bool load(const std::filesystem::path& p, std::string& error);    // mount and recognise the disc
    bool mount(const std::filesystem::path& p, std::string& error);   // lay out the tracks only
    void eject() { spans.clear(); tracks.clear(); sectors = 0; type = 0; layer1 = 0; boot.clear(); }
    bool ps1() const { return type == 0x10 || type == 0x11; }
    bool read(u32 lbn, u8* out);       // 2048 bytes of user data; false past the end or on an audio sector
    bool read_raw(u32 lbn, u8* out);   // the whole 2352-byte sector
    bool find(const std::string& name, std::vector<u8>& out, size_t limit);
    const Span* span_of(u32 lbn) const;
};
struct Cdvd {
    Disc disc;
    std::vector<u8> params, sparams, block;
    u8 ncmd{}, error{}, status{}, sticky{};
    bool busy{};
    s32 delay{};
    u32 lbn{}, left{}, blk{2048};
    u64 sectors_read{};
    u8 cfg_write{}, cfg_area{}, cfg_blocks{}, cfg_at{};   // open configuration area (S commands 0x40-0x43)
    u8 key[16]{};   // disc key (N command 0x0C), read at registers 0x20-0x38
};

// One VIF unit (command decoder state and its registers)
struct Vif {
    u32 code{}, need{}, direct{}; int qn{}; Q q{}; std::vector<u32> data;
    u32 cl{1}, wl{1}, mode{}, mask{}, row[4]{}, col[4]{};
    u32 base{}, ofst{}, top{}, tops{}, itop{}, itops{}, mark{}; bool dbf{};
    // The i bit of a VIFcode. stat holds VIFn_STAT VIS (10) and INT (11), err is VIFn_ERR (bit 0 MII masks it).
    u32 stat{}, err{}; bool irq{}, stalled{};
    std::vector<u32> held;   // words that had reached the unit when it stopped, run again after FBRST.STC
};
// VU1 registers. VU0 uses the COP2 registers in Ee.
struct VuRegs {
    Q vf[32]{}, acc{}; u16 vi[16]{};
    u32 status{}, mac{}, clip{}, r{0x3F800000}, i{}, q{}, p{}, tpc{};
    VuRegs() { vf[0].f[3] = 1.0f; }
};

struct VuCache;   // decoded VU micro memory (vu.cpp)

// SPU2: ADPCM voices, envelopes, PCM AutoDMA and the two-core mix (spu2.cpp). Reverb is not emulated.
struct Spu2 {
    struct Volume { s32 value; u32 counter; };   // a volume register, fixed or sweeping
    struct Voice {
        u32 cur, lsa, pos; u8 flags; bool running, env, lsa_set;
        u8 phase;                  // envelope: 0 off, 1 attack, 2 decay, 3 sustain, 4 release
        u32 counter; s32 level;    // envelope timer and current value (ENVX)
        s32 p1, p2, last;          // ADPCM history; output of the latest sample (pitch modulation)
        s16 pcm[31];               // 3 samples of the previous block, then the 28 of this one
        Volume vl, vr;
    };
    std::vector<u16> ram = std::vector<u16>(1u << 20), reg = std::vector<u16>(0x400);
    Voice voice[2][24]{};
    u32 tsa[2]{}, adma_left[2]{}, dma_left[2]{}, frac{};   // dma_left: bytes of a manual DMA still on the bus
    u64 irqs{}, dmas{};
    Volume mvol[2][2]{};
    u32 noise_cnt[2]{}; u16 noise_out[2]{};
    u32 outpos{};                 // 0..511: where this sample sits in the capture and input buffers
    bool adma_req[2]{};           // the input buffer is asking for its next 0x400 bytes
    s16 adma_buf[2][1024]{};       // AutoDMA input: two halves, each 256 left samples then 256 right
    std::vector<s16> out;          // finished 48 kHz stereo pairs, taken by the front end
    Spu2();
    struct Dma { u32 ch, chcr, tsa, madr, bytes, adma; } log[16]{};   // latest transfers, for the stall report
    u32 nlog{};
};

// The PlayStation GPU ports of a console that has no PlayStation GPU (pgpu.cpp): commands go to PS1DRV on the EE
struct Pgpu {
    enum : u8 { GP0 = 1, GP1, DMA };   // IOP writes that may have to wait
    u8 ram[0x1000]{};                  // the EE sees it at 1CB40000h: the command ring, PS1DRV's settings at 400h
    u32 wr{}, unread{};                // next ring slot; commands sent since PS1DRV last wrote MSCOM
    u32 dir{}, last[5]{};              // GP1(04h) as GPUSTAT bits 29-30; latest GP1(03h, 05h-08h)
    s32 info{-1};                      // GP1(10h): what the next GPUREAD answers
    u32 buf[32]{}, buf_at{}, buf_left{};   // VRAM words from the EE, waiting for GPUREAD
    u32 ee_word{};                     // word inside the quadword that EE DMA 7 is sending
    struct Xfer {                      // IOP DMA 2 in progress
        enum : u8 { IDLE, BLOCK, LIST, FROM_GPU, DONE };   // DONE: moved, the IOP is told a little later
        s32 delay{}; u32 total{};                          // IOP clocks until then; words moved
        u8 kind{};
        u32 addr{}, left{}, end_madr{};           // left: words still to move (LIST: of the current piece)
        u32 next{}, header{}, data{}, now{};      // LIST: next node, piece header, data words of the node / piece
        bool first{}, last{}, term{};
    } xfer;
    u8 held{}; u32 held_value{};       // an IOP write that is waiting; the IOP stands still until it goes through
    u64 gp0{}, gp1{}, dmas{};          // for the stall report
};

struct System {
    Ee ee; Iop iop; Gs gs; Pgpu pg;
    std::vector<u8> ram = std::vector<u8>(32u << 20), iram = std::vector<u8>(2u << 20), bios = std::vector<u8>(4u << 20),
                    vu = std::vector<u8>(0x10000);
    u8 spr[0x4000]{}, iscratch[0x400]{};
    // PATH3 masking: VIF1 MSKPATH3 or GIF_MODE.M3R hold back GIF-channel packets until unmasked
    bool mskpath3{}, m3r{};
    std::deque<Q> path3_held;
    void path3(const Q& q);
    void path3_flush();
    void path3_one();   // MSKPATH3 lifted: exactly one held packet goes through
    u32 path3_notes{};
    Vif vif[2]; alignas(64) VuRegs vu1; u32 vu0_p{};   // aligned: a split cache line slows every VU1 instruction
    bool vu_flag_hack{true};   // skip VU1 MAC / status flags when no VU1 instruction reads them
    bool vu_jit{true};        // recompile VU1 microprograms to x64; false = interpreter only
    // Set on every way into VU1 micro memory (EE bus, VIF MPG, reset); the recompiler only rechecks its program then.
    // Code that pokes vu[] directly (tests, tools) has to set it too.
    bool vu_micro_written{true};
    std::shared_ptr<VuCache> vucache;
    s64 prof_ee{}, prof_iop{}, prof_spu{}; u32 prof_slice{};   // signed: noise around the clock overhead cancels   // estimated from one 64-cycle slice in kProfStride
    static constexpr u32 kProfStride = 61;   // prime: SPU2 samples fall every 96 slices and must not beat with it
    u64 prof_gs{}, prof_vu{}, prof_frame{};   // ticks spent drawing, in VU programs (drawing excluded), in all
    u64 vu0_runs{}, vu1_runs{}, xgkicks{};
    // only filled during an F9 capture: microseconds in XGKICK and in draw(), the VU1 program running
    double cap_kick_us{}, cap_draw_us{}; u32 cap_prog{}, cap_big{}; bool cap_in_kick{};
    void vif_word(int unit, u32 w);
    void vif_quad(int unit, const Q& q);
    void vif_interrupt(int unit);   // a command with the i bit has finished
    void vu_run(int unit, s32 start);   // byte address in micro memory, or -1 to continue
    void xgkick(u32 qaddr);
    std::map<u32, u32> eeio, iopio;         // plain registers
    // IOP USB host controller (OHCI, 1F801600h) with two empty root hub ports.
    struct Ohci {
        u32 control{}, cmd{}, status{}, enable{}, hcca{}, ed[5]{}, fminterval{0x2EDF}, periodic{}, lsthresh{0x628};
        u32 port[2]{};
    } ohci;
    u32 ohci_read(u32 off) const;
    void ohci_write(u32 off, u32 v, u32 mask);
    u32 intc_stat{}, intc_mask{}, d_stat{}, d_ctrl{}, d_pcr{}, d_enable{0x1201};
    struct Chan { u32 chcr, madr, qwc, tadr, asr0, asr1, sadr; bool tag_end; } dch[10]{};
    struct Timer { u32 count, mode, comp, hold, frac; } et[4]{};
    u32 mscom{}, smcom{}, msflg{}, smflg{}, sifctl{}, bd6{};
    std::deque<u32> sif0, sif1;
    u32 istat{}, imask{}, ictrl{}, dpcr{}, dpcr2{}, dicr{}, dicr2{}, dmacen{}, dmacinten{};
    struct IDma { u32 madr, bcr, chcr, tadr; } idma[13]{};
    struct ITimer { u64 count; u32 mode; u64 target; u32 frac; } it[6]{};
    u32 rdram_sdevid{}, mch_ricm{}, mch_drd{};
    u8 cd_istat{}, cd_scmd{}; std::deque<u8> cd_sres;
    Cdvd cd;
    Spu2 spu;
    std::map<u32, u32> rpc_clients;              // EE client struct -> server id
    std::map<std::pair<u32, u32>, u64> rpc_calls;   // (server id, function), counted while a stall is sampled
    bool fast_boot{false}, boot_patched{};   // off: the BIOS detects and starts the disc by itself
    std::array<u8, 0x400> nvram{}; bool nvram_ready{};   // the console's settings memory; survives reset()
    bool insert_disc(const std::filesystem::path& p, std::string& error);   // on success error may hold a warning
    void eject_disc();
    bool ps1_mode{}; u32 ps1_frac{};   // IOP restarted as a PlayStation by PS1DRV
    std::vector<u8> ps1_exe;   // a PS-X EXE to start in place of the PlayStation BIOS shell (tests and homebrew)
    bool ps1_exe_started{}; u64 ps1_since{};
    void ps1_reset();
    void ps1_hook();
    void gpu_reset();
    void gpu_write(u8 port, u32 v);    // port: Pgpu::GP0, GP1 or DMA
    void gpu_retry();
    u32 gpu_stat() const;
    u32 gpu_read();
    void sif2_pump();
    void gpu_tick(u32 iop_cycles);
    void patch_boot();
    // Forced tower field of the start-up screen (towers.cpp). The EE calls tower_hook() when it reaches these two
    // addresses, so the recompiler keeps both at the start of a block and never links to them.
    static constexpr u32 kTowerEntry = 0x0021D428, kTowerReturn = 0x0021629C;
    static bool tower_address(u32 va) { return va == kTowerEntry || va == kTowerReturn; }
    bool full_towers{false};   // takes effect at the next boot
    bool towers_lent{}; std::array<u8, 21 * 22> towers_saved{};   // the boot history OSDSYS had before
    void tower_hook(u32 pc);
    u8 cd_read(u32 reg); void cd_write(u32 reg, u8 v);
    void cd_tick(s32 iop_cycles);
    // SIO2 with one DualShock in port 1 (digital until software switches it to analog)
    struct Sio2 {
        u32 send3[16]{}, ctrl{}, recv1{0x1D100}, in_block{};
        std::vector<u8> in; std::deque<u8> out;
        bool config{}, analog{};
        std::vector<u64> seen;   // distinct exchanges already written to the pad log
        u32 mask{0x3F};     // poll bytes selected by command 0x4F; bits 6-17 are the DualShock 2 pressures
    } sio2;
    u8 stick[4] = {0x80, 0x80, 0x80, 0x80};   // right x, right y, left x, left y (0x80 = centre)
    u8 fogv{255};           // fog coefficient of the next vertex
    u16 buttons{};          // active-high, PS1/PS2 pad bit order
    u64 pad_polls{};
    std::string tty, partial_ee, partial_iop;
    u32 overlaps{};   // "VBLANK OVERLAP" lines seen; only the first few are kept
    std::map<std::string, u64> imports;
    u64 frames{}, sif0_words{}, sif1_words{};
    // Stall report: when the console log, the disc and the picture stay quiet for stall_frames, sample for a while and
    // write what the CPUs are looping on into the log. A moving loading bar counts as progress.
    struct Stall {
        u32 quiet{}, reports{}; bool sampling{};
        u32 asked{};   // F9: frames left of a report that was asked for
        size_t tty_size{}; u64 sectors{}, prims{}, uploads{}, packets{}, sif0{}, sif1{}, pads{};
        std::map<u32, u32> ee_pc, iop_pc, ee_io, iop_io;
        std::map<std::string, u64> imports;
        struct SdCall { u32 fn, a0, a1, a2, a3, a4, ra, ret; bool returned; };
        std::vector<SdCall> sd;   // first libsd transfer calls seen while sampling
        u64 screens[8]{}; u32 nscreens{};   // recent pictures, so that flipping between two buffers is not "change"
    } stall;
    u32 stall_frames{480};
    void request_report() { stall.asked = 5; }   // sample 4 frames and report, stalled or not
    struct Event { u64 frame; u32 ee, iop; const char* what; u32 a, b; };
    std::vector<Event> events = std::vector<Event>(4096);
    u32 ntrace{};
    void trace(const char* what, u32 a, u32 b) { events[ntrace++ & 4095] = {frames, ee.pc, iop.pc, what, a, b}; }
    Ipu ipu;   // MPEG decoder (ipu.cpp)
    // Fallback for movies that do not play: bypass the IPU and report every movie as already finished
    bool skip_fmv{false}; u32 skip_cmd{};   // skip_cmd: last IPU command seen while bypassing
    // The two IPU DMA channels (4 in, 3 out). Unlike the other channels they move only what the IPU takes.
    bool ipu_dma_in();    // fill the input FIFO; true if anything changed
    bool ipu_dma_out();   // drain the output; true if anything changed
    void ipu_sync();      // run the IPU and its channels until both stall
    std::vector<u32> frame = std::vector<u32>(1024 * 1024);
    int frame_w{640}, frame_h{448};

    System();
    bool load_bios(const std::filesystem::path& p);
    void reset();
    void run_frame();
    void ee_irq(int n) { intc_stat |= 1u << n; }
    void iop_irq(int n) { istat |= 1u << n; }
    std::string romver() const;
    struct RomEntry { std::string name; u32 offset, size; };
    std::vector<RomEntry> romdir() const;

    u32 ee_read(u32 pa, int size); void ee_write(u32 pa, u32 v, int size);
    u64 ee_read64(u32 pa); void ee_write64(u32 pa, u64 v);
    void ee_read128(u32 pa, Q& q); void ee_write128(u32 pa, const Q& q);
    u32 iop_read(u32 va, int size); void iop_write(u32 va, u32 v, int size);
    void print(std::string& line, char c, const char* tag);
    std::set<std::string> noted;
    void note(const std::string& msg) { if (noted.size() < 64 && noted.insert(msg).second) tty += "[EMU] " + msg + "\n"; }
private:
    u32 ee_io_read(u32 a); void ee_io_write(u32 a, u32 v);
    u8* ee_ptr(u32 pa);
    void dma_start(int ch);
    void dma_run(int ch);   // moves data until the channel ends, or until its VIF stops it
    void vif_fbrst(int unit, u32 v);
    void dma_done(int ch);
    u8* dma_ptr(u32 madr) { return (madr & 0x80000000u) ? &spr[madr & 0x3FF0] : &ram[madr & 0x01FFFFF0]; }
    void source_chain(Chan& d, const Q& tag);
    void dma_poll();
    void iop_dma(int ch);
    u32 spu_addr(u32 off) const;
    u16 spu_read(u32 off); void spu_write(u32 off, u16 v);
    void spu_touch(u32 from, u32 words);
    void spu_block(int core, int n);
    void spu_sample();
    void spu_dma(int ch);
    void spu_tick(u32 ee_cycles);
    void sio2_run();
    void cd_command(u8 c);
    void cd_s_command(u8 c);
    void nvram_defaults(); u32 nvram_area(u8 area) const;
    void cd_read_key(u32 arg);
    void cd_finish();
    void cd_dma();
    void cd_sticky_update();
    void sio2_deliver();
    void pad(const std::vector<u8>& cmd, std::vector<u8>& res);
    void iop_dma_done(int ch);
    void gpu_push(u32 type, u32 value);
    bool gpu_try(u8 port, u32 v);
    bool gpu_take(u32& word);
    bool gpu_stream(u32& word);
    bool gpu_dma();
    void gpu_dma_end();
    void iop_hook();
    void timers(u32 ee_cycles, u32 iop_cycles);
    void stall_check();
    bool screen_changed();
    void stall_report(bool asked = false);
};

inline u32 phys_iop(u32 a) { return a >= 0xFFFE0000 ? a : a & 0x1FFFFFFF; }
} // namespace ps2
