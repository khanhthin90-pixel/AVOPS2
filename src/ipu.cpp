// IPU commands, bit stream, inverse quantisation, IDCT and colour conversion. See ipu.hpp.
#include "ipu_vlc.hpp"

namespace ps2 {
namespace {
// CTRL bits that steer the decoder
constexpr u32 AS = 1u << 20, IVF = 1u << 21, QST = 1u << 22, MP1 = 1u << 23, RST = 1u << 30;
// macroblock flags
constexpr u32 M_INTRA = 1, M_PATTERN = 2, M_FORWARD = 8, M_QUANT = 16, M_FIELD_DCT = 32, M_MC_FRAME = 128;

const u8 zigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                       41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                       30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
const u8 alternate[64] = {0,  8,  16, 24, 1,  9,  2,  10, 17, 25, 32, 40, 48, 56, 57, 49, 41, 33, 26, 18, 3,  11,
                          4,  12, 19, 27, 34, 42, 50, 58, 35, 43, 51, 59, 20, 28, 5,  13, 6,  14, 21, 29, 36, 44,
                          52, 60, 37, 45, 53, 61, 22, 30, 7,  15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63};
const u8 nonlinear_scale[32] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  10, 12, 14, 16, 18,  20,  22,
                                24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112};

inline int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Integer inverse DCT of the MPEG Software Simulation Group (Chen-Wang), rows then columns
constexpr int W1 = 2841, W2 = 2676, W3 = 2408, W5 = 1609, W6 = 1108, W7 = 565;
// times 1/sqrt 2; damaged streams can take the product past 32 bits
inline int rotate(int v) { return (int)((181 * (int64_t)v + 128) >> 8); }

void idct_row(s16* b) {
    int x0, x1 = b[4] * 2048, x2 = b[6], x3 = b[2], x4 = b[1], x5 = b[7], x6 = b[5], x7 = b[3], x8;
    if (!(x1 | x2 | x3 | x4 | x5 | x6 | x7)) {
        const s16 v = (s16)(b[0] * 8);
        for (int k = 0; k < 8; k++) b[k] = v;
        return;
    }
    x0 = b[0] * 2048 + 128;
    x8 = W7 * (x4 + x5); x4 = x8 + (W1 - W7) * x4; x5 = x8 - (W1 + W7) * x5;
    x8 = W3 * (x6 + x7); x6 = x8 - (W3 - W5) * x6; x7 = x8 - (W3 + W5) * x7;
    x8 = x0 + x1; x0 -= x1;
    x1 = W6 * (x3 + x2); x2 = x1 - (W2 + W6) * x2; x3 = x1 + (W2 - W6) * x3;
    x1 = x4 + x6; x4 -= x6; x6 = x5 + x7; x5 -= x7;
    x7 = x8 + x3; x8 -= x3; x3 = x0 + x2; x0 -= x2;
    x2 = rotate(x4 + x5); x4 = rotate(x4 - x5);
    b[0] = (s16)((x7 + x1) >> 8); b[1] = (s16)((x3 + x2) >> 8); b[2] = (s16)((x0 + x4) >> 8); b[3] = (s16)((x8 + x6) >> 8);
    b[4] = (s16)((x8 - x6) >> 8); b[5] = (s16)((x0 - x4) >> 8); b[6] = (s16)((x3 - x2) >> 8); b[7] = (s16)((x7 - x1) >> 8);
}

void idct_column(s16* b) {
    int x0, x1 = b[8 * 4] * 256, x2 = b[8 * 6], x3 = b[8 * 2], x4 = b[8 * 1], x5 = b[8 * 7], x6 = b[8 * 5], x7 = b[8 * 3], x8;
    if (!(x1 | x2 | x3 | x4 | x5 | x6 | x7)) {
        const s16 v = (s16)((b[0] + 32) >> 6);
        for (int k = 0; k < 8; k++) b[8 * k] = v;
        return;
    }
    x0 = b[0] * 256 + 8192;
    x8 = W7 * (x4 + x5) + 4; x4 = (x8 + (W1 - W7) * x4) >> 3; x5 = (x8 - (W1 + W7) * x5) >> 3;
    x8 = W3 * (x6 + x7) + 4; x6 = (x8 - (W3 - W5) * x6) >> 3; x7 = (x8 - (W3 + W5) * x7) >> 3;
    x8 = x0 + x1; x0 -= x1;
    x1 = W6 * (x3 + x2) + 4; x2 = (x1 - (W2 + W6) * x2) >> 3; x3 = (x1 + (W2 - W6) * x3) >> 3;
    x1 = x4 + x6; x4 -= x6; x6 = x5 + x7; x5 -= x7;
    x7 = x8 + x3; x8 -= x3; x3 = x0 + x2; x0 -= x2;
    x2 = rotate(x4 + x5); x4 = rotate(x4 - x5);
    b[8 * 0] = (s16)((x7 + x1) >> 14); b[8 * 1] = (s16)((x3 + x2) >> 14); b[8 * 2] = (s16)((x0 + x4) >> 14);
    b[8 * 3] = (s16)((x8 + x6) >> 14); b[8 * 4] = (s16)((x8 - x6) >> 14); b[8 * 5] = (s16)((x0 - x4) >> 14);
    b[8 * 6] = (s16)((x3 - x2) >> 14); b[8 * 7] = (s16)((x7 - x1) >> 14);
}
} // namespace

