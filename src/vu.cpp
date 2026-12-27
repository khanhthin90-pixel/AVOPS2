// Vector units (VU0 micro, VU1) and the VIF that feeds them.
// VIF commands and UNPACK formats follow ps2tek; opcode tables, pipeline latencies and the
// corner cases ps2tek does not cover were checked against PCSX2 (VUops.cpp, Vif_Unpack.cpp,
// Vif_Codes.cpp, microVU_Lower.inl). The code here is written for this project.
// Simplifications: a microprogram runs to completion the moment it is started, XGKICK sends its
// packet one instruction pair late, results are IEEE (not the VU's round-toward-zero), D/T debug bits are ignored.
#include "ps2.hpp"
#include <array>
#include <chrono>
#include <unordered_map>
#include <string>
#include <emmintrin.h>
#if defined(_M_X64) || defined(__x86_64__)
#define VUJIT 1
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif
// as in jit.cpp: AVOPS2_TEST_MSABI runs the Windows calling convention on Linux
#if defined(_WIN32) || defined(AVOPS2_TEST_MSABI)
#define VUJIT_WIN64 1
#endif
#if defined(AVOPS2_TEST_MSABI) && !defined(_WIN32)
#define VUJIT_ABI __attribute__((ms_abi))
#else
#define VUJIT_ABI
#endif
#endif
#ifdef _MSC_VER
#define VU_INLINE __forceinline
#define VU_NOINLINE __declspec(noinline)
#else
#define VU_INLINE inline __attribute__((always_inline))
#define VU_NOINLINE __attribute__((noinline))
#endif
namespace ps2 {
// One decoded instruction pair. Entries are checked against micro memory on every use, so a program
// uploaded over another one (MPG, or the EE writing micro memory directly) is simply decoded again.
struct VuPair {
    u64 raw; bool valid;
    u8 kind, k, src, fs, ft, fd, dest, sel; bool to_acc;   // upper instruction
    u8 lop; bool fdiv, efu;
    u8 nvf, nvi, vfreg[4], vfmask[4], vireg[4];            // registers whose latency can stall the pair
    u8 wr_reg, wr_mask;                                    // VF written by the lower instruction
};
struct VuCacheJit;   // the VU1 recompiler and its blocks
struct VuCache {
    VuPair unit[2][2048]{};
    std::shared_ptr<VuCacheJit> jit;
    u8 seen[0x4000]{}; bool scanned = false, reads_flags = true;   // VU1 micro memory as last checked for flag readers
};
namespace {
inline double now_us() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
enum { U_ARITH, U_MINMAX, U_OPM, U_ITOF, U_FTOI, U_ABS, U_CLIP, U_NOP, U_UNKNOWN };
enum { ADD, SUB, MADD, MSUB, MUL, MAXI, MINI, NONE };
enum { BC, VEC, QREG, IREG };
const u8 REV4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};   // dest (x = 8) <-> SSE lane order (x = bit 0)
alignas(16) const s32 LANES[16][4] = {   // x, y, z, w for each dest field (x = 8)
    {0, 0, 0, 0},   {0, 0, 0, -1},   {0, 0, -1, 0},   {0, 0, -1, -1},   {0, -1, 0, 0},   {0, -1, 0, -1},   {0, -1, -1, 0},   {0, -1, -1, -1},
    {-1, 0, 0, 0},  {-1, 0, 0, -1},  {-1, 0, -1, 0},  {-1, 0, -1, -1},  {-1, -1, 0, 0},  {-1, -1, 0, -1},  {-1, -1, -1, 0},  {-1, -1, -1, -1}};
VU_INLINE __m128i lanes(u32 dest) { return _mm_load_si128((const __m128i*)LANES[dest & 15]); }
inline __m128i pick(__m128i mask, __m128i a, __m128i b) { return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b)); }
inline __m128i load4(const Q& q) { return _mm_loadu_si128((const __m128i*)q.w); }
inline void store4(Q& q, __m128i v) { _mm_storeu_si128((__m128i*)q.w, v); }
// in() for four lanes at once
inline __m128 in4(__m128i b) {
    const __m128i e = _mm_and_si128(b, _mm_set1_epi32(0x7F800000));
    const __m128i zero = _mm_cmpeq_epi32(e, _mm_setzero_si128()), top = _mm_cmpeq_epi32(e, _mm_set1_epi32(0x7F800000));
    b = _mm_andnot_si128(_mm_and_si128(zero, _mm_set1_epi32(0x7FFFFFFF)), b);
    b = _mm_or_si128(b, _mm_and_si128(top, _mm_set1_epi32(0x007FFFFF)));
    b = _mm_andnot_si128(_mm_and_si128(top, _mm_set1_epi32(0x00800000)), b);
    return _mm_castsi128_ps(b);
}
inline __m128 abs4(__m128 v) { return _mm_and_ps(v, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF))); }
// Lanes whose single-precision result might overflow or underflow: those take the exact scalar path
inline __m128 risky_sum(__m128 r) {
    const __m128 m = abs4(r);
    return _mm_or_ps(_mm_cmpge_ps(m, _mm_set1_ps(3.4028234663852886e38f)),
                     _mm_and_ps(_mm_cmple_ps(m, _mm_set1_ps(1.1754943508222875e-38f)), _mm_cmpneq_ps(r, _mm_setzero_ps())));
}
inline __m128 risky_product(__m128 r, __m128 x, __m128 y) {
    const __m128 m = abs4(r), zero = _mm_setzero_ps();
    return _mm_or_ps(_mm_cmpge_ps(m, _mm_set1_ps(3.4028234663852886e38f)),
                     _mm_and_ps(_mm_cmple_ps(m, _mm_set1_ps(1.1754943508222875e-38f)), _mm_and_ps(_mm_cmpneq_ps(x, zero), _mm_cmpneq_ps(y, zero))));
}
constexpr u32 MAX_PAIRS = 1u << 20;   // runaway guard

inline float fl(u32 b) { float f; std::memcpy(&f, &b, 4); return f; }
inline u32 bits(float f) { u32 b; std::memcpy(&b, &f, 4); return b; }
// VU operands: denormals are zero, there is no infinity or NaN
inline float in(u32 b) {
    const u32 e = b & 0x7F800000;
    if (!e) b &= 0x80000000; else if (e == 0x7F800000) b = (b & 0x80000000) | 0x7F7FFFFF;
    return fl(b);
}
inline u32 out(double v) {   // result without flags
    const double m = std::fabs(v);
    if (v != v) return 0x7F7FFFFF;
    if (m > 3.4028234663852886e38) return std::signbit(v) ? 0xFF7FFFFF : 0x7F7FFFFF;
    if (m != 0 && m < 1.1754943508222875e-38) return std::signbit(v) ? 0x80000000 : 0;
    return bits((float)v);
}
inline s32 order(u32 b) { return (b & 0x80000000) ? (s32)(b ^ 0x7FFFFFFF) : (s32)b; }   // MAX / MINI compare
inline s32 sext(u32 v, int n) { return (s32)(v << (32 - n)) >> (32 - n); }

