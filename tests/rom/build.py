#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Builds the CPS1 and CPS2 test program: build.py folder [cps1|qsound|stars|cps2]

Needs m68k-linux-gnu-gcc and sdcc. Writes maincpu.bin, audiocpu.bin, gfx.bin and oki.bin (or qsound.bin) to the folder, each
as the board's memory holds it, for mkset to pack. The programs it compiles are kept in tests/rom/ready too, so that the tests
run without either compiler (build.py folder kind --ready uses those).
"""
import math, os, random, re, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
out, kind = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "cps1"
ready = "--ready" in sys.argv
os.makedirs(out, exist_ok=True)
if not ready:
    os.makedirs(here + "/ready", exist_ok=True)


def run(*command):
    subprocess.run(command, check=True)


# Where the PALs' equations let each layer read, in units of 64 bytes: the set sf2ce's S9263B, forgottn's LW621
# (whose second bank has the stars, too) and dino's CD63B, which lets each read anywhere (cps1-games.inc has them)
if kind == "cps1":
    unit = {"font": 0x14000, "scroll2": 0x15000, "scroll3": 0x12000, "sprites": 0x00000}
    tile = {"font": 0x4000, "scroll2": 0x2800, "scroll3": 0x400, "sprites": 0}
    gfx_size = 0x600000
elif kind == "stars":
    unit = {"font": 0x4000, "scroll2": 0xD000, "scroll3": 0xA000, "sprites": 0}
    tile = {"font": 0x4000, "scroll2": 0x2800, "scroll3": 0x400, "sprites": 0}
    gfx_size = 0x400000
elif kind == "cps2":
    # The layers read the second 8 MiB, the sprites from the start (ssf2 has 12 MiB in all)
    unit = {"font": 0x24000, "scroll2": 0x25000, "scroll3": 0x22000, "sprites": 0}
    tile = {"font": 0x4000, "scroll2": 0x2800, "scroll3": 0x400, "sprites": 0}
    gfx_size = 0xC00000
else:
    unit = {"font": 0x4000, "scroll2": 0x5000, "scroll3": 0x2000, "sprites": 0}
    tile = {"font": 0x4000, "scroll2": 0x2800, "scroll3": 0x400, "sprites": 0}
    gfx_size = 0x400000

with open(here + "/tiles.h", "w") as f:
    f.write("// Made by build.py.\nenum { TILE_FONT = 0x%x, TILE_SCROLL2 = 0x%x, TILE_SCROLL3 = 0x%x, TILE_SPRITES = 0x%x, ENABLE_A = 0x0E };\n" %
            (tile["font"], tile["scroll2"], tile["scroll3"], tile["sprites"]))

q = kind in ("qsound", "cps2")  # its sound board has QSound
names = {"main": here + "/ready/%s-main.bin" % kind, "sound": here + "/ready/%s-sound.bin" % ("qsound" if q else kind)}
if not ready:
    flags = {"qsound": ["-DQSOUND"], "stars": ["-DSTARS"], "cps2": ["-DQSOUND", "-DCPS2"]}.get(kind, [])
    # (No libgcc: the one that comes with it is for the 68020)
    run("m68k-linux-gnu-gcc", "-m68000", "-Os", "-ffreestanding", "-nostdlib", "-fno-builtin", "-fomit-frame-pointer", "-fno-pic", "-Wall", "-Wno-parentheses",
        *flags, "-T", here + "/cps1.ld", "-Wl,--build-id=none", here + "/main.c", "-o", out + "/main.elf")
    run("m68k-linux-gnu-objcopy", "-O", "binary", "-R", ".bss", out + "/main.elf", names["main"])
    start, program = ("crt0.s", "sound.c") if kind != "qsound" else ("crt0q.s", "soundq.c")
    run("sdasz80", "-o", out + "/crt0.rel", here + "/" + start)
    run("sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x100" if kind != "qsound" else "0x8100", "--data-loc", "0xd000" if kind != "qsound" else "0xc000",
        out + "/crt0.rel", here + "/" + program, "-o", out + "/sound.ihx")
    code = bytearray(0x10000)
    for line in open(out + "/sound.ihx"):
        n, at, what = int(line[1:3], 16), int(line[3:7], 16), int(line[7:9], 16)
        if what == 0:
            code[at:at + n] = bytes.fromhex(line[9:9 + 2 * n])
    open(names["sound"], "wb").write(code.rstrip(b"\0"))


def region(name, size, parts, fill=0xFF):
    data = bytearray([fill]) * size
    for at, part in parts:
        data[at:at + len(part)] = part
    assert len(data) == size, name
    open("%s/%s.bin" % (out, name), "wb").write(data)


region("maincpu", 0x400000, [(0, open(names["main"], "rb").read())])
if not q:
    region("audiocpu", 0x18000, [(0, open(names["sound"], "rb").read())])
else:
    # The Kabuki's own 32 KB only jumps to the first bank, which is not encrypted (the CPS2's has nothing encrypted)
    region("audiocpu", 0x28000 if kind == "qsound" else 0x50000, [(0, bytes.fromhex("c30080")), (0x38, bytes.fromhex("c30380")), (0x10000, open(names["sound"], "rb").read()[0x8000:])])

# The graphics: noise everywhere, so that a wrong tile shows, and our tiles where the program looks
random.seed(1)
noise = random.randbytes(0x10000)
gfx = bytearray((noise * (gfx_size // len(noise) + 1))[:gfx_size])


def dots(at, width, height, pen):
    """8 bytes for 16 dots: the left 8 first, a byte for each bit plane, the lowest first"""
    for y in range(height):
        for x in range(0, width, 8):
            for plane in range(4):
                bits = 0
                for i in range(8):
                    bits |= (pen(x + i, y) >> plane & 1) << (7 - i)
                gfx[at + y * width // 2 + x // 2 + plane] = bits


letters = [[int(v, 16) for v in re.findall("0x([0-9A-F]{2})", line)] or [0] * 8
           for line in open(here + "/../../libretro/picker.c") if re.match(r"\t\{ 0(x|  *\})", line)][:95]
assert len(letters) == 95
for n, rows in enumerate(letters):
    for half in 0, 8:  # both halves of the 16 dots: which one a column shows is the chip's to choose
        for y in range(8):
            for plane in range(4):
                gfx[(unit["font"] + n) * 64 + y * 8 + half // 2 + plane] = ~(rows[y] << 2) & 0xFF
for n in range(8):
    dots((unit["scroll2"] + 2 * n) * 64, 16, 16, lambda x, y: 15 if (x + y + n) % 8 < 2 else (x ^ y ^ n) & 7 | n & 8)
    dots((unit["scroll3"] + 8 * n) * 64, 32, 32, lambda x, y: min(14, int(math.hypot(x - 15.5, y - 15.5)) * (n + 1) // 4 % 15))
for n in range(0x60):
    def ball(x, y):
        if n < 8 or n & 15 < 4 and n < 0x40:
            column, row = n & 3, n >> 4
            r = math.hypot(x + column * 16 - 31.5, y + row * 16 - 31.5)
            return 15 if r > 31 else int(14 - r * 14 / 32)
        return 15
    dots((unit["sprites"] + 2 * n) * 64, 16, 16, ball)
if kind == "stars":
    # The star fields' lower 256 lines like the upper: MAME has no more than those (docs/OPEN-QUESTIONS.md)
    gfx[0x208000:0x210000] = gfx[0x200000:0x208000]
if kind == "cps2":
    # Each 2 MiB as the ROMs have it: its halves' 8-byte units in turn
    for at in range(0, gfx_size, 0x200000):
        half = [memoryview(gfx[at + i:at + i + 0x100000]).cast("Q") for i in (0, 0x100000)]
        both = memoryview(bytearray(0x200000)).cast("Q")
        both[0::2], both[1::2] = half
        gfx[at:at + 0x200000] = both.tobytes()
    region("key", 20, [(0, bytes(range(0x31, 0x45)))])
region("gfx", gfx_size, [(0, gfx)])

if q:
    # Two loops, of 64 samples each: a soft tone, and a bright one. The chip's own ROM is made up too: its volumes for a
    # place from left to right (the echo's side silent), then filters that pass the sound on as it is.
    loop = [int(100 * math.sin(i * math.pi / 32)) & 255 for i in range(64)] + [(i * 3 - 96) & 255 for i in range(64)]
    region("qsound", 0x200000 if kind == "qsound" else 0x400000, [(0x100, bytes(loop))], 0)
    chip = [0] * 0x1000
    for place in range(33):
        chip[0x110 + place] = 0x3FFF * (32 - place) // 32
        chip[0x110 + 196 + place] = 0x3FFF * place // 32
    region("dl-1425", 0x2000, [(0, b"".join(word.to_bytes(2, "little") for word in chip))])
    raise SystemExit

# Two sounds for the MSM6295: a drum, and a falling tone. Oki's ADPCM: a step table's index moves with each 4-bit code
steps = [int(16 * 1.1 ** i) for i in range(49)]
shift = [-1, -1, -1, -1, 2, 4, 6, 8]


def adpcm(samples):
    value, index, codes = 0, 0, []
    for s in samples:
        step = steps[index]
        rest = s - value
        code = 8 if rest < 0 else 0
        rest = abs(rest)
        for bit, part in (4, step), (2, step // 2), (1, step // 4):
            if rest >= part:
                code |= bit
                rest -= part
        change = step // 8 + (step if code & 4 else 0) + (step // 2 if code & 2 else 0) + (step // 4 if code & 1 else 0)
        value = max(-2048, min(2047, value - change if code & 8 else value + change))
        index = max(0, min(48, index + shift[code & 7]))
        codes.append(code)
    return bytes(codes[i] << 4 | codes[i + 1] for i in range(0, len(codes) - 1, 2))


drum = adpcm([1800 * math.exp(-i / 500) * (random.random() * 2 - 1) for i in range(3000)])
tone = adpcm([1500 * math.exp(-i / 1200) * math.sin(i * 0.4 * math.exp(-i / 4000)) for i in range(5000)])
at = 0x400
table = bytes(8)
for sound, start in (drum, at), (tone, at + len(drum)):
    table += start.to_bytes(3, "big") + (start + len(sound) - 1).to_bytes(3, "big") + bytes(2)
region("oki", 0x40000, [(0, table), (at, drum + tone)], 0)