// ---------------- registers ----------------
void Ipu::reset() {
    System* s = sys;
    *this = Ipu{};
    sys = s;
}

u32 Ipu::read(u32 offset) {
    const u32 c = command();
    switch (offset & 0xFC) {
    case 0x00:   // the result of VDEC / FDEC, otherwise the next 32 bits of the stream
        if (c != VDEC && c != FDEC && need(32)) data = peek32();
        return data;
    case 0x04: return busy() && (c == VDEC || c == FDEC) ? 0x80000000u : 0;
    case 0x10: return (ctrl & ~0x3FFFu) | ifc | (u32)std::min<size_t>(out.size(), 8) << 4 | cbp << 8;
    case 0x20: return bit_position();
    case 0x30: return top;
    case 0x34: return busy() && c >= IDEC && c <= FDEC ? 0x80000000u : 0;
    default: return 0;
    }
}

void Ipu::write_ctrl(u32 v) {
    ctrl = (v & 0x47F30000) | (ctrl & 0x8000FFFF);
    if (((ctrl >> 16) & 3) == 3) ctrl = (ctrl & ~(3u << 16)) | (1u << 16);   // precision 3 is invalid
    if (!(ctrl & RST)) return;
    // Soft reset: FIFOs, bit pointer and the command go; the quantiser matrices and the CLUT stay
    ctrl &= 0x07F33F00;
    clear_input(0); out.clear();
    cmd = data = top = cbp = 0; thresh[0] = thresh[1] = 0; step = DONE;
    sys->ee_irq(8);
}

void Ipu::write_cmd(u32 v) {
    ctrl &= ~(ECD | SCD);
    cmd = v; commands++;
    const u32 c = command();
    if (c == BCLR) { clear_input(v & 0x7F); finish(); return; }
    if (c == SETTH) { thresh[0] = v & 0x1FF; thresh[1] = (v >> 16) & 0x1FF; finish(); return; }
    if (c > SETTH) return;
    ctrl |= BUSY;
    step = (c == IDEC || c == BDEC || c == VDEC || c == FDEC || c == SETIQ) ? SKIP : START;
    index = loops = block = 0; in_block = false;
    if (c == IDEC) ctrl = (ctrl & ~(7u << 24)) | (1u << 24);   // picture type I
    if (c == IDEC || c == BDEC) {
        const u32 code = (v >> 16) & 31;
        qscale = (ctrl & QST) ? nonlinear_scale[code] : code * 2;
    }
}

void Ipu::finish() {
    ctrl &= ~BUSY;
    step = DONE;
    sys->ee_irq(8);
}

// ---------------- FIFOs and bit stream ----------------
void Ipu::push(const Q& q) {
    if (ifc >= 8) return;
    fifo[(head + ifc) & 7] = q;
    ifc++;
}

bool Ipu::pop(Q& q) {
    if (out.empty()) return false;
    q = out.front(); out.pop_front();
    return true;
}

void Ipu::clear_input(u32 position) {
    head = ifc = fp = 0;
    bp = position;
    std::memset(window, 0, sizeof window);
}

bool Ipu::need(u32 bits) {
    while (fp * 128 < bp + bits) {
        if (!ifc) {
            if (!sys->ipu_dma_in()) return false;
            continue;
        }
        std::memcpy(window + 16 * fp, &fifo[head], 16);
        head = (head + 1) & 7; ifc--; fp++;
        sys->ipu_dma_in();   // the DMA channel keeps the FIFO full
    }
    return true;
}