// The registers one unit works on. VU0 shares them with COP2 macro mode (held in Ee).
struct Regs { Q* vf; Q* acc; u16* vi; u32 *status, *mac, *clip, *r, *i, *q, *p; };

struct Core {
    System& s; Regs g; const bool vu1;
    u8* code; u8* data; u32 cmask, qmask;
    VuPair* cache;
    u64 vfmax[32]{};                                    // latest of vfr[reg][0..3]

    u64 cyc = 0;
    u64 vfr[32][4]{}, vir[16]{};                       // cycle at which a register can be read
    struct Flag { u64 at; u32 mac, stat, clip; bool m, c; } fq[8]{}; u32 fh = 0, ft_ = 0;
    u32 clip_now;
    s32 kick = -1;                                      // XGKICK waiting for the next pair to finish
    bool qpend = false, ppend = false; u64 qat = 0, pat = 0; u32 qval = 0, qst = 0, pval = 0;
    int old_reg = 0, new_old_reg = 0; u16 old_val = 0, new_old_val = 0;   // integer branch hazard
    // VF write of the upper instruction, committed after the lower one has read its operands
    int uw = 0;
    struct JitFrame {                                   // scratch of the recompiled code (vu_jit.inl)
        Q* regs; Q up;
        u32 slot[8], tmp[8], due, taken, target, old_val;
        s32 budget;
    } jf{};

    // scan: false when the recompiler will decide about the flags itself
    Core(System& sys, Regs regs, bool one, bool scan = true) : s(sys), g(regs), vu1(one) {
        code = s.vu.data() + (one ? 0x8000 : 0); data = s.vu.data() + (one ? 0xC000 : 0x4000);
        cmask = one ? 0x3FF8 : 0x0FF8; qmask = one ? 0x3FF : 0xFF;
        clip_now = *g.clip;
        if (!s.vucache) s.vucache = std::make_shared<VuCache>();
        cache = s.vucache->unit[one];
        if (one && s.vu_flag_hack && scan) flags = scan_flag_readers(*s.vucache, code);
    }

    // The idea of microVU's flag hack: MAC / status flags cost time on every FMAC instruction and most programs never
    // look at them. Nothing outside VU1 can read its flags, so they are only kept while some instruction in VU1 micro
    // memory reads them (FSEQ, FSAND, FSOR, FMEQ, FMAND, FMOR). Clip flags are always kept.
    bool flags = true;
    static bool scan_flag_readers(VuCache& c, const u8* code) {
        if (c.scanned && !std::memcmp(c.seen, code, 0x4000)) return c.reads_flags;
        std::memcpy(c.seen, code, 0x4000);
        c.scanned = true;
        return c.reads_flags = reads_flag_registers(code);
    }
    static bool reads_flag_registers(const u8* code) {
        for (int i = 0; i < 2048; i++) {
            u32 l, u; std::memcpy(&l, code + i * 8, 4); std::memcpy(&u, code + i * 8 + 4, 4);
            const u32 top = l >> 25;
            if (!(u >> 31) && (top == 0x14 || top == 0x16 || top == 0x17 || top == 0x18 || top == 0x1A || top == 0x1B)) return true;
        }
        return false;
    }

    u8* mem(u32 qaddr) {
        // VU0 sees VU1's float registers at 0x4000 of its data space
        if (!vu1 && (qaddr & 0x400) && (qaddr & 0x3FF) < 32) return (u8*)&s.vu1.vf[qaddr & 31];
        return data + (qaddr & qmask) * 16;
    }
    void load(u32 qaddr, u32 dest, u32 reg) {
        if (!reg || (int)reg == uw) return;
        const u8* p = mem(qaddr);
        if (dest == 15) { std::memcpy(g.vf[reg].w, p, 16); return; }
        for (int c = 0; c < 4; c++) if (dest & (8 >> c)) std::memcpy(&g.vf[reg].w[c], p + c * 4, 4);
    }
    void save(u32 qaddr, u32 dest, const Q& v) {
        u8* p = mem(qaddr);
        if (dest == 15) { std::memcpy(p, v.w, 16); return; }
        for (int c = 0; c < 4; c++) if (dest & (8 >> c)) std::memcpy(p + c * 4, &v.w[c], 4);
    }
    void setvf(u32 reg, u32 dest, const Q& v) {
        if (!reg || (int)reg == uw) return;            // the upper instruction wins a double write
        for (int c = 0; c < 4; c++) if (dest & (8 >> c)) g.vf[reg].w[c] = v.w[c];
    }
    void seti(u32 reg, u32 v) { if (reg & 15) g.vi[reg & 15] = (u16)v; }
    // Integer arithmetic and address updates: a branch right after still sees the old value
    void alu(u32 reg, u32 v) {
        if (!(reg & 15)) return;
        new_old_reg = (int)(reg & 15); new_old_val = g.vi[reg & 15];
        seti(reg, v);
    }

    // kept out of the interpreter loop: inlining the whole GIF path there slows every instruction down
    VU_NOINLINE void send(u32 qaddr) { s.xgkick(qaddr); }

    // ---- pipeline ----
    VU_INLINE void wrote(u32 reg, u32 dest) {
        if (!reg || !dest) return;
        const u64 at = cyc + 4;
        if (dest == 15) { vfr[reg][0] = at; vfr[reg][1] = at; vfr[reg][2] = at; vfr[reg][3] = at; }
        else for (int c = 0; c < 4; c++) if (dest & (8 >> c)) vfr[reg][c] = at;
        vfmax[reg] = at;
    }
    VU_INLINE void retire(u64 now) {
        while (fh != ft_ && fq[fh & 7].at <= now) {
            const Flag& f = fq[fh++ & 7];
            if (f.m) { *g.mac = f.mac; *g.status = (*g.status & 0xFF0) | f.stat | (f.stat << 6); }
            if (f.c) *g.clip = f.clip;
        }
        if (qpend && qat <= now) { *g.q = qval; *g.status = (*g.status & ~0x30u) | qst | (qst << 6); qpend = false; }
        if (ppend && pat <= now) { *g.p = pval; ppend = false; }
    }
    void push_mac(u32 mac) {
        if (!flags) return;
        const u32 st = (mac & 0x000F ? 1 : 0) | (mac & 0x00F0 ? 2 : 0) | (mac & 0x0F00 ? 4 : 0) | (mac & 0xF000 ? 8 : 0);
        fq[ft_++ & 7] = {cyc + 4, mac, st, 0, true, false};
    }
    void push_clip() { fq[ft_++ & 7] = {cyc + 4, 0, 0, clip_now, false, true}; }

