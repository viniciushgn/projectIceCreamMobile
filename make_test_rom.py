# makes test.nds: a tiny arm9 program that draws an animated pattern in framebuffer mode
# hold A (X key) to pause the animation
# the arm code is assembled by hand with the helpers below (no devkitarm needed)
import struct

AL, EQ, NE, LT = 0xE, 0x0, 0x1, 0xB
AND, EOR, ADD, TST, CMP, ORR, MOV = 0x0, 0x1, 0x4, 0x8, 0xA, 0xC, 0xD
LSL, LSR = 0, 1

def imm_rot(v):
    for rot in range(16):
        x = ((v << (2 * rot)) | (v >> (32 - 2 * rot))) & 0xFFFFFFFF
        if x < 256:
            return (rot << 8) | x
    raise Exception("cant encode immediate " + hex(v))

def dp_i(opc, rd, rn, val, s=0, cond=AL):
    return cond << 28 | 1 << 25 | opc << 21 | s << 20 | rn << 16 | rd << 12 | imm_rot(val)

def dp_r(opc, rd, rn, rm, shtype=0, shamt=0, s=0, cond=AL):
    return cond << 28 | opc << 21 | s << 20 | rn << 16 | rd << 12 | shamt << 7 | shtype << 5 | rm

def str_i(rd, rn, off, byte=0):  # str/strb rd, [rn, #off]
    return AL << 28 | 1 << 26 | 1 << 24 | 1 << 23 | byte << 22 | rn << 16 | rd << 12 | off

def ldrh(rd, rn, off):  # ldrh rd, [rn, #off]  (off < 256)
    return AL << 28 | 1 << 24 | 1 << 23 | 1 << 22 | 1 << 20 | rn << 16 | rd << 12 | (off >> 4) << 8 | 0xB0 | (off & 15)

def strh_post(rd, rn, off):  # strh rd, [rn], #off
    return AL << 28 | 1 << 23 | 1 << 22 | rn << 16 | rd << 12 | (off >> 4) << 8 | 0xB0 | (off & 15)

code = []
labels = {}
def emit(x): code.append(x)
def label(name): labels[name] = len(code)
def b(cond, name): code.append(("b", cond, name))

emit(dp_i(MOV, 0, 0, 0x04000000))        # r0 = io base
emit(dp_i(MOV, 1, 0, 0x00020000))        # DISPCNT = mode 2 (vram display)
emit(str_i(1, 0, 0))
emit(dp_i(MOV, 1, 0, 0x80))              # VRAMCNT_A = enabled, lcdc
emit(str_i(1, 0, 0x240, byte=1))
emit(dp_i(ADD, 9, 0, 0x130))             # r9 = &KEYINPUT
emit(dp_i(MOV, 5, 0, 0))                 # r5 = frame counter
emit(dp_i(MOV, 6, 0, 0x06800000))        # r6 = vram bank A
label("frame")
label("wait_vb")
emit(ldrh(1, 0, 6))                      # vcount
emit(dp_i(CMP, 0, 1, 192, s=1))
b(NE, "wait_vb")
emit(dp_r(MOV, 2, 0, 6))                 # r2 = pixel pointer
emit(dp_i(MOV, 3, 0, 0))                 # y = 0
label("yloop")
emit(dp_i(MOV, 4, 0, 0))                 # x = 0
label("xloop")
emit(dp_r(ADD, 7, 4, 5))                 # red = (x + frame) & 31
emit(dp_i(AND, 7, 7, 31))
emit(dp_i(AND, 8, 3, 31))                # green = y & 31
emit(dp_r(ORR, 7, 7, 8, LSL, 5))
emit(dp_r(EOR, 8, 4, 3))                 # blue = ((x ^ y) >> 3) & 31
emit(dp_r(MOV, 8, 0, 8, LSR, 3))
emit(dp_i(AND, 8, 8, 31))
emit(dp_r(ORR, 7, 7, 8, LSL, 10))
emit(strh_post(7, 2, 2))
emit(dp_i(ADD, 4, 4, 1))
emit(dp_i(CMP, 0, 4, 256, s=1))
b(LT, "xloop")
emit(dp_i(ADD, 3, 3, 1))
emit(dp_i(CMP, 0, 3, 192, s=1))
b(LT, "yloop")
emit(ldrh(1, 9, 0))                      # keys
emit(dp_i(TST, 0, 1, 1, s=1))
emit(dp_i(ADD, 5, 5, 1, cond=NE))        # A not held -> next frame
label("wait_novb")
emit(ldrh(1, 0, 6))
emit(dp_i(CMP, 0, 1, 192, s=1))
b(EQ, "wait_novb")
b(AL, "frame")

words = []
for i, c in enumerate(code):
    if isinstance(c, tuple):
        _, cond, name = c
        off = labels[name] - (i + 2)
        words.append(cond << 28 | 0b101 << 25 | (off & 0xFFFFFF))
    else:
        words.append(c)
arm9 = b"".join(struct.pack("<I", w) for w in words)
arm7 = struct.pack("<I", 0xEAFFFFFE)  # b . (arm7 just loops, emu ignores it anyway)

header = bytearray(0x200)
header[0:12] = b"TESTDEMO\0\0\0\0"
header[0x0C:0x10] = b"####"
arm9_off = 0x200
arm7_off = arm9_off + ((len(arm9) + 0x1FF) & ~0x1FF)
struct.pack_into("<IIII", header, 0x20, arm9_off, 0x02000000, 0x02000000, len(arm9))
struct.pack_into("<IIII", header, 0x30, arm7_off, 0x037F8000, 0x037F8000, len(arm7))

rom = bytearray(header)
rom += arm9
rom += b"\0" * (arm7_off - len(rom))
rom += arm7
with open("test.nds", "wb") as f:
    f.write(rom)
print("wrote test.nds,", len(words), "arm instructions")