u32 Ipu::peek32() {
    need(32);
    if (!fp) return 0;
    const u8* p = window + bp / 8;
    u64 v = 0;
    for (int k = 0; k < 5; k++) v = (v << 8) | p[k];
    u32 w = (u32)(v >> (8 - (bp & 7)));
    const u32 have = available();
    if (have < 32) w &= ~(0xFFFFFFFFu >> have);
    return w;
}

void Ipu::consume(u32 bits) {
    bp += bits;
    while (bp >= 128 && fp) {
        std::memcpy(window, window + 16, 16);
        fp--; bp -= 128;
    }
}

bool Ipu::read_raw(u32 bytes) {
    for (; index < bytes; index++) {
        if (!need(8)) return false;
        raw[index] = (u8)peek(8);
        consume(8);
    }
    index = 0;
    return true;
}

bool Ipu::run() {
    bool any = false;
    while (busy() && step_command()) any = true;
    return any;
}

// ---------------- macroblock decoding ----------------
// One 8x8 block into coef[], dequantised. Every code is taken whole or not at all, so the block can stop
// between any two of them and go on later.
bool Ipu::decode_block(bool intra, int cc) {
    const auto& t = ipuvlc::tables();
    const u8* scan = (ctrl & AS) ? alternate : zigzag;
    const bool mpeg1 = ctrl & MP1;
    if (!in_block) {
        if (intra) {
            const u32 v = peek32();
            const ipuvlc::Code e = (cc ? t.dc_chroma : t.dc_luma).at(v);
            const u32 size = (u32)e.value;
            if (!need(e.len + size)) return false;
            s32 diff = 0;
            if (size) {
                diff = (s32)((v << e.len) >> (32 - size));
                if (!(diff >> (size - 1))) diff -= (1 << size) - 1;
            }
            consume(e.len + size);
            std::memset(coef, 0, sizeof coef);
            dc[cc] += diff;
            coef[0] = (s16)clamp(dc[cc] * (8 >> ((ctrl >> 16) & 3)), -2048, 2047);
            pos = 1;
        } else {
            std::memset(coef, 0, sizeof coef);
            pos = 0;
        }
        in_block = true;
    }
    const auto& table = intra && (ctrl & IVF) && !mpeg1 ? t.dct1 : t.dct0;
    const u8* matrix = intra ? iq : niq;
    for (;;) {
        const u32 v = peek32();
        u32 len, run;
        int level = 1;
        bool escape = false;
        if (!intra && !pos && (v >> 31)) {   // "1s" is (0, 1) as the first code of a non-intra block
            len = 1; run = 0;
        } else {
            const ipuvlc::Code e = table.at(v);
            if (!e.len) {                    // no such code (or not all of it has arrived)
                if (available() < 16) return false;
                break;
            }
            len = e.len; run = e.run; level = e.value;
            if (run == ipuvlc::END_OF_BLOCK) {
                if (!need(len)) return false;
                consume(len);
                break;
            }
            escape = run == ipuvlc::ESCAPE;
        }
        u32 total;
        bool negative = false;
        if (escape) {   // 6 bits of code, 6 of run, then the level as it is
            run = (v >> 20) & 63;
            if (!mpeg1) {
                level = (s32)(v << 12) >> 20;
                total = 24;
            } else {
                level = (s32)(v << 12) >> 24;
                total = 20;
                if (level == 0) { level = (int)((v >> 4) & 255); total = 28; }
                else if (level == -128) { level = (int)((v >> 4) & 255) - 256; total = 28; }
            }
            negative = level < 0;
            if (negative) level = -level;
        } else {
            total = len + 1;
            negative = (v >> (31 - len)) & 1;
        }
        if (!need(total)) return false;
        consume(total);
        pos += run;
        if (pos >= 64) break;
        const u32 j = scan[pos];
        const u32 w = matrix[j], q = qscale;
        // magnitudes, so that the divisions truncate towards zero
        u32 m;
        if (intra) m = ((u32)level * q * w) >> 4;
        else m = level ? ((2u * (u32)level + 1) * q * w) >> 5 : 0;
        if (mpeg1 && m && !(m & 1)) m--;   // MPEG-1 makes every value odd
        coef[j] = (s16)(negative ? -(int)std::min(m, 2048u) : (int)std::min(m, 2047u));
        pos++;
    }
    in_block = false;
    return true;
}