    // ---- upper instructions ----
    static void decode_upper(u32 u, VuPair& d) {
        const u32 ft = (u >> 16) & 31, fd = (u >> 6) & 31, fn = u & 63;
        const bool sp = fn >= 0x3C;
        const u32 op = sp ? (u & 3) | (fd << 2) : fn;
        int k = NONE, src = BC;
        static const int low[4] = {ADD, SUB, MADD, MSUB}, qi[8] = {ADD, MADD, ADD, MADD, SUB, MSUB, SUB, MSUB};
        if (op < 0x10) k = low[op >> 2];
        else if (!sp && op < 0x18) k = op < 0x14 ? MAXI : MINI;
        else if (op >= 0x18 && op < 0x1C) k = MUL;
        else if (op == 0x1C) { k = MUL; src = QREG; }
        else if (op == 0x1E) { k = MUL; src = IREG; }
        else if (!sp && (op == 0x1D || op == 0x1F)) { k = op == 0x1D ? MAXI : MINI; src = IREG; }
        else if (op >= 0x20 && op < 0x28) { k = qi[op - 0x20]; src = (op & 2) ? IREG : QREG; }
        else if (op >= 0x28 && op < 0x30) {
            static const int sp1[8] = {ADD, MADD, MUL, MAXI, SUB, MSUB, NONE, MINI}, sp2[8] = {ADD, MADD, MUL, NONE, SUB, MSUB, NONE, NONE};
            k = sp ? sp2[op - 0x28] : sp1[op - 0x28]; src = VEC;
        }
        d.k = (u8)k; d.src = (u8)src; d.fs = (u >> 11) & 31; d.ft = (u8)ft; d.fd = (u8)fd; d.dest = (u >> 21) & 15;
        d.sel = op & 3; d.to_acc = sp;
        if (k != NONE) d.kind = k == MAXI || k == MINI ? U_MINMAX : U_ARITH;
        else if (op == 0x2E) d.kind = U_OPM;
        else if (!sp) d.kind = U_UNKNOWN;
        else if (op >= 0x10 && op < 0x14) d.kind = U_ITOF;
        else if (op >= 0x14 && op < 0x18) d.kind = U_FTOI;
        else if (op == 0x1D) d.kind = U_ABS;
        else if (op == 0x1F) d.kind = U_CLIP;
        else d.kind = op == 0x2F ? U_NOP : U_UNKNOWN;
    }
    // FMAC result and MAC flags, one lane at a time (only for values near the limits)
    __m128i arith_exact(int k, __m128 x, __m128 y, __m128 z, u32 dest, u32& mac) {
        float fx[4], fy[4], fz[4]; _mm_storeu_ps(fx, x); _mm_storeu_ps(fy, y); _mm_storeu_ps(fz, z);
        Q v{};
        for (int c = 0; c < 4; c++) {
            if (!(dest & (8 >> c))) continue;
            const double a = fx[c], b = fy[c], acc = fz[c];
            const double r = k == ADD ? a + b : k == SUB ? a - b : k == MUL ? a * b
                           : k == MADD ? acc + (double)fl(out(a * b)) : acc - (double)fl(out(a * b));
            v.w[c] = flagged(r, 3 - c, mac);
        }
        return load4(v);
    }
    // Returns false for an unknown opcode
    VU_INLINE bool upper(const VuPair& d, u32 u, Q& res, u32& wreg, u32& wdest) {
        const u32 dest = d.dest;
        const Q& a = g.vf[d.fs];
        const Q& b = g.vf[d.ft];
        __m128i v;
        switch (d.kind) {
        case U_ARITH: case U_MINMAX: {
            const __m128i ai = load4(a);
            const __m128i bi = d.src == BC ? _mm_set1_epi32((int)b.w[d.sel]) : d.src == VEC ? load4(b) : _mm_set1_epi32((int)(d.src == QREG ? *g.q : *g.i));
            if (d.kind == U_MINMAX) {
                auto ord = [](__m128i n) { return _mm_xor_si128(n, _mm_srli_epi32(_mm_srai_epi32(n, 31), 1)); };
                __m128i gt = _mm_cmpgt_epi32(ord(ai), ord(bi));
                if (d.k == MINI) gt = _mm_xor_si128(gt, _mm_set1_epi32(-1));
                v = pick(gt, ai, bi);
                break;
            }
            const __m128 x = in4(ai), y = in4(bi);
            __m128 z = _mm_setzero_ps(), r, risk;
            switch (d.k) {
            case ADD: r = _mm_add_ps(x, y); risk = risky_sum(r); break;
            case SUB: r = _mm_sub_ps(x, y); risk = risky_sum(r); break;
            case MUL: r = _mm_mul_ps(x, y); risk = risky_product(r, x, y); break;
            default: {
                z = in4(load4(*g.acc));
                const __m128 p = _mm_mul_ps(x, y);
                r = d.k == MADD ? _mm_add_ps(z, p) : _mm_sub_ps(z, p);
                risk = _mm_or_ps(risky_product(p, x, y), risky_sum(r));
            }
            }
            u32 mac = 0;
            if (_mm_movemask_ps(risk) & REV4[dest]) v = arith_exact(d.k, x, y, z, dest, mac);
            else {
                v = _mm_castps_si128(r);
                if (flags) mac = (REV4[_mm_movemask_ps(r)] & dest) << 4 | (REV4[_mm_movemask_ps(_mm_cmpeq_ps(r, _mm_setzero_ps()))] & dest);
            }
            push_mac(mac);
            break;
        }
        case U_OPM: {   // OPMSUB (fd) / OPMULA (ACC)
            u32 mac = 0; Q o{};
            for (int c = 0; c < 3; c++) {
                const double p = (double)in(a.w[(c + 1) % 3]) * in(b.w[(c + 2) % 3]);
                o.w[c] = flagged(d.to_acc ? p : (double)in(g.acc->w[c]) - (double)fl(out(p)), 3 - c, mac);
            }
            push_mac(mac);
            if (d.to_acc) for (int c = 0; c < 3; c++) g.acc->w[c] = o.w[c]; else { res = o; wreg = d.fd; wdest = 14; }
            return true;
        }
        case U_ITOF: {
            static const float inv[4] = {1.0f, 1.0f / 16, 1.0f / 4096, 1.0f / 32768};
            v = _mm_castps_si128(_mm_mul_ps(_mm_cvtepi32_ps(load4(a)), _mm_set1_ps(inv[d.sel])));
            break;
        }
        case U_FTOI: {
            static const float scale[4] = {1, 16, 4096, 32768};
            const __m128 f = _mm_mul_ps(in4(load4(a)), _mm_set1_ps(scale[d.sel]));
            // cvtt gives 0x80000000 for anything out of range; flip it to 0x7FFFFFFF on the positive side
            v = _mm_xor_si128(_mm_cvttps_epi32(f), _mm_castps_si128(_mm_cmpge_ps(f, _mm_set1_ps(2147483648.0f))));
            break;
        }
        case U_ABS: v = _mm_and_si128(load4(a), _mm_set1_epi32(0x7FFFFFFF)); break;
        case U_CLIP: {   // CLIPw: integer compare, as the hardware does
            const s32 w = (s32)((b.w[3] & 0x7F800000) ? b.w[3] & 0x7FFFFFFF : 0x007FFFFF);
            u32 f = 0;
            for (int c = 0; c < 3; c++) f |= (u32)((s32)a.w[c] > w) << (2 * c) | (u32)((s32)(a.w[c] ^ 0x80000000) > w) << (2 * c + 1);
            clip_now = ((clip_now << 6) | f) & 0xFFFFFF;
            push_clip();
            return true;
        }
        case U_NOP: return true;
        default: return false;
        }
        const __m128i mask = lanes(dest);
        if (d.to_acc && (d.kind == U_ARITH || d.kind == U_MINMAX)) store4(*g.acc, pick(mask, v, load4(*g.acc)));
        else {   // other lanes of res are never written back
            store4(res, v);
            wreg = d.kind == U_ITOF || d.kind == U_FTOI || d.kind == U_ABS ? d.ft : d.fd; wdest = dest;
        }
        (void)u;
        return true;
    }
    static u32 flagged(double r, int bit, u32& mac) {
        const double m = std::fabs(r);
        const bool neg = std::signbit(r);
        if (neg) mac |= 0x0010u << bit;
        if (m == 0) mac |= 0x0001u << bit;
        else if (m < 1.1754943508222875e-38) mac |= 0x0101u << bit;
        else if (m > 3.4028234663852886e38) mac |= 0x1000u << bit;
        return out(r);
    }

