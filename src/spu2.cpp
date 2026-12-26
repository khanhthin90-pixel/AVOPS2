// SPU2: two cores of 24 ADPCM voices with Gaussian interpolation, ADSR envelopes, volume sweeps, noise and pitch
// modulation, plus PCM AutoDMA, mixed to 48 kHz stereo. Voices also drive NAX, ENDX, ENVX and the IRQA interrupt.
// Reverb (the effect send) is not emulated. Behaviour follows PCSX2 (pcsx2/SPU2).
#include "ps2.hpp"
namespace ps2 {
namespace {
constexpr u32 kCore = 0x400, kPmon = 0x180, kNon = 0x184, kVmixl = 0x188, kVmixr = 0x190, kMmix = 0x198,
              kAttr = 0x19A, kIrqa = 0x19C, kKon = 0x1A0, kKoff = 0x1A4, kTsa = 0x1A8, kData = 0x1AC,
              kAdmas = 0x1B0, kVoice = 0x1C0, kEndx = 0x340, kIrqInfo = 0x7C2;
// Per-core volumes live above both register blocks, 0x28 bytes apart
constexpr u32 kExt = 0x760, kExtStride = 0x28, kMvol = 0, kAvol = 8, kBvol = 0xC, kMvolx = 0x10;
constexpr u32 kEePerSample = 6144;   // 294.912 MHz / 48 kHz
constexpr size_t kOutLimit = 48000;  // values kept when nothing takes them (half a second)

inline s32 clamp16(s32 x) { return std::clamp(x, -0x8000, 0x7FFF); }

// One step of the envelope generator shared by ADSR and volume sweeps: how fast the timer runs and how far to move
struct Rate { u32 inc; s32 step; };
Rate rate(u32 shift, s32 step, bool expo, bool down, s32 level) {
    Rate r{0x8000u >> std::max(0, (int)shift - 11), step * (1 << std::max(0, 11 - (int)shift))};
    if (expo) {
        if (!down && level > 0x6000) r.inc >>= 2;
        if (down) r.step = (r.step * level) >> 15;
    }
    return r;
}

void adsr_step(Spu2::Voice& v, u16 a1, u16 a2) {
    bool down = false, expo = false;
    u32 shift = 0; s32 step = 0, target = 0;
    switch (v.phase) {
    case 1: expo = a1 & 0x8000; shift = (a1 >> 10) & 31; step = 7 - ((a1 >> 8) & 3); target = 0x7FFF; break;
    case 2: down = expo = true; shift = (a1 >> 4) & 15; step = -8; target = ((a1 & 15) + 1) << 11; break;
    case 3: expo = a2 & 0x8000; down = a2 & 0x4000; shift = (a2 >> 8) & 31; step = 7 - ((a2 >> 6) & 3);
            if (down) step = ~step; break;
    default: down = true; expo = a2 & 0x20; shift = a2 & 31; step = -8; break;
    }
    const Rate r = rate(shift, step, expo, down, v.level);
    v.counter += std::max<u32>(1, r.inc);
    if (v.counter >= 0x8000) { v.counter = 0; v.level = std::clamp(v.level + r.step, 0, 0x7FFF); }
    if (v.phase == 3) { if (!v.level) v.phase = 0; }
    else if (down ? v.level <= target : v.level >= target) v.phase = v.phase == 4 ? 0 : (u8)(v.phase + 1);
}

// A volume register: bit 15 clear = fixed level, set = sweeping
s32 volume_step(Spu2::Volume& v, u16 reg) {
    if (!(reg & 0x8000)) return v.value = (s16)(u16)(reg << 1);
    const bool expo = reg & 0x4000, down = reg & 0x2000, neg = reg & 0x1000;
    const u32 shift = (reg >> 2) & 31;
    s32 step = 7 - (reg & 3);
    if (down) step = ~step;
    const Rate r = rate(shift, step, expo, down, v.value);
    v.counter += ((reg & 3) != 3 && shift != 31) ? std::max<u32>(1, r.inc) : r.inc;
    if (v.counter >= 0x8000) {
        v.counter = 0;
        const s32 by = neg && !(expo && down) ? -r.step : r.step;
        const s32 lo = !down ? -0x8000 : (neg && !expo ? -0x8000 : 0), hi = down && neg && !expo ? 0 : 0x7FFF;
        v.value = std::clamp(v.value + by, lo, hi);
    }
    return v.value;
}

// 4-point Gaussian interpolation weights, generated with the formula documented by nocash / Near
struct Gauss {
    s16 w[256][4];
    Gauss() {
        double t[512], sum = 0;
        const double pi = 3.14159265358979323846;
        for (int n = 0; n < 512; n++) {
            const double k = 0.5 + n, s = std::sin(pi * k * 2.048 / 1024);
            const double a = (std::cos(pi * k * 2.0 / 1023) - 1) * 0.50, b = (std::cos(pi * k * 4.0 / 1023) - 1) * 0.08;
            t[511 - n] = s * (a + b + 1.0) / k;
        }
        for (double n : t) sum += n;
        for (double& n : t) n *= 0x7F80 * 128 / sum;
        for (int p = 0; p < 256; p++) {
            const double diff = (t[p] + t[p + 256] + t[511 - p] + t[255 - p] - 0x7F80) / 4;
            w[255 - p][0] = (s16)std::round(t[p] - diff);
            w[255 - p][1] = (s16)std::round(t[p + 256] - diff);
            w[255 - p][2] = (s16)std::round(t[511 - p] - diff);
            w[255 - p][3] = (s16)std::round(t[255 - p] - diff);
        }
    }
};
const Gauss gauss;
}

Spu2::Spu2() {
    out.reserve(kOutLimit);
    for (u32 c = 0; c < 2; c++) {   // power-on values: every voice and input routed, input volumes full, master silent
        const u32 b = c * kCore, e = kExt + c * kExtStride;
        for (u32 r : {kVmixl, kVmixl + 4, kVmixr, kVmixr + 4}) { reg[(b + r) >> 1] = 0xFFFF; reg[(b + r + 2) >> 1] = 0x00FF; }
        reg[(b + kMmix) >> 1] = c ? 0xFFC : 0xFF0;
        for (u32 r : {kAvol, kAvol + 2, kBvol, kBvol + 2}) reg[(e + r) >> 1] = 0x7FFF;
    }
}

u32 System::spu_addr(u32 off) const { return (((u32)spu.reg[off >> 1] << 16) | spu.reg[(off >> 1) + 1]) & 0xFFFFF; }

// An access to [from, from + words) raises the IRQ for every core watching an address inside it
void System::spu_touch(u32 from, u32 words) {
    for (int c = 0; c < 2; c++) {
        if (!(spu.reg[(c * kCore + kAttr) >> 1] & 0x40)) continue;
        if (((spu_addr(c * kCore + kIrqa) - from) & 0xFFFFF) >= words) continue;
        u16& info = spu.reg[kIrqInfo >> 1];
        if (info & (4 << c)) continue;   // once, until software disables and re-enables the IRQ
        info |= (u16)(4 << c);
        spu.irqs++;
        iop_irq(9);
    }
}

// A voice enters the 16-byte block at v.cur: header flags, then 28 samples of 4-bit ADPCM
void System::spu_block(int c, int n) {
    Spu2::Voice& v = spu.voice[c][n];
    const u16 head = spu.ram[v.cur];
    v.flags = (u8)(head >> 8);
    if ((v.flags & 4) && !v.lsa_set) v.lsa = v.cur;
    static const s32 f[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    const u32 shift = head & 15, id = (head >> 4) & 15;
    const s32 f0 = id < 5 ? f[id][0] : 0, f1 = id < 5 ? f[id][1] : 0;
    std::memcpy(v.pcm, v.pcm + 28, 3 * sizeof(s16));
    for (int k = 0; k < 28; k++) {
        const u16 word = spu.ram[(v.cur + 1 + k / 4) & 0xFFFFF];
        const s32 raw = (s16)(u16)(((word >> (4 * (k & 3))) & 15) << 12);
        const s32 x = clamp16((raw >> shift) + ((f0 * v.p1 + f1 * v.p2 + 32) >> 6));
        v.pcm[3 + k] = (s16)x;
        v.p2 = v.p1; v.p1 = x;
    }
    spu_touch(v.cur, 8);
}

u16 System::spu_read(u32 off) {
    const int c = off >= kCore && off < 2 * kCore;
    const u32 o = off < kExt ? off - c * kCore : off;
    if (off < kExt) {
        if (o < 0x180) {
            const Spu2::Voice& v = spu.voice[c][o >> 4];
            if ((o & 0xF) == 0xA) return (u16)v.level;
            if ((o & 0xF) == 0xC) return (u16)v.vl.value;
            if ((o & 0xF) == 0xE) return (u16)v.vr.value;
        }
        if (o >= kVoice && o < kVoice + 24 * 12) {
            const Spu2::Voice& v = spu.voice[c][(o - kVoice) / 12];
            const u32 nax = (v.cur + 1 + std::min<u32>(v.pos >> 14, 6)) & 0xFFFFF, f = (o - kVoice) % 12;
            if (f == 4) return (u16)(v.lsa >> 16);
            if (f == 6) return (u16)v.lsa;
            if (f == 8 && v.running) return (u16)(nax >> 16);
            if (f == 10 && v.running) return (u16)nax;
        }
    } else if (off < kExt + 2 * kExtStride) {
        const u32 core = (off - kExt) / kExtStride, r = (off - kExt) % kExtStride;
        if (r == kMvolx || r == kMvolx + 2) return (u16)spu.mvol[core][(r - kMvolx) / 2].value;
    }
    return spu.reg[off >> 1];
}

void System::spu_write(u32 off, u16 val) {
    spu.reg[off >> 1] = val;
    if (off >= kExt) return;
    const int c = off >= kCore;
    const u32 o = off - c * kCore;
    if (o == kAttr) {
        if (!(val & 0x40)) spu.reg[kIrqInfo >> 1] &= (u16)~(4 << c);
    } else if (o == kAdmas) {
        spu.adma_req[c] = true;   // switching AutoDMA on asks for data at once
        if (!(val & (1 << c))) std::memset(spu.adma_buf[c], 0, sizeof spu.adma_buf[c]);
    } else if (o == kTsa || o == kTsa + 2) {
        spu.tsa[c] = spu_addr(c * kCore + kTsa);
    } else if (o == kData) {
        spu_touch(spu.tsa[c], 1);
        spu.ram[spu.tsa[c]] = val;
        spu.tsa[c] = (spu.tsa[c] + 1) & 0xFFFFF;
    } else if (o == kKon || o == kKon + 2 || o == kKoff || o == kKoff + 2) {
        const int first = (o & 2) ? 16 : 0;
        for (int b = 0; b < 16 && first + b < 24; b++) {
            if (!(val & (1 << b))) continue;
            const int n = first + b;
            Spu2::Voice& v = spu.voice[c][n];
            if (o >= kKoff) {
                if (v.phase) { v.phase = 4; v.counter = 0; }
                continue;
            }
            v.running = v.env = true; v.lsa_set = false; v.pos = 0;
            v.phase = 1; v.counter = 0; v.level = 0;
            v.p1 = v.p2 = v.last = 0; std::memset(v.pcm, 0, sizeof v.pcm);
            v.cur = spu_addr(c * kCore + kVoice + n * 12) & ~7u;
            spu.reg[(c * kCore + kEndx + (n >= 16 ? 2 : 0)) >> 1] &= (u16)~(1 << (n & 15));
            spu_block(c, n);
        }
    } else if (o >= kVoice && o < kVoice + 24 * 12 && ((o - kVoice) % 12 == 4 || (o - kVoice) % 12 == 6)) {
        Spu2::Voice& v = spu.voice[c][(o - kVoice) / 12];
        v.lsa = spu_addr(c * kCore + kVoice + (o - kVoice) / 12 * 12 + 4) & ~7u;
        v.lsa_set = true;
    } else if (o == kEndx || o == kEndx + 2) spu.reg[off >> 1] = 0;
}

// IOP DMA channel 4 (core 0) or 7 (core 1)
void System::spu_dma(int ch) {
    IDma& d = idma[ch];
    const int c = ch == 7;
    const u32 bytes = std::min<u32>((d.bcr & 0xFFFF) * (d.bcr >> 16) * 4, 2u << 20);
    const bool to_spu = d.chcr & 1;
    spu.dmas++;
    spu.log[spu.nlog++ & 15] = {(u32)ch, d.chcr, spu.tsa[c], d.madr, bytes, spu.reg[(c * kCore + kAdmas) >> 1]};
    if (to_spu && (spu.reg[(c * kCore + kAdmas) >> 1] & (1 << c))) {
        // AutoDMA: the SPU2 fetches 0x400 bytes each time half of its input buffer is free, ahead of playing them.
        // Drivers read MADR to find out where playback is, so it has to run that far ahead (GTA Vice City checks).
        spu.adma_left[c] = bytes;
        if (!bytes) iop_dma_done(ch);
        return;
    }
    u32& a = spu.tsa[c];
    spu_touch(a, bytes / 2);
    for (u32 k = 0; k < bytes; k += 2, a = (a + 1) & 0xFFFFF) {
        u8* m = &iram[(d.madr + k) & 0x1FFFFF];
        if (to_spu) std::memcpy(&spu.ram[a], m, 2); else std::memcpy(m, &spu.ram[a], 2);
    }
    // The data is already copied, but the channel stays busy and the interrupt comes later: the bus moves about
    // 64 bytes per 48 kHz sample. Drivers may set up their completion handler after starting the transfer.
    spu.dma_left[c] = bytes;
    if (!bytes) iop_dma_done(ch);
}

// One 48 kHz tick: move the DMAs on, run all 48 voices and mix them into one stereo pair
void System::spu_sample() {
    s32 pcm_in[2][2] = {};
    for (int c = 0; c < 2; c++) {
        if (spu.dma_left[c]) {
            IDma& d = idma[c ? 7 : 4];
            const u32 n = std::min<u32>(64, spu.dma_left[c]);
            if (!(d.chcr & 0x01000000)) spu.dma_left[c] = 0;   // stopped by software
            else {
                d.madr += n;
                if (!(spu.dma_left[c] -= n)) { d.bcr &= 0xFFFF; iop_dma_done(c ? 7 : 4); }
            }
        }
        if (!(spu.outpos & 0xFF)) spu.adma_req[c] = true;   // playback moved to the other half
        if (spu.adma_left[c]) {
            IDma& d = idma[c ? 7 : 4];
            if (!(d.chcr & 0x01000000)) spu.adma_left[c] = 0;   // stopped by software
            else if (spu.adma_req[c]) {
                s16* half = &spu.adma_buf[c][((spu.outpos >> 8) ^ 1) * 512];
                const u32 n = std::min<u32>(0x400, spu.adma_left[c]);
                std::memset(half, 0, 0x400);
                for (u32 k = 0; k + 1 < n; k += 2) std::memcpy(&half[k / 2], &iram[(d.madr + k) & 0x1FFFFF], 2);
                spu.adma_req[c] = false;
                d.madr += n;
                if (!(spu.adma_left[c] -= n)) { d.bcr &= 0xFFFF; iop_dma_done(c ? 7 : 4); }
            }
        }
        if (spu.reg[(c * kCore + kAdmas) >> 1] & (1 << c)) {
            const u32 at = (spu.outpos >> 8) * 512 + (spu.outpos & 0xFF);
            for (int k = 0; k < 2; k++) { pcm_in[c][k] = spu.adma_buf[c][at + k * 256]; spu.adma_buf[c][at + k * 256] = 0; }
        }
    }

    // The SPU2 records its own signals into the start of sound memory; programs read them back to follow playback
    auto capture = [&](u32 base, s32 value) {
        spu_touch(base + spu.outpos, 1);
        spu.ram[base + spu.outpos] = (u16)value;
    };

    s32 mixed[2] = {};   // core 0's result first feeds core 1 as its external input
    for (int c = 0; c < 2; c++) {
        const u32 b = c * kCore, e = kExt + c * kExtStride;
        auto R = [&](u32 r) { return spu.reg[r >> 1]; };
        auto bits = [&](u32 r) { return (u32)R(b + r) | ((u32)R(b + r + 2) << 16); };
        const u32 pmon = bits(kPmon), non = bits(kNon), vmixl = bits(kVmixl), vmixr = bits(kVmixr);

        // noise generator of this core
        const u32 clk = (R(b + kAttr) >> 8) & 0x3F, level = (0x8000u >> (clk >> 2)) << 16;
        static const u16 freq_add[5] = {0, 84, 140, 180, 210};
        u32& cnt = spu.noise_cnt[c];
        cnt += 0x10000 + freq_add[clk & 3];
        if ((cnt & 0xFFFF) >= freq_add[4]) cnt += 0x10000 - freq_add[clk & 3];
        if (level && cnt >= level) {
            cnt %= level;
            const u16 x = spu.noise_out[c];
            const u32 parity = ((x >> 15) ^ (x >> 12) ^ (x >> 11) ^ (x >> 10) ^ 1) & 1;
            spu.noise_out[c] = (u16)((x << 1) | parity);
        }

        const u32 vmixel = bits(kVmixl + 4), vmixer = bits(kVmixr + 4);
        s32 left = 0, right = 0, wet_left = 0, wet_right = 0;
        for (int n = 0; n < 24; n++) {
            Spu2::Voice& v = spu.voice[c][n];
            s32 x = 0;
            if (!v.running) {
                if (n == 1 || n == 3) capture((c ? 0xC00 : 0x400) + (n == 3 ? 0x200 : 0), 0);
                continue;
            }
            if (v.phase) {
                if ((non >> n) & 1) x = (s16)spu.noise_out[c];
                else {
                    const s16* w = gauss.w[(v.pos >> 4) & 0xFF];
                    const s16* s = &v.pcm[v.pos >> 12];
                    x = ((w[0] * s[0]) >> 15) + ((w[1] * s[1]) >> 15) + ((w[2] * s[2]) >> 15) + ((w[3] * s[3]) >> 15);
                }
                adsr_step(v, R(b + n * 16 + 6), R(b + n * 16 + 8));
                if (!v.phase) v.level = 0;
                x = (x * v.level) >> 15;
                const s32 l = (x * volume_step(v.vl, R(b + n * 16))) >> 15;
                const s32 r = (x * volume_step(v.vr, R(b + n * 16 + 2))) >> 15;
                if ((vmixl >> n) & 1) left += l;
                if ((vmixr >> n) & 1) right += r;
                if ((vmixel >> n) & 1) wet_left += l;
                if ((vmixer >> n) & 1) wet_right += r;
            }
            v.last = x;
            if (n == 1 || n == 3) capture((c ? 0xC00 : 0x400) + (n == 3 ? 0x200 : 0), x);
            v.env = v.phase != 0;

            s32 pitch = R(b + n * 16 + 4);
            if (n && ((pmon >> n) & 1)) pitch = std::clamp((pitch * (0x8000 + spu.voice[c][n - 1].last)) >> 15, 0, 0x3FFF);
            v.pos += std::min<u32>((u32)pitch, 0x3FFF);
            if (v.pos < (28u << 12)) continue;
            v.pos -= 28u << 12;
            if (v.flags & 1) {   // end of sample: jump to the loop point, muted unless it loops
                spu.reg[(b + kEndx + (n >= 16 ? 2 : 0)) >> 1] |= (u16)(1 << (n & 15));
                if (!(v.flags & 2)) { v.env = false; v.phase = 0; v.level = 0; }
                v.cur = v.lsa;
            } else v.cur = (v.cur + 8) & 0xFFFFF;
            spu_block(c, n);
        }

        // MMIX: which of voices, PCM input and external input reach this core's direct output
        const u16 mmix = R(b + kMmix);
        s32 dry[2] = {0, 0};
        const s32 voices[2] = {clamp16(left), clamp16(right)};
        const u32 area = c ? 0x1800 : 0x1000;   // dry left, dry right, wet left, wet right
        capture(area, voices[0]); capture(area + 0x200, voices[1]);
        capture(area + 0x400, clamp16(wet_left)); capture(area + 0x600, clamp16(wet_right));
        for (int k = 0; k < 2; k++) {
            const s32 input = (pcm_in[c][k] * (s16)R(e + kBvol + k * 2)) >> 15;
            if (mmix & (0x800 >> k)) dry[k] += voices[k];
            if (mmix & (0x80 >> k)) dry[k] += input;
            if (c && (mmix & (0x8 >> k))) dry[k] += (mixed[k] * (s16)R(e + kAvol + k * 2)) >> 15;
            mixed[k] = (clamp16(dry[k]) * volume_step(spu.mvol[c][k], R(e + kMvol + k * 2))) >> 15;
        }
        if (!c) { capture(0x800, mixed[0]); capture(0xA00, mixed[1]); }
    }
    spu.outpos = (spu.outpos + 1) & 0x1FF;
    if (spu.out.size() >= kOutLimit) spu.out.clear();
    spu.out.push_back((s16)clamp16(mixed[0]));
    spu.out.push_back((s16)clamp16(mixed[1]));
}

void System::spu_tick(u32 ee_cycles) {
    for (spu.frac += ee_cycles; spu.frac >= kEePerSample; spu.frac -= kEePerSample) spu_sample();
}
} // namespace ps2
