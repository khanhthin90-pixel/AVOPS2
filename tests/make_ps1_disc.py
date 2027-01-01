#!/usr/bin/env python3
"""Build a tiny PlayStation test disc (no Sony code): test_ps1.bin + test_ps1.cue.
The program prints one line through the PS1 kernel's putchar and then idles."""
import struct

def asm():
    V0, A0, T1, T2, S0, S1, RA = 2, 4, 9, 10, 16, 17, 31
    text = b"PS1 ELF: hello from the disc\n\0"
    base = 0x80010000
    code = [
        0x3C000000 | S0 << 16 | (base >> 16),        # lui s0, text
        0x34000000 | S0 << 21 | S0 << 16 | 0x100,    # ori s0, s0, 0x100
        0x90000000 | S0 << 21 | A0 << 16,            # loop: lbu a0, 0(s0)
        0,
        0x10000000 | A0 << 21 | 6,                   # beqz a0, done
        0x24000000 | T2 << 16 | 0xB0,                # li t2, 0xB0
        0x24000000 | T1 << 16 | 0x3D,                # li t1, 0x3D (std_out_putchar)
        0x00000009 | T2 << 21 | RA << 11,            # jalr t2
        0,
        0x10000000 | (-8 & 0xFFFF),                  # b loop
        0x24000000 | S0 << 21 | S0 << 16 | 1,        # addiu s0, 1
        0x10000000 | 0xFFFF,                         # done: b done
        0,
    ]
    body = struct.pack("<%dI" % len(code), *code).ljust(0x100, b"\0") + text
    body = body.ljust(0x800, b"\0")
    head = bytearray(0x800)
    head[:8] = b"PS-X EXE"
    struct.pack_into("<IIII", head, 0x10, base, 0, base, len(body))
    struct.pack_into("<II", head, 0x30, 0x801FFF00, 0)
    return bytes(head) + body

def both32(v): return struct.pack("<I", v) + struct.pack(">I", v)
def both16(v): return struct.pack("<H", v) + struct.pack(">H", v)
def record(name, lba, size, flags=0):
    n = len(name); ln = 33 + n + (1 - n % 2)
    r = bytes([ln, 0]) + both32(lba) + both32(size) + bytes(7) + bytes([flags, 0, 0]) + both16(1) + bytes([n]) + name
    return r.ljust(ln, b"\0")

def volume():
    exe = asm()
    cnf = b"BOOT = cdrom:\\SLUS_000.00;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n"
    esec = len(exe) // 2048
    total = 32 + esec
    sectors = [bytes(2048)] * total
    root = record(b"\0", 22, 2048, 2) + record(b"\1", 22, 2048, 2) + record(b"SLUS_000.00;1", 24, len(exe)) + record(b"SYSTEM.CNF;1", 23, len(cnf))
    pvd = bytearray(2048); pvd[:7] = b"\1CD001\1"; pvd[8:19] = b"PLAYSTATION"
    pvd[80:88] = both32(total); pvd[120:124] = both16(1); pvd[124:128] = both16(1); pvd[128:132] = both16(2048); pvd[132:140] = both32(10)
    struct.pack_into("<I", pvd, 140, 18); struct.pack_into(">I", pvd, 148, 19); pvd[156:190] = record(b"\0", 22, 2048, 2)
    sectors[16] = bytes(pvd); sectors[17] = b"\xffCD001\1".ljust(2048, b"\0")
    sectors[18] = struct.pack("<BBIH", 1, 0, 22, 1).ljust(2048, b"\0"); sectors[19] = struct.pack(">BBIH", 1, 0, 22, 1).ljust(2048, b"\0")
    sectors[22] = root.ljust(2048, b"\0"); sectors[23] = cnf.ljust(2048, b"\0")
    for i in range(esec): sectors[24 + i] = exe[i * 2048:(i + 1) * 2048]
    return sectors

def bcd(v): return v // 10 * 16 + v % 10
def raw(sectors):
    out = bytearray()
    for k, data in enumerate(sectors):
        s = bytearray(2352); s[1:11] = b"\xff" * 10
        at = k + 150
        s[12:16] = bytes([bcd(at // 4500), bcd(at // 75 % 60), bcd(at % 75), 2])
        s[18] = s[22] = 0x08
        s[24:2072] = data
        out += s
    return bytes(out)

open("test_ps1.bin", "wb").write(raw(volume()))
open("test_ps1.cue", "w").write('FILE "test_ps1.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