    // Registers an instruction pair reads, to model the FMAC / load stalls that flag timing depends on
    static void decode(VuPair& d, u64 raw) {
        const u32 l = (u32)raw, u = (u32)(raw >> 32);
        const bool has_lower = !(u >> 31);
        d = VuPair{}; d.raw = raw; d.valid = true;
        decode_upper(u, d);
        const u32 lf = l & 63;
        d.lop = (u8)((has_lower && (l >> 25) == 0x40 && lf >= 0x3C) ? (lf & 3) | (((l >> 6) & 31) << 2) : 0);
        d.fdiv = d.lop >= 0x38 && d.lop <= 0x3B; d.efu = d.lop >= 0x70;

        auto need = [&](u32 reg, u32 mask) { if (reg && mask) { d.vfreg[d.nvf] = (u8)reg; d.vfmask[d.nvf++] = (u8)mask; } };
        const u32 dest = (u >> 21) & 15, ft = (u >> 16) & 31, fs = (u >> 11) & 31, fn = u & 63;
        const u32 op = fn >= 0x3C ? (u & 3) | (((u >> 6) & 31) << 2) : fn;
        const bool unary = fn >= 0x3C && ((op >= 0x10 && op < 0x18) || op == 0x1D);
        if (!(fn >= 0x3C && op == 0x2F)) {
            need(fs, op == 0x1F && fn >= 0x3C ? 14 : op == 0x2E ? 14 : dest);
            const bool scalar = (fn < 0x3C && (op == 0x1C || op == 0x1D || op == 0x1E || op == 0x1F || (op >= 0x20 && op < 0x28)))
                             || (fn >= 0x3C && (op == 0x1C || op == 0x1E || (op >= 0x20 && op < 0x28)));
            const bool bc = op < 0x1C;
            if (!unary && !scalar) need(ft, fn >= 0x3C && op == 0x1F ? 1 : op == 0x2E ? 14 : bc ? 8 >> (op & 3) : dest);
        }
        if (!has_lower) return;
        const u32 top = l >> 25, ld = (l >> 21) & 15, it = (l >> 16) & 31, is = (l >> 11) & 31;
        if (top == 0x00 || d.lop == 0x34 || d.lop == 0x36 || d.lop == 0x30 || d.lop == 0x31 || d.lop == 0x3D || d.lop == 0x40 || d.lop == 0x41 || d.lop == 0x64) {
            d.wr_reg = (u8)it; d.wr_mask = (u8)ld;
        }
        auto vi = [&](u32 r) { if ((r & 15) && d.nvi < 4) d.vireg[d.nvi++] = (u8)(r & 15); };
        if (top == 0x01) { need(is, ld); vi(it); }
        else if (top == 0x00 || top == 0x04) vi(is);
        else if (top == 0x05) { vi(is); vi(it); }
        else if (top == 0x08 || top == 0x09 || top == 0x24 || top == 0x25) vi(is);
        else if ((top >= 0x28 && top <= 0x2F) || top == 0x1A || top == 0x1B || top == 0x18) { vi(is); if (top == 0x28 || top == 0x29) vi(it); }
        else if (top == 0x40) {
            const u32 f = l & 63;
            const u32 o = f >= 0x3C ? (f & 3) | (((l >> 6) & 31) << 2) : f;
            if (o == 0x30 || o == 0x31) need(is, o == 0x31 ? 15 : ld);
            else if (o == 0x35 || o == 0x37) need(is, ld);
            else if (o == 0x38 || o == 0x3A) { need(is, 8 >> ((l >> 21) & 3)); need(it, 8 >> ((l >> 23) & 3)); }
            else if (o == 0x39) need(it, 8 >> ((l >> 23) & 3));
            else if (o == 0x3C || o == 0x42 || o == 0x43) need(is, 8 >> ((l >> 21) & 3));
            else if (o >= 0x78 && o != 0x7B) need(is, 8 >> ((l >> 21) & 3));
            else if (o >= 0x70 && o <= 0x76) need(is, o == 0x76 ? 15 : o == 0x74 ? 12 : o == 0x75 ? 10 : 14);
            if (f < 0x36) { vi(is); if (f != 0x32) vi(it); }
            if (o == 0x34 || o == 0x36) vi(is);
            if (o == 0x35 || o == 0x37) vi(it);
            if (o == 0x3D || o == 0x3E || o == 0x3F) vi(is);
        }
    }
    VU_INLINE u64 stall(const VuPair& d) const {
        u64 t = cyc;
        for (int i = 0; i < d.nvf; i++) {
            const u32 r = d.vfreg[i];
            if (vfmax[r] <= t) continue;
            for (int c = 0; c < 4; c++) if (d.vfmask[i] & (8 >> c)) t = std::max(t, vfr[r][c]);
        }
        for (int i = 0; i < d.nvi; i++) t = std::max(t, vir[d.vireg[i]]);
        return t;
    }