void Ipu::place_block(bool intra) {
    for (int k = 0; k < 8; k++) idct_row(coef + 8 * k);
    for (int k = 0; k < 8; k++) idct_column(coef + k);
    s16* to;
    int stride = 8;
    if (block < 4) {
        const bool field = modes & M_FIELD_DCT;
        to = mb + (block >> 1) * (field ? 16 : 128) + (block & 1) * 8;
        stride = field ? 32 : 16;
    } else to = mb + 256 + (block - 4) * 64;
    for (int y = 0; y < 8; y++, to += stride)
        for (int x = 0; x < 8; x++) to[x] = intra ? (s16)clamp(coef[8 * y + x], 0, 255) : coef[8 * y + x];
}

// IDEC (a run of intra macroblocks up to the end of the slice) and BDEC (one macroblock)
bool Ipu::step_slice() {
    const bool slice = command() == IDEC;
    const bool intra = slice || (cmd & (1u << 27));
    const auto& t = ipuvlc::tables();
    const s32 dc_reset = 128 << ((ctrl >> 16) & 3);
    switch (step) {
    case SKIP:
        if (!need(cmd & 63)) return false;
        consume(cmd & 63);
        step = START;
        return true;
    case START:
        if (slice || (cmd & (1u << 26))) dc[0] = dc[1] = dc[2] = dc_reset;
        top = 0;
        block = 0; in_block = false;
        std::memset(mb, 0, sizeof mb);
        if (slice) step = MBMODE;
        else {
            modes = (cmd & (1u << 25)) ? M_FIELD_DCT : 0;
            pattern = intra ? 0x3F : 0;
            step = intra ? BLOCKS : CBP;
        }
        return true;
    case MBMODE: {   // IDEC: macroblock_type, then dct_type, then quantiser_scale_code
        const u32 v = peek32();
        if (!(v >> 30)) {
            if (available() < 2) return false;
            ctrl = (ctrl | ECD) & ~SCD;
            cbp = pattern;
            step = TOP;
            return true;
        }
        u32 len = (v >> 31) ? 1 : 2;
        const bool quant = len == 2, dct_type = cmd & (1u << 24);
        const u32 total = len + dct_type + (quant ? 5 : 0);
        if (!need(total)) return false;
        modes = M_INTRA;
        if (dct_type) {
            if ((v >> (31 - len)) & 1) modes |= M_FIELD_DCT;
            len++;
        }
        if (quant) {
            const u32 code = (v >> (27 - len)) & 31;
            qscale = (ctrl & QST) ? nonlinear_scale[code] : code * 2;
        }
        consume(total);
        pattern = 0x3F; block = 0;
        std::memset(mb, 0, sizeof mb);
        step = BLOCKS;
        return true;
    }
    case CBP: {
        const u32 v = peek32();
        const ipuvlc::Code e = t.cbp.at(v);
        if (!e.len) {
            if (available() < 9) return false;
            pattern = 0;
        } else {
            if (!need(e.len)) return false;
            consume(e.len);
            pattern = (u32)e.value;
        }
        step = BLOCKS;
        return true;
    }
    case BLOCKS:
        for (; block < 6; block++) {
            if (!(pattern & (32u >> block))) continue;
            if (!decode_block(intra, block < 4 ? 0 : (int)block - 3)) return false;
            place_block(intra);
        }
        cbp = pattern;
        macroblocks++;
        if (slice) {
            u8 yuv[384], rgba[1024];
            for (int k = 0; k < 384; k++) yuv[k] = (u8)mb[k];
            convert(yuv, rgba, cmd & (1u << 25));
            emit_rgb(rgba, cmd & (1u << 27), cmd & (1u << 26));
        } else {
            ctrl &= ~SCD;
            emit_bytes(mb, sizeof mb);
        }
        step = DRAIN;
        return true;
    case DRAIN:   // go on once what is left fits in the output FIFO
        sys->ipu_dma_out();
        if (out.size() > 8) return false;
        step = slice ? MBA : STARTCODE;
        return true;
    case MBA: {   // IDEC: macroblock_address_increment of the next macroblock, or the end of the slice
        const u32 v = peek32();
        const ipuvlc::Code e = t.mba.at(v);
        if (!e.len) {
            if (available() < 11) return false;
            ctrl &= ~SCD;
            step = STARTCODE;
            return true;
        }
        if (!need(e.len)) return false;
        consume(e.len);
        if (e.value == ipuvlc::MBA_ESCAPE) loops += 33;
        else if (e.value != ipuvlc::MBA_STUFFING) {
            if (loops + (u32)e.value > 1) dc[0] = dc[1] = dc[2] = dc_reset;   // skipped macroblocks
            loops = 0;
            step = MBMODE;
        }
        return true;
    }
    case STARTCODE:
        if (!need(8)) return false;
        if (peek(8)) { step = TOP; return true; }
        consume((8 - (bp & 7)) & 7);
        step = FINDCODE;
        return true;
    case FINDCODE: {   // eight zero bits: a start code follows, after any amount of zero stuffing
        if (!need(24)) return false;
        const u32 v = peek(24);
        if (v) { ctrl |= v == 1 ? SCD : ECD; step = TOP; }
        else consume(8);
        return true;
    }
    case TOP:
        if (!need(32)) return false;
        top = peek32();
        finish();
        return true;
    default: finish(); return true;
    }
}

