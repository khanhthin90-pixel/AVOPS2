#!/usr/bin/env python3
"""Build test_ps1_gpu.exe, a PlayStation program (no Sony code) that draws every kind of thing the console's GPU
ports have to carry: GP0 words, a linked-list DMA, a block DMA, and VRAM read back with GPUREAD and with DMA.
It prints what it read through the kernel's putchar. Run it with  headless BIOS FRAMES disc=test_ps1.cue
exe=test_ps1_gpu.exe  (the program is started in place of the BIOS shell)."""
import struct

REG = {n: i for i, n in enumerate("zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 "
                                   "t8 t9 k0 k1 gp sp fp ra".split())}
BASE = 0x80010000
TEX = 0x80020000   # 64 x 32 pixels of texture, built by the program
BACK = 0x80028000  # and what comes back from VRAM
OT = 0x8002F000    # everything stays below the BIOS shell at 80030000h
PRIM = 0x8002F800


def assemble(source):
    lines, labels, pc = [], {}, BASE
    for raw in source.splitlines():
        text = raw.split("#")[0].strip()
        if not text:
            continue
        if text.endswith(":"):
            labels[text[:-1]] = pc
            continue
        op, _, rest = text.partition(" ")
        args = [a.strip() for a in rest.split(",")] if rest else []
        lines.append((pc, op, args))
        pc += 8 if op in ("li", "la") else 4
    out = []

    def value(s):
        return labels[s] if s in labels else int(s, 0)

    for pc, op, a in lines:
        r = lambda i: REG[a[i]]
        imm = lambda i: value(a[i]) & 0xFFFF
        rel = lambda i: ((labels[a[i]] - pc - 4) >> 2) & 0xFFFF
        if op in ("li", "la"):
            v = value(a[1]) & 0xFFFFFFFF
            out += [0x0F << 26 | r(0) << 16 | v >> 16, 0x0D << 26 | r(0) << 21 | r(0) << 16 | v & 0xFFFF]
        elif op in ("lw", "sw", "lbu", "lhu", "sh", "sb"):
            off, base = a[1].rstrip(")").split("(")
            code = {"lw": 0x23, "sw": 0x2B, "lbu": 0x24, "lhu": 0x25, "sh": 0x29, "sb": 0x28}[op]
            out.append(code << 26 | REG[base] << 21 | r(0) << 16 | int(off, 0) & 0xFFFF)
        elif op in ("addiu", "andi", "ori", "xori", "sltiu"):
            code = {"addiu": 9, "andi": 12, "ori": 13, "xori": 14, "sltiu": 11}[op]
            out.append(code << 26 | r(1) << 21 | r(0) << 16 | imm(2))
        elif op in ("addu", "subu", "and", "or", "xor", "sltu"):
            code = {"addu": 33, "subu": 35, "and": 36, "or": 37, "xor": 38, "sltu": 43}[op]
            out.append(r(1) << 21 | r(2) << 16 | r(0) << 11 | code)
        elif op in ("sll", "srl"):
            out.append(r(1) << 16 | r(0) << 11 | int(a[2], 0) << 6 | (0 if op == "sll" else 2))
        elif op in ("beq", "bne"):
            out.append((4 if op == "beq" else 5) << 26 | r(0) << 21 | r(1) << 16 | rel(2))
        elif op == "b":
            out.append(4 << 26 | rel(0))
        elif op in ("j", "jal"):
            out.append((2 if op == "j" else 3) << 26 | (labels[a[0]] >> 2) & 0x3FFFFFF)
        elif op == "jr":
            out.append(r(0) << 21 | 8)
        elif op == "jalr":
            out.append(r(0) << 21 | 31 << 11 | 9)
        elif op == "nop":
            out.append(0)
        else:
            raise ValueError(op)
    return struct.pack("<%dI" % len(out), *out), labels


def gp0(*words):
    return "".join("li a0, 0x%08X\nsw a0, 0x1810(s0)\n" % w for w in words)


def gp1(*words):
    return "".join("li a0, 0x%08X\nsw a0, 0x1814(s0)\n" % w for w in words)


def xy(x, y):
    return (y & 0xFFFF) << 16 | (x & 0xFFFF)