    // ---- lower instructions ----
    // Returns false for an unknown opcode; sets target to the byte address of a taken branch
    VU_INLINE bool lower(u32 l, u32 pc_next, s64& target) {
        const u32 top = l >> 25, dest = (l >> 21) & 15, it = (l >> 16) & 31, is = (l >> 11) & 31, id = (l >> 6) & 31;
        const u32 t = it & 15, sreg = is & 15;
        const s32 imm11 = sext(l & 0x7FF, 11);
        const u32 imm12 = (((l >> 21) & 1) << 11) | (l & 0x7FF), imm24 = l & 0xFFFFFF;
        const u32 imm15 = ((l >> 10) & 0x7800) | (l & 0x7FF);
        auto vi = [&](u32 r) { return g.vi[r & 15]; };
        auto bv = [&](u32 r) -> s16 { r &= 15; return (s16)((r && (int)r == old_reg) ? old_val : g.vi[r]); };
        auto rel = [&] { return (s64)((pc_next + imm11 * 8) & cmask); };
        auto ilw = [&](u32 qa) {
            if (!t) return;
            const u8* p = mem(qa);
            for (int c = 0; c < 4; c++) if (dest & (8 >> c)) { u16 v; std::memcpy(&v, p + c * 4, 2); g.vi[t] = v; }
            vir[t] = cyc + 4;
        };
        auto isw = [&](u32 qa) { u8* p = mem(qa); const u32 v = vi(t); for (int c = 0; c < 4; c++) if (dest & (8 >> c)) std::memcpy(p + c * 4, &v, 4); };
        switch (top) {
        case 0x00: load(vi(is) + imm11, dest, it); return true;                              // LQ
        case 0x01: save(vi(it) + imm11, dest, g.vf[is]); return true;                        // SQ
        case 0x04: ilw(vi(is) + imm11); return true;                                         // ILW
        case 0x05: isw(vi(is) + imm11); return true;                                         // ISW
        case 0x08: alu(t, vi(is) + imm15); return true;                                     // IADDIU
        case 0x09: alu(t, vi(is) - imm15); return true;                                     // ISUBIU
        case 0x10: seti(1, *g.clip == imm24); return true;                                   // FCEQ
        case 0x11: clip_now = imm24; push_clip(); return true;                               // FCSET (lands like CLIP)
        case 0x12: seti(1, (*g.clip & imm24) != 0); return true;                             // FCAND
        case 0x13: seti(1, (*g.clip | imm24) == 0xFFFFFF); return true;                      // FCOR
        case 0x14: seti(t, (*g.status & 0xFFF) == imm12); return true;                       // FSEQ
        case 0x15: *g.status = (imm12 & 0xFC0) | (*g.status & 0x3F); return true;            // FSSET
        case 0x16: seti(t, *g.status & imm12); return true;                                  // FSAND
        case 0x17: seti(t, (*g.status & 0xFFF) | imm12); return true;                        // FSOR
        case 0x18: seti(t, (*g.mac & 0xFFFF) == vi(is)); return true;                        // FMEQ
        case 0x1A: seti(t, *g.mac & vi(is)); return true;                                    // FMAND
        case 0x1B: seti(t, (*g.mac & 0xFFFF) | vi(is)); return true;                         // FMOR
        case 0x1C: seti(t, *g.clip & 0xFFF); return true;                                    // FCGET
        case 0x20: target = rel(); return true;                                              // B
        case 0x21: target = rel(); seti(t, (pc_next + 8) / 8); return true;                  // BAL
        case 0x24: target = (vi(is) * 8) & cmask; return true;                               // JR
        case 0x25: target = (vi(is) * 8) & cmask; seti(t, (pc_next + 8) / 8); return true;   // JALR
        case 0x28: if (bv(it) == bv(is)) target = rel(); return true;
        case 0x29: if (bv(it) != bv(is)) target = rel(); return true;
        case 0x2C: if (bv(is) < 0) target = rel(); return true;
        case 0x2D: if (bv(is) > 0) target = rel(); return true;
        case 0x2E: if (bv(is) <= 0) target = rel(); return true;
        case 0x2F: if (bv(is) >= 0) target = rel(); return true;
        case 0x40: break;
        default: return false;
        }
        const u32 f = l & 63, fsf = (l >> 21) & 3, ftf = (l >> 23) & 3;
        if (f < 0x3C) {
            switch (f) {
            case 0x30: alu(id, vi(is) + vi(it)); return true;
            case 0x31: alu(id, vi(is) - vi(it)); return true;
            case 0x32: alu(t, vi(is) + sext(id, 5)); return true;
            case 0x34: alu(id, vi(is) & vi(it)); return true;
            case 0x35: alu(id, vi(is) | vi(it)); return true;
            default: return false;
            }
        }
        const u32 op = (f & 3) | (((l >> 6) & 31) << 2);
        const Q& a = g.vf[is];
        Q v;
        auto rep = [&](u32 x) { for (int c = 0; c < 4; c++) v.w[c] = x; };
        auto fdiv = [&](u32 value, u32 st, int lat) { qval = value; qst = st; qat = cyc + lat; qpend = true; };
        auto efu = [&](double value, int lat) { pval = out(value); pat = cyc + lat; ppend = true; };
        auto X = [&] { return in(a.w[0]); }; auto Y = [&] { return in(a.w[1]); };
        auto Z = [&] { return in(a.w[2]); }; auto W = [&] { return in(a.w[3]); };
        auto fsv = [&] { return in(a.w[fsf]); };
        auto ftv = [&] { return in(g.vf[it].w[ftf]); };
        auto len2 = [&] { const float x = X(), y = Y(), z = Z(); return (double)x * x + (double)y * y + (double)z * z; };
        auto atan_poly = [](double q) {   // input is already (v - 1) / (v + 1)
            static const double k[8] = {0.999999344348907, -0.333298563957214, 0.199465364217758, -0.139085337519646,
                                        0.096420042216778, -0.055909886956215, 0.021861229091883, -0.004054057877511};
            double r = 0, p = q;
            for (int n = 0; n < 8; n++, p *= q * q) r += k[n] * p;
            return r + 0.785398185253143;
        };
        switch (op) {
        case 0x30: setvf(it, dest, a); return true;                                          // MOVE
        case 0x31: for (int c = 0; c < 4; c++) v.w[c] = a.w[(c + 1) & 3]; setvf(it, dest, v); return true;   // MR32
        case 0x34: load(vi(is), dest, it); alu(sreg, vi(is) + 1); return true;              // LQI
        case 0x35: save(vi(it), dest, a); alu(t, vi(it) + 1); return true;                  // SQI
        case 0x36: alu(sreg, vi(is) - 1); load(vi(is), dest, it); return true;              // LQD
        case 0x37: alu(t, vi(it) - 1); save(vi(it), dest, a); return true;                  // SQD
        case 0x38: {                                                                          // DIV
            const float n = fsv(), m = ftv();
            if (m == 0) fdiv(((a.w[fsf] ^ g.vf[it].w[ftf]) & 0x80000000) | 0x7F7FFFFF, n == 0 ? 0x10 : 0x20, 7);
            else fdiv(out((double)n / m), 0, 7);
            return true;
        }
        case 0x39: fdiv(out(std::sqrt(std::fabs((double)ftv()))), (g.vf[it].w[ftf] >> 31) ? 0x10 : 0, 7); return true;   // SQRT
        case 0x3A: {                                                                          // RSQRT
            const float n = fsv(), m = ftv();
            if (m == 0) fdiv((a.w[fsf] & 0x80000000) | 0x7F7FFFFF, n != 0 ? 0x20 : 0x10, 13);
            else fdiv(out(n / std::sqrt(std::fabs((double)m))), (g.vf[it].w[ftf] >> 31) ? 0x10 : 0, 13);
            return true;
        }
        case 0x3B: case 0x7B: return true;                                                   // WAITQ / WAITP (handled before)
        case 0x3C: alu(t, a.w[fsf]); return true;                                           // MTIR
        case 0x3D: rep((u32)(s32)(s16)vi(is)); setvf(it, dest, v); return true;              // MFIR
        case 0x3E: ilw(vi(is)); return true;                                                 // ILWR
        case 0x3F: isw(vi(is)); return true;                                                 // ISWR
        case 0x40: {                                                                          // RNEXT
            const u32 n = ((*g.r >> 4) & 1) ^ ((*g.r >> 22) & 1);
            *g.r = 0x3F800000 | (((*g.r << 1) ^ n) & 0x7FFFFF);
            rep(*g.r); setvf(it, dest, v); return true;
        }
        case 0x41: rep(*g.r); setvf(it, dest, v); return true;                               // RGET
        case 0x42: *g.r = 0x3F800000 | (a.w[fsf] & 0x7FFFFF); return true;                   // RINIT
        case 0x43: *g.r = 0x3F800000 | ((*g.r ^ a.w[fsf]) & 0x7FFFFF); return true;          // RXOR
        case 0x64: rep(*g.p); setvf(it, dest, v); return true;                               // MFP
        case 0x68: if (vu1) seti(t, s.vif[1].top); return true;                              // XTOP
        case 0x69: seti(t, s.vif[vu1].itop & (vu1 ? 0x3FF : 0xFF)); return true;             // XITOP
        case 0x6C: if (vu1) kick = vi(is); return true;                                      // XGKICK (sent one pair later)
        case 0x70: efu(len2(), 11); return true;                                             // ESADD
        case 0x71: { const double n = len2(); efu(n != 0 ? 1 / n : 0, 18); return true; }                        // ERSADD
        case 0x72: efu(std::sqrt(len2()), 18); return true;                                  // ELENG
        case 0x73: { const double n = len2(); efu(n != 0 ? 1 / std::sqrt(n) : 0, 24); return true; }             // ERLENG
        case 0x74: { const float x = X(), y = Y(); efu(x != 0 && y + x != 0 ? atan_poly(((double)y - x) / ((double)y + x)) : 0, 54); return true; }   // EATANxy
        case 0x75: { const float x = X(), z = Z(); efu(x != 0 && z + x != 0 ? atan_poly(((double)z - x) / ((double)z + x)) : 0, 54); return true; }   // EATANxz
        case 0x76: efu((double)X() + Y() + Z() + W(), 12); return true;                      // ESUM
        case 0x78: { const float n = fsv(); efu(n >= 0 ? std::sqrt((double)n) : n, 12); return true; }           // ESQRT
        case 0x79: { const float n = fsv(); efu(n > 0 ? 1 / std::sqrt((double)n) : n, 18); return true; }        // ERSQRT
        case 0x7A: { const float n = fsv(); efu(n != 0 ? 1.0 / n : 0, 12); return true; }                        // ERCPR
        case 0x7C: {                                                                          // ESIN
            const double q = fsv(), q2 = q * q;
            efu(q * (1 + q2 * (-0.166666567325592 + q2 * (0.008333025500178 + q2 * (-0.000198074136279 + q2 * 0.000002601886990)))), 29);
            return true;
        }
        case 0x7D: { const float n = fsv(); efu(n != -1 ? atan_poly(((double)n - 1) / ((double)n + 1)) : 0, 54); return true; }   // EATAN
        case 0x7E: {                                                                          // EEXP
            const double q = fsv();
            double r = 1 + q * (0.249998688697815 + q * (0.031257584691048 + q * (0.002591371303424 + q * (0.000171562001924 + q * (0.000005430199963 + q * 0.000000690600018)))));
            r = r * r * r * r;
            efu(r != 0 ? 1 / r : 0, 44); return true;
        }
        default: return false;
        }
    }