bool Ipu::step_vdec() {
    const auto& t = ipuvlc::tables();
    switch (step) {
    case SKIP:
        if (!need(cmd & 63)) return false;
        consume(cmd & 63);
        step = DECODE;
        return true;
    case DECODE: {
        if (!need(32)) return false;
        const u32 v = peek32();
        u32 value = 0, len = 0;
        switch ((cmd >> 26) & 3) {
        case 0: {   // macroblock_address_increment
            const ipuvlc::Code e = t.mba.at(v);
            if (e.len && (e.value != ipuvlc::MBA_STUFFING || (ctrl & MP1))) { value = (u32)e.value; len = e.len; }
        } break;
        case 1: {   // macroblock_type of the picture type in CTRL
            const u32 type = (ctrl >> 24) & 7;
            if (type == 4) {   // D pictures have the single code "1"
                len = 1;
                if (v >> 31) value = M_INTRA; else { consume(1); len = 0; }
                break;
            }
            const ipuvlc::Code e = type == 2 ? t.mb_p.at(v) : type == 3 ? t.mb_b.at(v) : t.mb_i.at(v);
            if (!e.len) break;
            value = (u32)e.value; len = e.len;
            if (type == 3 || (type == 2 && (value & M_FORWARD))) value |= M_MC_FRAME;
        } break;
        case 2:   // motion_code
            if (v >> 31) { len = 1; value = 0; }
            else {
                const ipuvlc::Code e = t.motion.at(v);
                if (!e.len) break;
                len = e.len + 1u;
                const bool negative = (v >> (31 - e.len)) & 1;
                value = (u32)(negative ? -e.value : e.value) & 0xFFFF;
            }
            break;
        case 3:   // dmvector
            if (!(v >> 31)) { len = 1; value = 0; }
            else { len = 2; value = (v & 0x40000000u) ? 0xFFFF : 1; }
            break;
        }
        consume(len);
        data = value | len << 16;
        if (data) ctrl &= ~ECD; else ctrl |= ECD;
        step = TOP;
        return true;
    }
    default:
        if (!need(32)) return false;
        top = peek32();
        finish();
        return true;
    }
}

