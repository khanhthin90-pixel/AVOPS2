// IOP: MIPS R3000A interpreter (shared design with the PS1 core).
#include "ps2.hpp"
namespace ps2 {

void Iop::reset() {
    System* s = sys; *this = Iop{}; sys = s;
    sr = 0x00400000;   // BEV
}

void Iop::exception(u32 code, u32 cop) {
    sr = (sr & ~0x3Fu) | ((sr << 2) & 0x3F);
    cause = (cause & 0x0000FF00) | (code << 2) | (cop << 28);
    epc = cur;
    if (delay_slot) { epc -= 4; cause |= 0x80000000u; }
    pc = (sr & 0x00400000) ? 0xBFC00180 : 0x80000080;
    npc = pc + 4;
    branch = false;
}

void Iop::step() {
    cur = pc;
    delay_slot = branch;
    branch = false;
    if (cur & 3) { badv = cur; exception(4); return; }
    const u32 i = sys->iop_read(cur, 4);

    if ((sys->istat & sys->imask) && (sys->ictrl & 1)) cause |= 0x400; else cause &= ~0x400u;
    // A pending IRQ is held off one instruction when the next one is a GTE command
    if ((sr & 1) && (sr & cause & 0xFF00)) {
        if (ld_reg) { r[ld_reg] = ld_val; ld_reg = 0; }
        exception(0);
        return;
    }
    pc = npc;
    npc += 4;

    u32 pr = ld_reg, pv = ld_val;   // load still in flight
    ld_reg = 0;

    const u32 op = i >> 26, rs = (i >> 21) & 31, rt = (i >> 16) & 31, rd = (i >> 11) & 31;
    const u32 sh = (i >> 6) & 31, uimm = i & 0xFFFF, simm = (u32)(s32)(s16)i;
    const u32 a = r[rs], b = r[rt];

    auto set = [&](u32 reg, u32 v) { r[reg] = v; if (reg == pr) pr = 0; };
    auto load = [&](u32 reg, u32 v) { if (reg == pr) pr = 0; ld_reg = reg; ld_val = v; };
    auto jump = [&](u32 target, bool taken) { branch = true; if (taken) npc = target; };
    const u32 btarget = cur + 4 + (simm << 2);
    auto ovf_add = [&](u32 x, u32 y, u32 reg) {
        const u32 res = x + y;
        if (~(x ^ y) & (x ^ res) & 0x80000000u) exception(12); else set(reg, res);
    };
    auto bad = [&](u32 addr, u32 code) { badv = addr; exception(code); };
    const bool isolated = sr & 0x10000;

    switch (op) {
    case 0x00:
        switch (i & 63) {
        case 0x00: set(rd, b << sh); break;
        case 0x02: set(rd, b >> sh); break;
        case 0x03: set(rd, (u32)((s32)b >> sh)); break;
        case 0x04: set(rd, b << (a & 31)); break;
        case 0x06: set(rd, b >> (a & 31)); break;
        case 0x07: set(rd, (u32)((s32)b >> (a & 31))); break;
        case 0x08: jump(a, true); break;
        case 0x09: set(rd, cur + 8); jump(a, true); break;
        case 0x0C: exception(8); break;
        case 0x0D: exception(9); break;
        case 0x10: set(rd, hi); break;
        case 0x11: hi = a; break;
        case 0x12: set(rd, lo); break;
        case 0x13: lo = a; break;
        case 0x18: { const u64 p = (u64)((s64)(s32)a * (s32)b); lo = (u32)p; hi = (u32)(p >> 32); } break;
        case 0x19: { const u64 p = (u64)a * b; lo = (u32)p; hi = (u32)(p >> 32); } break;
        case 0x1A: {
            const s32 n = (s32)a, d = (s32)b;
            if (d == 0) { hi = a; lo = n >= 0 ? 0xFFFFFFFFu : 1; }
            else if (a == 0x80000000u && d == -1) { hi = 0; lo = 0x80000000u; }
            else { lo = (u32)(n / d); hi = (u32)(n % d); }
        } break;
        case 0x1B: if (b) { lo = a / b; hi = a % b; } else { lo = 0xFFFFFFFFu; hi = a; } break;
        case 0x20: ovf_add(a, b, rd); break;
        case 0x21: set(rd, a + b); break;
        case 0x22: { const u32 res = a - b; if ((a ^ b) & (a ^ res) & 0x80000000u) exception(12); else set(rd, res); } break;
        case 0x23: set(rd, a - b); break;
        case 0x24: set(rd, a & b); break;
        case 0x25: set(rd, a | b); break;
        case 0x26: set(rd, a ^ b); break;
        case 0x27: set(rd, ~(a | b)); break;
        case 0x2A: set(rd, (s32)a < (s32)b); break;
        case 0x2B: set(rd, a < b); break;
        default: exception(10);
        }
        break;
    case 0x01: {   // BLTZ / BGEZ and the and-link forms
        const bool taken = (rt & 1) ? (s32)a >= 0 : (s32)a < 0;
        if ((rt & 0x1E) == 0x10) set(31, cur + 8);
        jump(btarget, taken);
    } break;
    case 0x02: jump(((cur + 4) & 0xF0000000) | ((i & 0x03FFFFFF) << 2), true); break;
    case 0x03: set(31, cur + 8); jump(((cur + 4) & 0xF0000000) | ((i & 0x03FFFFFF) << 2), true); break;
    case 0x04: jump(btarget, a == b); break;
    case 0x05: jump(btarget, a != b); break;
    case 0x06: jump(btarget, (s32)a <= 0); break;
    case 0x07: jump(btarget, (s32)a > 0); break;
    case 0x08: ovf_add(a, simm, rt); break;
    case 0x09: set(rt, a + simm); break;
    case 0x0A: set(rt, (s32)a < (s32)simm); break;
    case 0x0B: set(rt, a < simm); break;
    case 0x0C: set(rt, a & uimm); break;
    case 0x0D: set(rt, a | uimm); break;
    case 0x0E: set(rt, a ^ uimm); break;
    case 0x0F: set(rt, uimm << 16); break;
    case 0x10:   // COP0
        if (rs == 0) {
            u32 v = 0;
            if (rd == 8) v = badv; else if (rd == 12) v = sr; else if (rd == 13) v = cause;
            else if (rd == 14) v = epc; else if (rd == 15) v = 0x1F;
            load(rt, v);
        } else if (rs == 4) {
            if (rd == 12) sr = b; else if (rd == 13) cause = (cause & ~0x300u) | (b & 0x300);
        } else if (rs >= 16 && (i & 63) == 0x10) sr = (sr & ~0xFu) | ((sr >> 2) & 0xF);
        break;
    case 0x11: case 0x12: case 0x13: exception(11, op & 3); break;
    case 0x20: load(rt, (u32)(s32)(s8)sys->iop_read(a + simm, 1)); break;
    case 0x24: load(rt, sys->iop_read(a + simm, 1)); break;
    case 0x21: case 0x25: {
        const u32 ad = a + simm;
        if (ad & 1) { bad(ad, 4); break; }
        const u32 v = sys->iop_read(ad, 2);
        load(rt, op == 0x21 ? (u32)(s32)(s16)v : v);
    } break;
    case 0x23: { const u32 ad = a + simm; if (ad & 3) bad(ad, 4); else load(rt, sys->iop_read(ad, 4)); } break;
    case 0x22: case 0x26: {   // LWL / LWR merge with a load still in flight
        const u32 ad = a + simm, w = sys->iop_read(ad & ~3u, 4), n = (ad & 3) * 8;
        const u32 old = (pr == rt && rt) ? pv : r[rt];
        u32 v;
        if (op == 0x22) v = (old & (0x00FFFFFFu >> n)) | (w << (24 - n));
        else v = n ? (old & (0xFFFFFFFFu << (32 - n))) | (w >> n) : w;
        load(rt, v);
    } break;
    case 0x28: if (!isolated) sys->iop_write(a + simm, b, 1); break;
    case 0x29: { const u32 ad = a + simm; if (ad & 1) bad(ad, 5); else if (!isolated) sys->iop_write(ad, b, 2); } break;
    case 0x2B: { const u32 ad = a + simm; if (ad & 3) bad(ad, 5); else if (!isolated) sys->iop_write(ad, b, 4); } break;
    case 0x2A: case 0x2E: {
        if (isolated) break;
        const u32 ad = a + simm, al = ad & ~3u, n = (ad & 3) * 8, w = sys->iop_read(al, 4);
        u32 v;
        if (op == 0x2A) v = (w & (n == 24 ? 0 : 0xFFFFFF00u << n)) | (b >> (24 - n));
        else v = (w & (n ? 0xFFFFFFFFu >> (32 - n) : 0)) | (b << n);
        sys->iop_write(al, v, 4);
    } break;
    default: exception(10);
    }

    if (pr) r[pr] = pv;
    r[0] = 0;
}
} // namespace ps2