    u32 ran = 0;                                        // instruction pairs run by the last run()

    // Runs from byte address pc until the E bit; returns the address to resume from (MSCNT)
    // done: pairs already run by the recompiler, which then has set up the pipeline state itself
    u32 run(u32 pc, u32 done = 0) {
        pc &= cmask;
        u32 npc = (pc + 8) & cmask;
        int end = 0;
        for (u32 n = done; n < MAX_PAIRS; n++) {
            const s32 due = kick; kick = -1;
            u64 raw;
            std::memcpy(&raw, code + pc, 8);
            VuPair& d = cache[pc >> 3];
            if (!d.valid || d.raw != raw) decode(d, raw);
            const u32 l = (u32)raw, u = (u32)(raw >> 32);
            const bool ibit = u >> 31;
            const u32 lop = d.lop;

            u64 t = stall(d);
            if (d.fdiv && qpend) t = std::max(t, qat);
            if (d.efu && ppend) t = std::max(t, lop == 0x7B ? pat - 1 : pat);
            if (t != cyc) old_reg = 0;
            cyc = t;
            retire(cyc);
            if (lop == 0x7B && ppend) { *g.p = pval; ppend = false; }

            const u32 cur = pc;
            pc = npc; npc = (npc + 8) & cmask;

            Q res; u32 wreg = 0, wdest = 0;
            if (!upper(d, u, res, wreg, wdest)) unknown(u, cur, true);
            uw = (int)wreg;
            new_old_reg = 0;
            s64 target = -1;
            if (ibit) *g.i = l;
            else if (!lower(l, (cur + 8) & cmask, target)) unknown(l, cur, false);
            if (wreg) {
                if (wdest == 15) store4(g.vf[wreg], load4(res));
                else store4(g.vf[wreg], pick(lanes(wdest), load4(res), load4(g.vf[wreg])));
            }
            uw = 0;
            old_reg = new_old_reg; old_val = new_old_val;

            // latency of what this pair wrote
            wrote(wreg, wdest);
            wrote(d.wr_reg, d.wr_mask);
            if (target >= 0) npc = (u32)target;
            cyc++;
            // a store in the pair after XGKICK still lands in the packet
            if (due >= 0) send((u32)due);
            if (end) { if (kick >= 0) send((u32)kick); retire(~0ull); ran = n + 1; return pc; }
            if (u & 0x40000000) end = 1;
        }
        ran = MAX_PAIRS;
        if (kick >= 0) send((u32)kick);
        retire(~0ull);
        s.note(vu1 ? "VU1: vi chuong trinh chay qua 1 trieu lenh, da cat (co the lap vo han)" : "VU0: vi chuong trinh chay qua 1 trieu lenh, da cat (co the lap vo han)");
        return pc;
    }
    void unknown(u32 op, u32 pc, bool up) {
        char m[96];
        std::snprintf(m, sizeof m, "VU%d lenh %s chua ho tro: %08X tai %04X", vu1 ? 1 : 0, up ? "upper" : "lower", op, pc);
        s.note(m);
    }
};
#ifdef VUJIT
#include "vu_jit.inl"
#endif
} // namespace

