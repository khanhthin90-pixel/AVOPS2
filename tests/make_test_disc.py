#!/usr/bin/env python3
"""Build a tiny PS2 test disc (no Sony code): the EE program checks 400 KB of its own data
that had to come through the CDVD drive, prints the result and draws it with the GS."""
import struct, random, sys

T0, T1, T2, T3, T4 = 8, 9, 10, 11, 12
code = []
def emit(w): code.append(w & 0xFFFFFFFF)
def li(r, v): emit(0x3C000000 | r << 16 | (v >> 16) & 0xFFFF); emit(0x34000000 | r << 21 | r << 16 | v & 0xFFFF)
def sw(r, addr): li(1, addr); emit(0xAC200000 | r << 16)
def sd64(addr, v):   # build a 64-bit constant in t2 and store it
    li(T2, v >> 32); emit(0x0000003C | T2 << 16 | T2 << 11)          # dsll32 t2,t2,0
    li(T3, v & 0xFFFFFFFF); emit(0x0000003C | T3 << 16 | T3 << 11); emit(0x0000003E | T3 << 16 | T3 << 11)
    emit(0x00000025 | T2 << 21 | T3 << 16 | T2 << 11)                # or t2,t2,t3
    li(1, addr); emit(0xFC200000 | T2 << 16)

BASE, DATA, GIF = 0x00100000, 0x00110000, 0x00108000
random.seed(1)
blob = struct.pack("<102400I", *[random.getrandbits(32) for _ in range(102400)])
total = sum(struct.unpack("<102400I", blob)) & 0xFFFFFFFF

li(T0, DATA); li(T1, 102400); li(T4, 0)
loop = len(code)
emit(0x8C000000 | T0 << 21 | T2 << 16)                    # lw t2,0(t0)
emit(0x00000021 | T4 << 21 | T2 << 16 | T4 << 11)         # addu t4,t4,t2
emit(0x24000000 | T0 << 21 | T0 << 16 | 4)
emit(0x24000000 | T1 << 21 | T1 << 16 | 0xFFFF)
emit(0x14000000 | T1 << 21 | (loop - len(code) - 1) & 0xFFFF)
emit(0)
li(T3, total)
bad = len(code); emit(0); emit(0)                          # bne t4,t3,bad
def say(text):
    for ch in text: li(T2, ord(ch)); emit(0xA0200000 | T2 << 16) if False else None; li(1, 0x1000F180); emit(0xA0200000 | T2 << 16)
say("DISC ELF: data OK\n")
skip = len(code); emit(0); emit(0)
fail = len(code); say("DISC ELF: data BAD\n")
draw = len(code)
code[bad] = 0x14000000 | T4 << 21 | T3 << 16 | (fail - bad - 1)
code[skip] = 0x10000000 | (draw - skip - 1)

sd64(0x12000000, 0x66)                                     # PMODE: circuit 2
sd64(0x12000020, 0)                                        # SMODE2: progressive
sd64(0x12000090, 10 << 9)                                  # DISPFB2
sd64(0x120000A0, (447 << 44) | (2559 << 32) | (3 << 23))   # DISPLAY2 640x448
sw(0, 0x1000A030)
li(T2, GIF); sw(T2, 0x1000A010)
li(T2, 0); qwc_at = len(code) - 2; sw(T2, 0x1000A020)
li(T2, 0x101); sw(T2, 0x1000A000)
emit(0x1000FFFF); emit(0)

def rect(x0, y0, x1, y1, rgb):
    return [(6, 0), (rgb | 0x80 << 24, 1), (x0 * 16 | (y0 * 16) << 16, 5), (x1 * 16 | (y1 * 16) << 16, 5)]
ad = [(10 << 16, 0x4C), (1 << 32, 0x4E), (0, 0x18), (639 << 16 | 447 << 48, 0x40), (0x30000, 0x47), (1, 0x1A)]
ad += rect(0, 0, 640, 448, 0x402010) + rect(120, 120, 520, 330, 0x20C040)
packet = struct.pack("<QQ", len(ad) | 1 << 15 | 1 << 60, 0xE) + b"".join(struct.pack("<QQ", v, r) for v, r in ad)
code[qwc_at + 1] = 0x34000000 | T2 << 21 | T2 << 16 | len(packet) // 16

image = bytearray(DATA - BASE) + blob
text = struct.pack("<%dI" % len(code), *code)
assert len(text) < GIF - BASE
image[:len(text)] = text
image[GIF - BASE:GIF - BASE + len(packet)] = packet
ehdr = b"\x7fELF\x01\x01\x01" + bytes(9) + struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, BASE, 52, 0, 0x20924001, 52, 32, 1, 0, 0, 0)
phdr = struct.pack("<8I", 1, 0x1000, BASE, BASE, len(image), len(image), 7, 0x1000)
elf = (ehdr + phdr).ljust(0x1000, b"\0") + bytes(image)

def both32(v): return struct.pack("<I", v) + struct.pack(">I", v)
def both16(v): return struct.pack("<H", v) + struct.pack(">H", v)
def record(name, lba, size, flags=0):
    n = len(name); ln = 33 + n + (1 - n % 2)
    r = bytes([ln, 0]) + both32(lba) + both32(size) + bytes(7) + bytes([flags, 0, 0]) + both16(1) + bytes([n]) + name
    return r.ljust(ln, b"\0")
cnf = b"BOOT2 = cdrom0:\\TEST_000.01;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
esec = (len(elf) + 2047) // 2048
# With "dvd" the image is laid out and sized like a DVD (test_ps2_dvd.iso, a sparse 750 MB file): the drive library
# of the console reads the path table of a DVD from sector 257, where the mastering tools put it.
dvd = "dvd" in sys.argv[1:]
PT, ROOT, CNF, FILE = (257, 261, 262, 263) if dvd else (18, 22, 23, 24)
total_sectors = FILE + esec + 4
sectors = [bytes(2048)] * total_sectors
if dvd: total_sectors = 384000
root = record(b"\0", ROOT, 2048, 2) + record(b"\1", ROOT, 2048, 2) + record(b"SYSTEM.CNF;1", CNF, len(cnf)) + record(b"TEST_000.01;1", FILE, len(elf))
pvd = bytearray(2048); pvd[:7] = b"\1CD001\1"; pvd[8:19] = b"PLAYSTATION"
pvd[80:88] = both32(total_sectors); pvd[120:124] = both16(1); pvd[124:128] = both16(1); pvd[128:132] = both16(2048); pvd[132:140] = both32(10)
struct.pack_into("<I", pvd, 140, PT); struct.pack_into(">I", pvd, 148, PT + 1); pvd[156:190] = record(b"\0", ROOT, 2048, 2)
sectors[16] = bytes(pvd); sectors[17] = b"\xffCD001\1".ljust(2048, b"\0")
sectors[PT] = struct.pack("<BBIH", 1, 0, ROOT, 1).ljust(2048, b"\0"); sectors[PT + 1] = struct.pack(">BBIH", 1, 0, ROOT, 1).ljust(2048, b"\0")
sectors[ROOT] = root.ljust(2048, b"\0"); sectors[CNF] = cnf.ljust(2048, b"\0")
for i in range(esec): sectors[FILE + i] = elf[i * 2048:(i + 1) * 2048].ljust(2048, b"\0")
with open("test_ps2_dvd.iso" if dvd else "test_ps2.iso", "wb") as out:
    out.write(b"".join(sectors))
    if dvd: out.truncate(total_sectors * 2048)
