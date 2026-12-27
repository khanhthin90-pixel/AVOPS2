// GS scanline recompiler (design after PCSX2's software renderer: a state selector is the key, each key is
// compiled once; no PCSX2 code is used). One generated function draws one span of one scanline, 8 pixels
// per iteration with AVX2. The C++ path in gs.cpp stays as the reference and the fallback.
#pragma once
#include "ps2.hpp"
#include <memory>
#include <unordered_map>
namespace ps2 {

union GsKey {
    u64 bits{};
    struct {
        u64 sprite : 1, tme : 1, linear : 1, gouraud : 1, fst : 1, fog : 1;
        u64 tfx : 2, tcc : 1;
        u64 date : 1, datm : 1;
        u64 ztest : 1, zgreater : 1, zwrite : 1;
        u64 ate : 1, atst : 3, afail : 2;
        u64 abe : 1, a : 2, b : 2, c : 2, d : 2, pabe : 1, fba : 1, clamp : 1, f24 : 1;
        u64 nodst : 1;   // nothing depends on the old colour: it is neither read nor merged
    };
};

// Everything a span function reads. Vectors are already broadcast so that they can be memory operands.
struct alignas(32) GsSpan {
    u32* vram; const u32* fcol; const u32* zcol; const u32* lin; const float* uline;
    s32 count, spill;
    // per row
    double w[3][8];
    u32 frow[8], zrow[8];
    float v[8];
    // per primitive
    double wstep[3][4], za[4], dzb[4], dzc[4];
    float inv[8];
    float ca[4][8], cb[4][8], cc[4][8];
    float s[3][8], t[3][8], q[3][8], ff[3][8];
    u32 z[8], flat[4][8], fog[8], fogc[3][8];
    u32 zmax[8], aref[8], fix[8], fbmsk[8], lw[8];
    s32 wrap[2][4][8];   // u, v: lo, hi, mask, set
    // constants
    u32 k1[8], k16[8], k127[8], k255[8], kffffff[8], k80000000[8], kff000000[8], k00ff00ff[8], kff00ff00[8], kfffff[8], iota[8];
    float half[8], one[8], sixteen[8], f255[8];
    double dmax[4], dzero[4], d2p31[4];
    // working registers of the generated code
    u32 tmp[40][8];
    void constants();
};

// AVOPS2_TEST_MSABI runs the Windows calling convention on Linux (as for the EE recompiler)
#if defined(AVOPS2_TEST_MSABI) && !defined(_WIN32)
using GsSpanFn = void (__attribute__((ms_abi)) *)(GsSpan*);
#else
using GsSpanFn = void (*)(GsSpan*);
#endif

struct GsJit {
    GsJit();
    ~GsJit();
    GsJit(const GsJit&) = delete;
    bool usable() const { return code != nullptr; }
    bool full() const;                  // the caller must stop all users of the code, then flush()
    void flush();
    GsSpanFn get(GsKey key);
    size_t variants() const { return map.size(); }
private:
    u8* code = nullptr;
    size_t used = 0;
    std::unordered_map<u64, GsSpanFn> map;
};
}