struct VuCacheJit {
#ifdef VUJIT
    VuJit jit;
#endif
};

// start < 0 continues from TPC (MSCNT)
void System::vu_run(int unit, s32 start) {
    const u64 t0 = ticks(), drawing = prof_gs;   // XGKICK draws from inside the program
    const bool cap = gs.capture > 0;
    const double us0 = cap ? now_us() : 0, kick0 = cap_kick_us;
    u32 pairs = 0, first = 0;
    if (unit) {
        VuRegs& r = vu1;
        bool recompile = false;
#ifdef VUJIT
        if (vu_jit) {
            if (!vucache) vucache = std::make_shared<VuCache>();
            if (!vucache->jit) vucache->jit = std::make_shared<VuCacheJit>();
            recompile = vucache->jit->jit.code != nullptr;
        }
#endif
        Core c(*this, {r.vf, &r.acc, r.vi, &r.status, &r.mac, &r.clip, &r.r, &r.i, &r.q, &r.p}, true, !recompile);
        first = start < 0 ? r.tpc : (u32)start;
        if (cap) { cap_prog = first; gs.dump_vu(first); }
#ifdef VUJIT
        if (recompile) r.tpc = vucache->jit->jit.run(c, first);
        else
#endif
            r.tpc = c.run(first);
        pairs = c.ran;
        vu1_runs++;
    } else {
        Core c(*this, {ee.vf, &ee.acc, ee.vi, &ee.vctl[16], &ee.vctl[17], &ee.vctl[18], &ee.vctl[20], &ee.vctl[21], &ee.vctl[22], &vu0_p}, false);
        ee.vctl[26] = c.run(start < 0 ? ee.vctl[26] * 8 : (u32)start) / 8;
        pairs = c.ran;
        vu0_runs++;
    }
    prof_vu += ticks() - t0 - (prof_gs - drawing);
    if (cap) {   // where the VU time goes, for the F9 report
        const std::string name = unit ? "STAT VU1" : "STAT VU0";
        gs.report[name + " so lan goi"]++;
        if (unit) gs.report[vu_jit ? "STAT VU1 JIT: bat" : "STAT VU1 JIT: tat"]++;
        gs.report[name + " cap lenh"] += pairs;
        gs.report[name + " micro us (khong tinh XGKICK)"] += (u64)(now_us() - us0 - (cap_kick_us - kick0));
        if (unit) {
            char m[64];
            std::snprintf(m, sizeof m, "STAT VU1 chuong trinh %04X: cap lenh", first & 0x3FF8);
            gs.report[m] += pairs;
        }
    }
}

// PATH1: send GIF packets from VU1 data memory until one is marked end-of-packet
void System::xgkick(u32 qaddr) {
    // times the GIF packet without the drawing it causes, while an F9 capture runs
    struct Timing {
        System& s; bool on; double us, draw;
        explicit Timing(System& sys) : s(sys), on(sys.gs.capture > 0), us(on ? now_us() : 0), draw(sys.cap_draw_us) { s.cap_in_kick = true; }
        ~Timing() {
            s.cap_in_kick = false;
            if (!on) return;
            const double all = now_us() - us;
            s.cap_kick_us += all;
            s.gs.report["STAT XGKICK so lan"]++;
            s.gs.report["STAT XGKICK us (khong tinh ve)"] += (u64)std::max(0.0, all - (s.cap_draw_us - draw));
        }
    } timing(*this);
    const u8* base = vu.data() + 0xC000;
    auto next = [&] { Q q; std::memcpy(&q, base + (qaddr++ & 0x3FF) * 16, 16); return q; };
    xgkicks++;
    for (u32 sent = 0; sent < 0x400;) {
        const Q tag = next();
        const u32 nloop = tag.w[0] & 0x7FFF, flg = (u32)(tag.d[0] >> 58) & 3;
        u32 nreg = (u32)(tag.d[0] >> 60); if (!nreg) nreg = 16;
        const u32 size = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        if (sent + 1 + size > 0x400) { note("XGKICK: goi GIF lon hon bo nho VU1, bo qua"); return; }
        gs.gif(tag);
        for (u32 k = 0; k < size; k++) gs.gif(next());
        sent += 1 + size;
        if (tag.w[0] & 0x8000) return;
    }
}