def text(label):
    return "la a0, %s\njal puts\nnop\n" % label


# An ordering table entry: header (length, next) and the primitive's words, written to RAM by the program
def node(index, words, next_address):
    address = PRIM + index * 0x40
    code = "li t0, 0x%08X\n" % address
    for k, w in enumerate([len(words) << 24 | next_address & 0xFFFFFF] + words):
        code += "li a0, 0x%08X\nsw a0, %d(t0)\n" % (w, k * 4)
    return code


def program():
    s = """
li s0, 0x1F800000
li sp, 0x801FFF00
li a0, 0x0B0B0B0B
sw a0, 0x10F0(s0)          # DPCR: channels 2 and 6
"""
    s += text("hello")
    s += gp1(0x00000000, 0x01000000, 0x08000001, 0x06C60260, 0x07040010, 0x05000000, 0x03000000)
    s += gp0(0xE1000400, 0xE2000000, 0xE3000000, 0xE4000000 | 239 << 10 | 319, 0xE5000000, 0xE6000000)
    # background, a flat triangle, a shaded triangle, a flat quad: all with GP0 writes
    s += gp0(0x02401808, xy(0, 0), xy(320, 240))
    s += gp0(0x200000F0, xy(20, 20), xy(100, 30), xy(40, 100))
    s += gp0(0x300000FF, xy(120, 20), 0x0000FF00, xy(200, 30), 0x00FF0000, xy(150, 100))
    s += gp0(0x2800F0F0, xy(220, 20), xy(300, 20), xy(220, 90), xy(300, 90))
    # three rectangles through an ordering table made by DMA channel 6, sent by linked-list DMA
    s += """
li t1, 0x%08X
sw t1, 0x10E0(s0)          # D6 MADR: last entry of the table
li a0, 8
sw a0, 0x10E4(s0)
li a0, 0x11000002
sw a0, 0x10E8(s0)
""" % (OT + 7 * 4)
    rects = [(20, 120, 0x60F00000), (50, 135, 0x6000F000), (80, 150, 0x600000F0)]
    for k, (x, y, colour) in enumerate(rects):
        # entry 7 -> entry 6 -> ... ; each rectangle is linked in behind one table entry
        at = 6 - k * 2
        s += node(k, [colour, xy(x, y), xy(60, 40)], OT + (at - 1) * 4)
        s += "li t2, 0x%08X\nli a0, 0x%08X\nsw a0, %d(t2)\n" % (OT, (PRIM + k * 0x40) & 0xFFFFFF, at * 4)
    s += gp1(0x04000002)
    s += """
li a0, 0x%08X
sw a0, 0x10A0(s0)
sw zero, 0x10A4(s0)
li a0, 0x01000401
sw a0, 0x10A8(s0)
jal dma_wait
nop
""" % (OT + 7 * 4)
    s += text("list")
    # a texture: red across, green down, a white diagonal
    s += """
li t0, 0x%08X
li t1, 0                   # y
tex_row:
li t2, 0                   # x
tex_pixel:
sll t3, t1, 5
andi t4, t2, 31
or t3, t3, t4
bne t2, t1, tex_store
nop
li t3, 0x7FFF
tex_store:
sh t3, 0(t0)
addiu t0, t0, 2
addiu t2, t2, 1
sltiu a0, t2, 64
bne a0, zero, tex_pixel
nop
addiu t1, t1, 1
sltiu a0, t1, 32
bne a0, zero, tex_row
nop
""" % TEX
    # to VRAM at (640, 0) by block DMA: 1024 words
    s += gp0(0x01000000, 0xA0000000, xy(640, 0), xy(64, 32))
    s += """
li a0, 0x%08X
sw a0, 0x10A0(s0)
li a0, 0x00400010          # 64 blocks of 16 words
sw a0, 0x10A4(s0)
li a0, 0x01000201
sw a0, 0x10A8(s0)
jal dma_wait
nop
""" % TEX
    s += text("block")
    # the same texture drawn as a textured rectangle, unmodulated
    s += gp0(0xE100050A, 0x65808080, xy(200, 120), 0x00000000, xy(64, 32))
    # an 8 x 8 checker written to the screen with GP0 words
    words = []
    for y in range(8):
        for x in range(0, 8, 2):
            a = 0x7C1F if (x // 2 + y // 2) % 2 else 0x03FF
            words.append(a | a << 16)
    s += gp0(0xA0000000, xy(230, 170), xy(8, 8), *words)
    # VRAM back to the program with GPUREAD
    s += gp1(0x04000003)
    s += gp0(0x01000000, 0xC0000000, xy(640, 0), xy(64, 32))
    s += """
jal read_wait
nop
li t0, 0x%08X
li t1, 1024
pio:
lw a0, 0x1810(s0)
nop
sw a0, 0(t0)
addiu t0, t0, 4
addiu t1, t1, -1
bne t1, zero, pio
nop
jal compare
nop
""" % BACK
    s += text("pio")
    s += "addu a0, s3, zero\njal putx\nnop\n"
    # and once more with DMA
    s += gp0(0xC0000000, xy(640, 0), xy(64, 32))
    s += """
jal wipe
nop
jal read_wait
nop
li a0, 0x%08X
sw a0, 0x10A0(s0)
li a0, 0x00400010
sw a0, 0x10A4(s0)
li a0, 0x01000200
sw a0, 0x10A8(s0)
jal dma_wait
nop
jal compare
nop
""" % BACK
    s += text("dma")
    s += "addu a0, s3, zero\njal putx\nnop\n"
    # what GP1(10h) answers about the drawing area, and GPUSTAT
    s += gp1(0x04000000, 0x10000003)
    s += "lw s1, 0x1810(s0)\nnop\n" + gp1(0x10000004) + "lw s2, 0x1810(s0)\nnop\n"
    s += text("area")
    s += "addu a0, s1, zero\njal putx\nnop\naddu a0, s2, zero\njal putx\nnop\n"
    s += text("stat")
    s += "lw a0, 0x1814(s0)\nnop\njal putx\nnop\n"
    s += hard_cases()
    s += text("done")
    s += """
forever:
b forever
nop

dma_wait:                  # like libgpu's DrawSync: the DMA is over, then GPUSTAT bit 26 (ready)
lw a0, 0x10A8(s0)
li a1, 0x01000000
and a0, a0, a1
bne a0, zero, dma_wait
nop
ready_wait:
lw a0, 0x1814(s0)
li a1, 0x04000000
and a0, a0, a1
beq a0, zero, ready_wait
nop
jr ra
nop

read_wait:                 # GPUSTAT bit 27: VRAM data is ready
lw a0, 0x1814(s0)
li a1, 0x08000000
and a0, a0, a1
beq a0, zero, read_wait
nop
jr ra
nop

wipe:
li t0, 0x%08X
li t1, 1024
wipe_loop:
sw zero, 0(t0)
addiu t0, t0, 4
addiu t1, t1, -1
bne t1, zero, wipe_loop
nop
jr ra
nop

compare:                   # a0 = number of words that differ
li t0, 0x%08X
li t1, 0x%08X
li t2, 1024
li a0, 0
compare_loop:
lw t3, 0(t0)
lw t4, 0(t1)
addiu t0, t0, 4
addiu t1, t1, 4
beq t3, t4, compare_same
addiu t2, t2, -1
addiu a0, a0, 1
compare_same:
bne t2, zero, compare_loop
nop
addu s3, a0, zero
jr ra
nop

puts:                      # a0 = text; uses the kernel's B0(3Dh)
addiu sp, sp, -16
sw ra, 0(sp)
sw s4, 4(sp)
addu s4, a0, zero
puts_loop:
lbu a0, 0(s4)
nop
beq a0, zero, puts_end
addiu s4, s4, 1
jal putc
nop
b puts_loop
nop
puts_end:
lw ra, 0(sp)
lw s4, 4(sp)
addiu sp, sp, 16
jr ra
nop

putc:
addiu sp, sp, -24          # the kernel may write to the 16 bytes at sp
sw ra, 16(sp)
li t2, 0xB0
jalr t2
addiu t1, zero, 0x3D
lw ra, 16(sp)
addiu sp, sp, 24
jr ra
nop

putx:                      # print a0 as eight hex digits (or s3 after compare) and a new line
addiu sp, sp, -16
sw ra, 0(sp)
sw s4, 4(sp)
sw s5, 8(sp)
addu s4, a0, zero
li s5, 28
putx_loop:
li a1, 0
addu a0, s4, zero
addu a2, s5, zero
shift:
beq a2, zero, shifted
nop
srl a0, a0, 4
b shift
addiu a2, a2, -4
shifted:
andi a0, a0, 15
sltiu a1, a0, 10
bne a1, zero, digit
addiu a0, a0, 48
addiu a0, a0, 7
digit:
jal putc
nop
addiu s5, s5, -4
sltiu a0, s5, 29
bne a0, zero, putx_loop
nop
jal putc
addiu a0, zero, 10
lw ra, 0(sp)
lw s4, 4(sp)
lw s5, 8(sp)
addiu sp, sp, 16
jr ra
nop
""" % (BACK, TEX, BACK)
    return s


def pixel15(r, g, b):
    return r >> 3 | (g >> 3) << 5 | (b >> 3) << 10


def hard_cases():
    s = gp1(0x04000000)
    # 600 one-pixel tiles as fast as the program can write them: PS1DRV falls behind and the IOP has to wait
    s += """
li t0, 0                   # tile number
li t6, 0                   # x
li t7, 200                 # y
flood:
andi t1, t0, 31
sll t1, t1, 3              # red
srl t2, t0, 5
andi t2, t2, 31
sll t2, t2, 11             # green
or t1, t1, t2
li t2, 0x68000000
or t1, t1, t2
sw t1, 0x1810(s0)
sll t3, t7, 16
or t3, t3, t6
sw t3, 0x1810(s0)
addiu t6, t6, 1
sltiu t4, t6, 300
bne t4, zero, flood_next
nop
li t6, 0
addiu t7, t7, 1
flood_next:
addiu t0, t0, 1
sltiu t4, t0, 600
bne t4, zero, flood
nop
"""
    s += gp0(0xC0000000, xy(0, 200), xy(300, 2))
    s += """
jal read_wait
nop
li t0, 0                   # tile number, two per word
li s3, 0                   # wrong pixels
flood_check:
lw t5, 0x1810(s0)
li t4, 2
flood_half:
andi t1, t0, 31            # expected: red = number & 31, green = number >> 5
srl t2, t0, 5
andi t2, t2, 31
sll t2, t2, 5
or t1, t1, t2
andi t2, t5, 0x7FFF
beq t1, t2, flood_same
nop
addiu s3, s3, 1
flood_same:
srl t5, t5, 16
addiu t0, t0, 1
addiu t4, t4, -1
bne t4, zero, flood_half
nop
sltiu t4, t0, 600
bne t4, zero, flood_check
nop
"""
    s += text("flood") + "addu a0, s3, zero\njal putx\nnop\n"
    # a list node of 40 words (13 rectangles and a NOP): longer than PS1DRV takes in one piece
    words = []
    for k in range(13):
        words += [0x60000000 | (k + 2) << 19 | (20 - k) << 3, xy(4 + 24 * k, 104), xy(16, 12)]
    words.append(0)
    s += node(8, words, 0xFFFFFF)
    s += gp1(0x04000002)
    s += """
li a0, 0x%08X
sw a0, 0x10A0(s0)
li a0, 0x01000401
sw a0, 0x10A8(s0)
jal dma_wait
nop
li s3, 0
""" % (PRIM + 8 * 0x40)
    s += gp1(0x04000000)
    for k in range(13):
        s += gp0(0xC0000000, xy(4 + 24 * k + 8, 110), xy(2, 1))
        want = pixel15((20 - k) << 3, 0, (k + 2) << 3)
        s += """
jal read_wait
nop
lw t1, 0x1810(s0)
li t2, 0x%08X
li t3, 0x7FFF7FFF
and t1, t1, t3
beq t1, t2, long_same%d
nop
addiu s3, s3, 1
long_same%d:
""" % (want | want << 16, k, k)
    s += text("long") + "addu a0, s3, zero\njal putx\nnop\n"
    # an odd-sized block: 5 x 3 pixels, 8 words with half a word unused
    source = [(0x1111 * (k + 1)) & 0x7FFF for k in range(16)]
    packed = [source[k] | source[k + 1] << 16 for k in range(0, 16, 2)]
    s += gp0(0xA0000000, xy(701, 3), xy(5, 3), *packed)
    s += gp0(0xC0000000, xy(701, 3), xy(5, 3))
    s += "jal read_wait\nnop\nli s3, 0\n"
    for k, w in enumerate(packed):
        mask = 0x7FFF if k == 7 else 0x7FFF7FFF
        s += """lw t1, 0x1810(s0)
li t2, 0x%08X
li t3, 0x%08X
and t1, t1, t3
beq t1, t2, odd_same%d
nop
addiu s3, s3, 1
odd_same%d:
""" % (w & mask, mask, k, k)
    s += text("odd") + "addu a0, s3, zero\njal putx\nnop\n"
    # 320 x 200 pixels (32000 words) up with a block DMA and back with another; all 16 bits of every pixel
    s += """
li t0, 0x80100000
li t1, 0                   # word number
li t2, 32000
big_fill:
sll t3, t1, 7
addu t3, t3, t1
sll t4, t1, 17
xor t3, t3, t4
sw t3, 0(t0)
addiu t0, t0, 4
addiu t1, t1, 1
bne t1, t2, big_fill
nop
"""
    s += gp0(0x01000000, 0xA0000000, xy(320, 256), xy(320, 200))
    s += gp1(0x04000002)
    s += """
li a0, 0x80100000
sw a0, 0x10A0(s0)
li a0, 0x07D00010
sw a0, 0x10A4(s0)
li a0, 0x01000201
sw a0, 0x10A8(s0)
jal dma_wait
nop
"""
    s += gp1(0x04000003)
    s += gp0(0x01000000, 0xC0000000, xy(320, 256), xy(320, 200))
    s += """
jal read_wait
nop
li a0, 0x80140000
sw a0, 0x10A0(s0)
li a0, 0x07D00010
sw a0, 0x10A4(s0)
li a0, 0x01000200
sw a0, 0x10A8(s0)
jal dma_wait
nop
li t0, 0x80100000
li t1, 0x80140000
li t2, 32000
li s3, 0
big_compare:
lw t3, 0(t0)
lw t4, 0(t1)
addiu t0, t0, 4
addiu t1, t1, 4
beq t3, t4, big_same
addiu t2, t2, -1
addiu s3, s3, 1
big_same:
bne t2, zero, big_compare
nop
"""
    s += text("big") + "addu a0, s3, zero\njal putx\nnop\n"
    return s


STRINGS = {"flood": "600 tiles, wrong pixels ", "long": "long node, wrong rectangles ", "odd": "odd block differences ",
           "big": "320x200 differences ", "hello": "GPU test\n", "list": "linked list sent\n", "block": "block DMA sent\n",
           "pio": "GPUREAD differences ", "dma": "DMA read differences ", "area": "draw area ",
           "stat": "GPUSTAT ", "done": "GPU test done\n"}


def build():
    source = program()
    # the strings follow the code: assemble once to find their addresses
    placeholder = source + "".join("%s:\n" % k for k in STRINGS)
    code, _ = assemble(placeholder)
    addresses, data = {}, b""
    for name, value in STRINGS.items():
        addresses[name] = BASE + len(code) + len(data)
        data += value.encode() + b"\0"
    for name in STRINGS:
        source = source.replace("la a0, %s\n" % name, "li a0, 0x%08X\n" % addresses[name])
    code, _ = assemble(source)
    body = (code + data).ljust((len(code) + len(data) + 0x7FF) & ~0x7FF, b"\0")
    head = bytearray(0x800)
    head[:8] = b"PS-X EXE"
    struct.pack_into("<IIII", head, 0x10, BASE, 0, BASE, len(body))
    struct.pack_into("<II", head, 0x30, 0x801FFF00, 0)
    return bytes(head) + body


if __name__ == "__main__":
    open("test_ps1_gpu.exe", "wb").write(build())
