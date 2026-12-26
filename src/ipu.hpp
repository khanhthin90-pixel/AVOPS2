// IPU: the PS2 image processing unit (MPEG-1/2 macroblock decoding, colour conversion, vector quantisation).
// Register, command and FIFO behaviour follows PCSX2's pcsx2/IPU as a reference; the code is our own and the
// variable length codes are the ones of ISO/IEC 13818-2 annex B.
//
// A command runs as far as its input and output allow and then returns: run() continues it once more data
// has arrived or output has been taken. The core knows nothing about the DMA controller beyond two calls
// into System, ipu_dma_in() and ipu_dma_out().
#pragma once

namespace ps2 {

struct System;

struct Ipu {
    static constexpr u32 ECD = 1u << 14, SCD = 1u << 15, BUSY = 1u << 31;
    enum Cmd : u32 { BCLR, IDEC, BDEC, VDEC, FDEC, SETIQ, SETVQ, CSC, PACK, SETTH };

    System* sys{};

    void reset();
    u32 read(u32 offset);                  // 32-bit register read, offset from 0x10002000
    void write_cmd(u32 v);
    void write_ctrl(u32 v);
    bool run();                            // advance the current command; true if anything happened

    bool busy() const { return ctrl & BUSY; }
    u32 command() const { return cmd >> 28; }
    u32 input_count() const { return ifc; }
    bool input_full() const { return ifc == 8; }
    void push(const Q& q);                 // one qword into the input FIFO (only if not full)
    size_t output_count() const { return out.size(); }
    bool pop(Q& q);                        // one qword of output; false if there is none
    u32 bit_position() const { return bp | (ifc << 8) | (fp << 16); }   // IPU_BP

    u64 commands{}, macroblocks{};         // for the stall report

private:
    enum Step : u32 { SKIP, START, DECODE, MBMODE, CBP, BLOCKS, EMIT, DRAIN, MBA, STARTCODE, FINDCODE, TOP, DONE };

    u32 ctrl{}, cmd{}, data{}, top{}, cbp{}, thresh[2]{};
    u8 iq[64]{}, niq[64]{};                // quantiser matrices, in natural (row major) order
    u16 clut[16]{};                        // SETVQ, RGB555

    // Input: an 8-qword FIFO feeding a two-qword window that the bit pointer walks
    Q fifo[8]{}; u32 head{}, ifc{};
    u8 window[40]{}; u32 fp{}, bp{};
    std::deque<Q> out;

    // The command in progress
    Step step{DONE};
    u32 index{}, loops{};                  // position in a byte-wise transfer; macroblock number (CSC, PACK)
    u32 block{}, pos{}; bool in_block{};   // block 0-5, next coefficient of it
    u32 qscale{}, modes{}, pattern{};
    s32 dc[3]{};
    s16 coef[64]{};
    s16 mb[384]{};                         // Y 16x16, Cb 8x8, Cr 8x8: also the BDEC output format
    u8 raw[1024]{};                        // input of CSC, PACK, SETIQ, SETVQ

    bool need(u32 bits);                   // make that many bits (<= 128) visible in the window
    u32 peek32();                          // the next 32 bits, zeroes past the end of the data
    u32 peek(u32 bits) { return peek32() >> (32 - bits); }
    u32 available() const { return fp * 128 - (fp ? bp : 0); }
    void consume(u32 bits);
    bool read_raw(u32 bytes);
    void clear_input(u32 position);
    void finish();

    bool step_command();                   // false: waiting for input or output
    bool step_slice();                     // IDEC and BDEC
    bool step_vdec();
    bool decode_block(bool intra, int cc); // false: waiting for input
    void place_block(bool intra);
    void convert(const u8* yuv, u8* rgba, bool sgn) const;   // one macroblock to RGB32
    void emit_rgb(const u8* rgba, bool rgb16, bool dither);
    void emit_bytes(const void* p, size_t bytes);
};
} // namespace ps2