// ---------------- VIF ----------------
namespace {
const u8 UNPACK_BYTES[16] = {4, 2, 1, 0, 8, 4, 2, 0, 12, 6, 3, 0, 16, 8, 4, 2};

void unpack(System& s, int n) {
    Vif& v = s.vif[n];
    const u32 cmd = (v.code >> 24) & 0x7F, imm = v.code & 0xFFFF, vn = (cmd >> 2) & 3, vl = cmd & 3;
    u32 num = (v.code >> 16) & 0xFF; if (!num) num = 256;
    const u32 size = UNPACK_BYTES[cmd & 15], wl = v.wl ? v.wl : 256, cl = v.cl;
    if (!size) return;
    const bool fill = wl > cl, masked = cmd & 0x10, usn = imm & 0x4000, v45 = vl == 3;
    u32 addr = imm & 0x3FF;
    if (n && (imm & 0x8000)) addr += v.tops;
    u8* mem = s.vu.data() + (n ? 0xC000 : 0x4000);
    const u32 qmask = n ? 0x3FF : 0xFF;
    const u8* src = (const u8*)v.data.data();
    const size_t len = v.data.size() * 4;
    size_t pos = 0;
    auto elem = [&](size_t at) -> u32 {
        const int bytes = 4 >> vl;
        if (at + bytes > len) return 0;
        if (vl == 0) { u32 x; std::memcpy(&x, src + at, 4); return x; }
        if (vl == 1) { u16 x; std::memcpy(&x, src + at, 2); return usn ? x : (u32)(s32)(s16)x; }
        return usn ? src[at] : (u32)(s32)(s8)src[at];
    };
    // Plain unmasked writes (almost all geometry) without the per-element work
    if (!masked && !fill && v.mode == 0 && !v45 && vn >= 2 && len >= (size_t)num * size + (vl == 0 ? 16 - size : 8)) {
        for (u32 i = 0; i < num; i++, src += size) {
            __m128i x;
            if (vl == 0) x = _mm_loadu_si128((const __m128i*)src);   // V3 takes w from the next element, as below
            else if (vl == 1) {
                x = _mm_loadl_epi64((const __m128i*)src);
                x = usn ? _mm_unpacklo_epi16(x, _mm_setzero_si128()) : _mm_srai_epi32(_mm_unpacklo_epi16(x, x), 16);
            } else {
                u32 b; std::memcpy(&b, src, 4); x = _mm_cvtsi32_si128((int)b); x = _mm_unpacklo_epi8(x, x); x = _mm_unpacklo_epi16(x, x);
                x = usn ? _mm_srli_epi32(x, 24) : _mm_srai_epi32(x, 24);
            }
            _mm_storeu_si128((__m128i*)(mem + ((addr + cl * (i / wl) + i % wl) & qmask) * 16), x);
        }
        return;
    }
    u32 d[4]{};
    for (u32 i = 0; i < num; i++) {
        const u32 cyc = i % wl;
        if (!fill || cyc < cl) {
            if (v45) {
                u16 x = 0; if (pos + 2 <= len) std::memcpy(&x, src + pos, 2);
                d[0] = (x & 0x1F) << 3; d[1] = (x & 0x3E0) >> 2; d[2] = (x & 0x7C00) >> 7; d[3] = (x & 0x8000) >> 8;
            } else {
                const int b = 4 >> vl;
                for (int c = 0; c < 4; c++) d[c] = elem(pos + (vn == 0 ? 0 : vn == 1 ? (c & 1) : c) * b);
            }
            pos += size;
        }
        const u32 at = (addr + (fill ? i : cl * (i / wl) + cyc)) & qmask;
        for (int c = 0; c < 4; c++) {
            const u32 m = masked ? (v.mask >> (8 * std::min(cyc, 3u) + 2 * c)) & 3 : 0;
            u32 val = d[c];
            if (m == 3) continue;                                 // write protect
            if (m == 1) val = v.row[c];
            else if (m == 2) val = v.col[std::min(cyc, 3u)];
            else if (!v45) {
                if (v.mode == 1) val += v.row[c];
                else if (v.mode == 2) val = v.row[c] += val;
                else if (v.mode == 3) v.row[c] = val;
            }
            std::memcpy(mem + at * 16 + c * 4, &val, 4);
        }
    }
}

void mscal(System& s, int n, s32 addr) {
    Vif& v = s.vif[n];
    v.itop = v.itops;
    if (n) {   // double buffering
        v.top = v.tops & 0x3FF;
        v.tops = v.dbf ? v.base : v.base + v.ofst;
        v.dbf = !v.dbf;
    }
    s.vu_run(n, addr);
}

// The payload of the current command is complete
void execute(System& s, int n) {
    Vif& v = s.vif[n];
    const u32 cmd = (v.code >> 24) & 0x7F;
    if (cmd == 0x20) v.mask = v.data[0];
    else if (cmd == 0x30) std::copy_n(v.data.begin(), 4, v.row);
    else if (cmd == 0x31) std::copy_n(v.data.begin(), 4, v.col);
    else if (cmd == 0x4A) {
        u32 at = (v.code & 0xFFFF) * 8;
        const u32 base = n ? 0x8000 : 0, mask = n ? 0x3FFF : 0x0FFF;
        for (u32 w : v.data) { std::memcpy(&s.vu[base + (at & mask)], &w, 4); at += 4; }
        if (n) s.vu_micro_written = true;
    } else if (cmd >= 0x60) unpack(s, n);
    v.data.clear();
}
} // namespace

void System::vif_quad(int n, const Q& q) {
    Vif& v = vif[n];
    if (!v.stalled && v.need > 4) { v.data.insert(v.data.end(), q.w, q.w + 4); v.need -= 4; }        // middle of a payload
    else if (!v.stalled && v.direct >= 4 && !v.qn) {                                                 // aligned DIRECT data
        v.direct -= 4; gs.gif(q);
        if (v.irq && !v.direct) vif_interrupt(n);
    } else for (int k = 0; k < 4; k++) vif_word(n, q.w[k]);
}

// The interrupt comes once the command and its data are through, and the unit stops before the next
// command. MARK is the exception: it interrupts without stopping (ps2tek "VIF Commands", PCSX2).
void System::vif_interrupt(int n) {
    Vif& v = vif[n];
    v.irq = false;
    if (((v.code >> 24) & 0x7F) != 0x07) { v.stalled = true; v.stat |= 0x400; }
    v.stat |= 0x800;
    ee_irq(4 + n);
}

void System::vif_word(int n, u32 w) {
    Vif& v = vif[n];
    if (v.stalled) { v.held.push_back(w); return; }
    if (v.direct) {
        v.q.w[v.qn++] = w; v.direct--;
        if (v.qn == 4) { gs.gif(v.q); v.qn = 0; }
        if (v.irq && !v.direct) vif_interrupt(n);
        return;
    }
    if (v.need) {
        v.data.push_back(w);
        if (!--v.need) { execute(*this, n); if (v.irq) vif_interrupt(n); }
        return;
    }
    v.code = w;
    v.irq = (w & 0x80000000u) && !(v.err & 1);
    const u32 cmd = (w >> 24) & 0x7F, imm = w & 0xFFFF;
    u32 num = (w >> 16) & 0xFF;
    switch (cmd) {
    case 0x00: case 0x10: case 0x11: case 0x13: break;   // NOP, FLUSH*: nothing is ever busy
    case 0x06: if (n == 1) {
        const bool was = mskpath3;
        mskpath3 = (imm & 0x8000) != 0;
        if (was && !mskpath3) path3_one();
    } break;
    case 0x01: v.cl = imm & 0xFF; v.wl = imm >> 8; break;
    case 0x02: v.ofst = imm & 0x3FF; v.dbf = false; v.tops = v.base; break;
    case 0x03: v.base = imm & 0x3FF; break;
    case 0x04: v.itops = imm & 0x3FF; break;
    case 0x05: v.mode = imm & 3; break;
    case 0x07: v.mark = imm; break;
    case 0x14: case 0x15: mscal(*this, n, (s32)(imm * 8)); break;
    case 0x17: mscal(*this, n, -1); break;
    case 0x20: v.need = 1; break;
    case 0x30: case 0x31: v.need = 4; break;
    case 0x4A: v.need = (num ? num : 256) * 2; break;
    case 0x50: case 0x51: v.direct = (imm ? imm : 0x10000) * 4; v.qn = 0; break;
    default:
        if (cmd >= 0x60) {
            if (!num) num = 256;
            const u32 wl = v.wl ? v.wl : 256;
            const u32 reads = wl <= v.cl ? num : v.cl * (num / wl) + std::min(num % wl, v.cl);
            v.need = (reads * UNPACK_BYTES[cmd & 15] + 3) / 4;
            if (!v.need) execute(*this, n);
        } else note("VIF: ma lenh khong ro");
    }
    if (v.irq && !v.need && !v.direct) vif_interrupt(n);   // the command had no data after it
}
} // namespace ps2