bool Ipu::step_command() {
    switch (command()) {
    case IDEC: case BDEC: return step_slice();
    case VDEC: return step_vdec();
    case FDEC:
        if (step == SKIP) {
            if (!need(cmd & 63)) return false;
            consume(cmd & 63);
            step = DECODE;
            return true;
        }
        if (!need(32)) return false;
        data = top = peek32();
        finish();
        return true;
    case SETIQ:
        if (step == SKIP) {
            if (!need(cmd & 63)) return false;
            consume(cmd & 63);
            step = START;
            return true;
        }
        if (!read_raw(64)) return false;
        for (int k = 0; k < 64; k++) ((cmd & (1u << 27)) ? niq : iq)[zigzag[k]] = raw[k];   // sent in zigzag order
        finish();
        return true;
    case SETVQ:
        if (!read_raw(32)) return false;
        for (int k = 0; k < 16; k++) clut[k] = (u16)(raw[2 * k] | raw[2 * k + 1] << 8);
        finish();
        return true;
    case CSC: case PACK: {
        const u32 count = cmd & 0x7FF;
        if (step == DRAIN) {
            sys->ipu_dma_out();
            if (out.size() > 8) return false;
            loops++;
            step = START;
            return true;
        }
        if (loops >= count) { finish(); return true; }
        const bool rgb16 = cmd & (1u << 27), dither = cmd & (1u << 26);
        if (command() == CSC) {
            if (!read_raw(384)) return false;
            u8 rgba[1024];
            convert(raw, rgba, false);
            emit_rgb(rgba, rgb16, dither);
        } else {
            if (!read_raw(1024)) return false;
            if (rgb16) emit_rgb(raw, true, dither);
            else {   // nearest CLUT entry, four bits a pixel
                u8 index4[128] = {};
                for (int p = 0; p < 256; p++) {
                    int c[3];
                    for (int k = 0; k < 3; k++) {
                        static const int matrix[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
                        c[k] = clamp(raw[4 * p + k] + (dither ? matrix[(p >> 4) & 3][p & 3] : 0), 0, 255) >> 3;
                    }
                    int best = 0, distance = 1 << 30;
                    for (int n = 0; n < 16; n++) {
                        const int r = c[0] - (clut[n] & 31), g = c[1] - ((clut[n] >> 5) & 31), b = c[2] - ((clut[n] >> 10) & 31);
                        const int d = r * r + g * g + b * b;
                        if (d < distance) { distance = d; best = n; }
                    }
                    index4[p >> 1] |= (u8)(best << ((p & 1) * 4));
                }
                emit_bytes(index4, sizeof index4);
            }
        }
        macroblocks++;
        step = DRAIN;
        return true;
    }
    default: finish(); return true;
    }
}

// ---------------- colour conversion ----------------
// The integer form of ITU-R BT.601 that the IPU uses; input is Y 16x16, Cb 8x8, Cr 8x8
void Ipu::convert(const u8* yuv, u8* rgba, bool sgn) const {
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++, rgba += 4) {
            const int c = (y >> 1) * 8 + (x >> 1);
            const int lum = (0x95 * std::max(0, yuv[y * 16 + x] - 16)) >> 6;
            const int cb = yuv[256 + c] - 128, cr = yuv[320 + c] - 128;
            const u32 r = (u32)clamp((lum + ((0xCC * cr) >> 6) + 1) >> 1, 0, 255);
            const u32 g = (u32)clamp((lum + ((-0x68 * cr) >> 6) + ((-0x32 * cb) >> 6) + 1) >> 1, 0, 255);
            const u32 b = (u32)clamp((lum + ((0x102 * cb) >> 6) + 1) >> 1, 0, 255);
            u32 pixel = r | g << 8 | b << 16 | 0x80000000u;
            // SETTH: dark pixels become transparent (first threshold) or half transparent (second)
            auto below = [&](u32 limit) { return r < limit && g < limit && b < limit; };
            if (thresh[0] && below(thresh[0])) pixel = 0;
            else if (thresh[1] && below(thresh[1])) pixel = (pixel & 0x00FFFFFF) | 0x40000000u;
            if (sgn) pixel ^= 0x00808080;
            std::memcpy(rgba, &pixel, 4);
        }
}

void Ipu::emit_rgb(const u8* rgba, bool rgb16, bool dither) {
    if (!rgb16) { emit_bytes(rgba, 1024); return; }
    static const int matrix[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
    u16 to[256];
    for (int p = 0; p < 256; p++) {
        const int d = dither ? matrix[(p >> 4) & 3][p & 3] : 0;
        const int r = clamp(rgba[4 * p] + d, 0, 255) >> 3, g = clamp(rgba[4 * p + 1] + d, 0, 255) >> 3;
        const int b = clamp(rgba[4 * p + 2] + d, 0, 255) >> 3;
        to[p] = (u16)(r | g << 5 | b << 10 | (rgba[4 * p + 3] == 0x40 ? 0x8000 : 0));
    }
    emit_bytes(to, sizeof to);
}

void Ipu::emit_bytes(const void* p, size_t bytes) {
    for (size_t at = 0; at < bytes; at += 16) {
        Q q;
        std::memcpy(&q, (const u8*)p + at, 16);
        out.push_back(q);
    }
}
} // namespace ps2
