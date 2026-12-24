# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""Where a set parts from MAME, in words: both sides' pictures and memories, frame by frame (realsets.py uses it).
The report has addresses and register values, and no pictures and nothing of the game's ROMs.
KIT_SHOW=812,1200 adds these frames to those whose words it prints, KIT_SHIFT=0 lays the two beside each other without looking for a frame of lag."""
import array, json, os, threading, zlib

BOARD = os.environ.get("KIT_BOARD", "")
HERE = os.path.dirname(os.path.abspath(__file__))
# What tools/places.py says of the boards of kit/watch; the older ones are below
LISTED = json.load(open(HERE + "/parts.json")).get(BOARD) if os.path.exists(HERE + "/parts.json") else None
# How large a board's pictures are, for arcrun and MAME's script too: those of another size are cut or filled up to it
SIZES = {"": "384x224", "cps1": "384x224", "cps2": "384x224", "cps3": "384x224", "s24": "496x384", "s32": "416x224", "s32m": "416x224"}
os.environ.setdefault("KIT_SIZE", LISTED["size"] if LISTED else SIZES.get(BOARD, "320x224"))
WIDTH, HEIGHT = [int(n) for n in os.environ["KIT_SIZE"].split("x")]
SIZE = WIDTH * HEIGHT * 4
PARTS = [("work RAM", 0xFF0000, 0x10000), ("graphics RAM", 0x900000, 0x30000), ("CPS-A", 0x800100, 0x40), ("CPS-B", 0x800140, 0x40)]
SEGA = BOARD.startswith(("s16", "outrun", "hangon", "harrier", "xboard", "yboard", "s24", "s32", "f2", "taito", "rastan", "arkanoid"))
if SEGA:
    PARTS = [("work RAM", 0xFFC000, 0x4000), ("tile RAM", 0x400000, 0x10000), ("text RAM", 0x410000, 0x1000), ("colors", 0x840000, 0x1000), ("sprites", 0x440000, 0x800)]
if BOARD == "s16a":
    PARTS[:2] = [("work RAM", 0xC70000, 0x4000), ("tile RAM", 0x400000, 0x8000)]
if BOARD == "s16c":  # (System 16B's with more work RAM)
    PARTS[0] = ("work RAM", 0xFC0000, 0x40000)
if BOARD == "hangon":
    PARTS = [("work RAM", 0x20C000, 0x4000), ("tile RAM", 0x400000, 0x4000), ("text RAM", 0x410000, 0x1000), ("colors", 0xA00000, 0x1000), ("sprites", 0x600000, 0x800), ("road RAM", 0xC68000, 0x1000)]
if BOARD == "harrier":
    PARTS = [("work RAM", 0x40000, 0x4000), ("tile RAM", 0x100000, 0x8000), ("text RAM", 0x108000, 0x1000), ("colors", 0x110000, 0x1000), ("sprites", 0x130000, 0x1000), ("road RAM", 0xC68000, 0x1000)]
if BOARD == "s24":
    PARTS = [("first RAM", 0x080000, 0x40000), ("second RAM", 0xF00000, 0x40000), ("tile RAM", 0x200000, 0x10000), ("colors", 0x400000, 0x4000), ("sprites", 0x600000, 0x40000)]
if BOARD.startswith("s32"):  # (s32m: Multi 32, with more work RAM)
    PARTS = [("work RAM", 0x200000, 0x20000 if BOARD == "s32m" else 0x10000), ("video RAM", 0x300000, 0x20000), ("sprites", 0x400000, 0x20000), ("colors", 0x600000, 0x8000)]
if BOARD == "yboard":
    PARTS = [("shared RAM", 0xC0000, 0x10000), ("sprites", 0x180000, 0x10000), ("turning RAM", 0x198000, 0x800), ("colors", 0x190000, 0x4000), ("front sprites", 0x188000, 0x1000)]
if BOARD == "xboard":
    PARTS = [("work RAM", 0x80000, 0x8000), ("tile RAM", 0xC0000, 0x10000), ("text RAM", 0xD0000, 0x1000), ("colors", 0x120000, 0x4000), ("sprites", 0x100000, 0x1000)]
if BOARD == "outrun":
    PARTS = [("work RAM", 0x500000, 0x8000), ("tile RAM", 0x300000, 0x10000), ("text RAM", 0x400000, 0x1000), ("colors", 0x200000, 0x2000), ("sprites", 0x100000, 0x1000), ("road RAM", 0x80000, 0x1000), ("drawn sprites", 0, 0x1000)]
if BOARD == "f2":
    PARTS = [("work RAM", 0, 0x10000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x2000), ("sprites", 0, 0x10000)]
if BOARD == "taitob":
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x2000), ("sprites and scroll", 0, 0x4000)]
if BOARD == "taitoz":
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x2000), ("sprites", 0, 0x1000), ("road RAM", 0, 0x2000)]
if BOARD == "taitox":
    PARTS = [("work RAM", 0, 0x4000), ("sprites", 0, 0x4000), ("colors", 0, 0x1000)]
if BOARD == "taitol":  # (its sprites are in the tiles' RAM, from B000)
    PARTS = [("work RAM", 0, 0x2000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x200)]
if BOARD == "taitop0":
    PARTS = [("shared RAM", 0, 0x1000), ("sprites", 0, 0x300), ("sprite codes", 0, 0x2000), ("colors", 0, 0x400)]
if BOARD == "taitobub":  # (its objects are the end of the tile RAM)
    PARTS = [("shared RAM", 0, 0x1800), ("tile RAM", 0, 0x2000), ("colors", 0, 0x200)]
if BOARD == "arkanoid":  # (the map, then the sprites, then RAM)
    PARTS = [("work RAM", 0, 0x800), ("video RAM", 0, 0x1000)]
if BOARD == "taitotones":
    PARTS = [("work RAM", 0, 0x2000), ("tile RAM", 0, 0x1000), ("sprites", 0, 0xC0), ("colors", 0, 0x400)]
if BOARD == "taitokage":
    PARTS = [("work RAM", 0, 0x800), ("video RAM", 0, 0xC00), ("colors", 0, 0x800), ("sprites", 0, 0x80)]
if BOARD == "taitobuggy":
    PARTS = [("work RAM", 0, 0x1000), ("characters", 0, 0x2000), ("video RAM", 0, 0x800), ("sprites", 0, 0x80), ("colors", 0, 0x80), ("scroll", 0, 0x120), ("sprite pieces", 0, 0x2000)]
if BOARD == "taitolove":
    PARTS = [("work RAM", 0, 0x800), ("video RAM", 0, 0x800), ("sprites and scroll", 0, 0x100), ("dots", 0, 0x8000)]
if BOARD == "taitogolf":
    PARTS = [("work RAM", 0, 0x1000), ("shared RAM", 0, 0x400), ("colors", 0, 0x800), ("sprite lists", 0, 0x800), ("sprites", 0, 0xC0)]
if BOARD == "taitoinv":
    PARTS = [("RAM they share", 0, 0x780), ("object codes", 0, 0x80), ("other shared RAM", 0, 0x780), ("object places", 0, 0x80),
             ("other RAM they share", 0, 0x780), ("object shapes", 0, 0x80), ("front", 0, 0x800), ("back", 0, 0x800)]
if BOARD == "taitoking":
    PARTS = [("work RAM", 0, 0x400), ("field", 0, 0x800)]
if BOARD == "taitopit":
    PARTS = [("work RAM", 0, 0x800), ("front", 0, 0x800), ("back", 0, 0x1000), ("sprites", 0, 0x100)]
if BOARD == "taitobill":
    PARTS = [("objects", 0, 0x100), ("other RAM", 0, 0x700), ("map", 0, 0x800), ("other RAM behind it", 0, 0x1000), ("colors", 0, 0x200)]
if BOARD == "taitoarea":
    PARTS = [("objects", 0, 0x100), ("other RAM", 0, 0x700), ("map", 0, 0x800), ("other RAM behind it", 0, 0x1000), ("first painted picture", 0, 0x7000), ("second painted picture", 0, 0x7000), ("colors", 0, 0x100)]
if BOARD == "taitojoe":
    PARTS = [("work RAM", 0, 0x4000), ("high map", 0, 0x2000), ("low map", 0, 0x2000), ("higher middle map", 0, 0x1000), ("lower middle map", 0, 0x1000),
             ("rear map", 0, 0x1000), ("front map", 0, 0x1000), ("colors", 0, 0x1000)]
if BOARD == "taitoball":
    PARTS = [("work RAM", 0, 0x800), ("characters", 0, 0x800), ("objects", 0, 0x800)]
if BOARD == "taitoglad":
    PARTS = [("work RAM", 0, 0x800), ("sprites", 0, 0xC00), ("colors", 0, 0x800), ("map", 0, 0x800), ("map's colors", 0, 0x800), ("text", 0, 0x800)]
if BOARD == "taitohall":
    PARTS = [("orders", 0, 0x1000), ("other RAM", 0, 0xF00), ("registers", 0, 0xC0), ("colors", 0, 0x20)]
if BOARD == "taitochak":
    PARTS = [("work RAM", 0, 0x800), ("dots", 0, 0x8000), ("text", 0, 0x400), ("colors and objects", 0, 0x100)]
if BOARD == "taitosam":
    PARTS = [("work RAM", 0, 0x1000), ("characters", 0, 0x800), ("map", 0, 0x800), ("objects", 0, 0x400)]
if BOARD == "taitoroll":
    PARTS = [("work RAM", 0, 0x1000), ("text", 0, 0x400), ("columns and objects", 0, 0x180)]
if BOARD == "taitojog":
    PARTS = [("work RAM", 0, 0x800), ("text", 0, 0x400), ("dots", 0, 0x6000), ("columns and objects", 0, 0x100)]
if BOARD == "taitorider":
    PARTS = [("work RAM", 0, 0x800), ("front", 0, 0x800), ("back", 0, 0x400), ("objects", 0, 0xC0)]
if BOARD == "taitomiss":
    PARTS = [("shared RAM", 0, 0x1800), ("tile RAM", 0, 0x2000), ("colors", 0, 0x200), ("the pictures' colors", 0, 0x200)]
if BOARD == "taitofence":
    PARTS = [("work RAM", 0, 0x1000), ("map", 0, 0x800), ("objects", 0, 0x800), ("object looks", 0, 0x80)]
if BOARD == "taitoqix":
    PARTS = [("other shared RAM", 0, 0x400), ("other RAM of the first", 0, 0x400), ("other battery RAM", 0, 0x400), ("colors", 0, 0x400), ("picture", 0, 0x10000)]
if BOARD == "taitofour":
    PARTS = [("RAM of the first two", 0, 0x800), ("RAM of the first and third", 0, 0x1000), ("the second's picture", 0, 0x2000), ("the first's picture", 0, 0x2000)]
if BOARD == "taitokiki":
    PARTS = [("RAM", 0, 0x2800), ("the guard's RAM", 0, 0x800), ("the third's RAM", 0, 0x800)]
if BOARD == "taitolsa":
    PARTS = [("work RAM", 0, 0x2000), ("video RAM", 0, 0x2000), ("columns", 0, 0x400), ("sprites", 0, 0x400)]
if BOARD == "taitosj":
    PARTS = [("work RAM", 0, 0x800), ("video RAM", 0, 0x1000), ("heights and sprites", 0, 0x200), ("colors", 0, 0x80), ("characters", 0, 0x3000), ("lines", 0, 0x800)]
if BOARD == "taitof3":
    PARTS = [("work RAM", 0x400000, 0x20000), ("backgrounds", 0x610000, 0x10000), ("colors", 0x440000, 0x8000), ("sprites", 0x600000, 0x10000), ("line RAM", 0x620000, 0x20000)]
if BOARD == "taitosz":
    PARTS = [("work RAM", 0, 0x20000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x10000), ("sprites", 0, 0x4000), ("second tile RAM", 0, 0x10000)]
if BOARD == "taitopiv":
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x2000), ("sprites", 0, 0xE000), ("road RAM", 0, 0x18000)]
if BOARD == "taitoh":
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x20000), ("colors", 0, 0x800), ("sprites", 0, 0x800)]
if BOARD == "taitoold":  # (the first with three screens)
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x1000), ("sprites", 0, 0xF00)]
if BOARD == "taitowide":
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x2000), ("sprites", 0, 0x1000)]
if BOARD == "rastan":
    PARTS = [("work RAM", 0, 0x4000), ("tile RAM", 0, 0x10000), ("colors", 0, 0x1000), ("sprites", 0, 0x800)]
if BOARD == "s16lock":
    PARTS = [("work RAM", 0xFF0000, 0x10000), ("tile RAM", 0x400000, 0x10000), ("text RAM", 0x410000, 0x1000), ("colors", 0x840000, 0x2000), ("sprites", 0x440000, 0x800)]
if LISTED:
    PARTS, SEGA = [(name, 0, size) for name, size in LISTED["parts"]], True
MEMORY = sum(size for _, _, size in PARTS)
SPRITES = sum(size for _, _, size in PARTS[:next((i for i, p in enumerate(PARTS) if p[0] == "sprites"), 0)])
PAGE = 0x400
SHIFTS = sorted(range(-20, 21) if SEGA else range(-4, 5), key=abs)


class Stream(threading.Thread):
    """A pipe's blocks, with a CRC for every page of each. Few pages change from one block to the next, and both sides'
    are mostly the same, so that a page is packed and kept only once (every block whole took gigabytes)"""

    def __init__(self, path, size, page=0, clear=False, kept=None):
        super().__init__(daemon=True)
        self.path, self.size, self.page, self.clear, self.crcs, self.packed = path, size, page or size, clear, [], []
        self.kept = {} if kept is None else kept
        os.mkfifo(path)
        self.start()

    def run(self):
        with open(self.path, "rb") as f:
            while len(block := f.read(self.size)) == self.size:
                if self.clear:
                    block = bytearray(block)
                    block[3::4] = bytes(self.size // 4)
                elif BOARD in ("s16", "s16c", "outrun"):
                    # What the sprite chip writes back, where each has got to: MAME starts it over with every part of a picture it draws
                    block, at = bytearray(block), SPRITES
                    block[at + 14:at + 0x800:16] = block[at + 15:at + 0x800:16] = bytes(0x80)
                    block[at + 10:at + 0x800:16] = bytes(b & 3 for b in block[at + 10:at + 0x800:16])
                block = memoryview(bytes(block))
                crcs = array.array("I", (zlib.crc32(block[at:at + self.page]) for at in range(0, self.size, self.page)))
                before, packed = (self.crcs[-1], self.packed[-1]) if self.crcs else (None, [None] * len(crcs))
                packed = list(packed)
                for p, c in enumerate(crcs):
                    if before is None or before[p] != c:
                        page = block[p * self.page:(p + 1) * self.page]
                        key = c, zlib.adler32(page), len(page)
                        if key not in self.kept:
                            self.kept[key] = zlib.compress(page, 1)
                        packed[p] = self.kept[key]
                self.crcs.append(crcs)
                self.packed.append(packed)

    def close(self):
        try:  # (when nobody opened it, this end of the pipe still waits)
            os.close(os.open(self.path, os.O_WRONLY | os.O_NONBLOCK))
        except OSError:
            pass
        self.join(60)

    def __getitem__(self, i):
        return b"".join(zlib.decompress(p) for p in self.packed[i])


def runs(frames):
    """1, 2, 3, 7 as 1-3, 7"""
    out = []
    for f in frames:
        if out and out[-1][1] == f - 1:
            out[-1][1] = f
        else:
            out.append([f, f])
    text = ", ".join("%d" % a if a == b else "%d-%d" % (a, b) for a, b in out[:12])
    return text + (" and %d more spans" % (len(out) - 12) if len(out) > 12 else "")


def words(a, b, start, size, most):
    """The words of two blocks that differ, as address:ours/MAME's"""
    at = [i for i in range(start, start + size, 2) if a[i:i + 2] != b[i:i + 2]]
    return at, " ".join("+%x:%s/%s" % (i - start, a[i:i + 2].hex(), b[i:i + 2].hex()) for i in at[:most])


def sprites(memory, start, registers, fixed):
    """How many entries and 16x16 blocks a frame's sprite list has, and how many entries use the color table"""
    word = lambda at: int.from_bytes(memory[start + at % 0x30000:start + at % 0x30000 + 2], "big")
    base = 0x9100 if fixed else int.from_bytes(memory[registers:registers + 2], "big")
    at, entries, blocks, table = (base & 0xFFC0) * 256 - 0x900000, 0, 0, 0
    while entries < 256 and word(at + entries * 8 + 6) < 0xFF00:
        attribute = word(at + entries * 8 + 6)
        entries, blocks, table = entries + 1, blocks + ((attribute >> 8 & 15) + 1) * ((attribute >> 12) + 1), table + (attribute >> 7 & 1)
    return "%d sprites of %d blocks, %d with the color table" % (entries, blocks, table)


def places(a, b):
    """Where two pictures differ, and whether one is the other moved"""
    dots = [k // 4 for k in range(0, SIZE, 4) if a[k:k + 3] != b[k:k + 3]]
    if not dots:
        return "the same"
    across, down = [d % WIDTH for d in dots], [d // WIDTH for d in dots]
    text = "%d dots, %d-%d across and %d-%d down" % (len(dots), min(across), max(across), min(down), max(down))
    row = WIDTH * 4
    for y in range(-3, 4):
        for x in range(-3, 4):
            if (x or y) and all(a[(d + y) * row + (32 + x) * 4:(d + y) * row + (32 + x) * 4 + 1024] == b[d * row + 128:d * row + 128 + 1024] for d in range(8, HEIGHT - 8, 9)):
                return text + "; the same moved by %d, %d" % (x, y)
    return text


def drift(ours, theirs):
    """How far apart in time the two are, wherever that changes: what comes new into ours at a frame, and by how much sooner or later into MAME's"""
    first, seen, out, last = {}, set(), [], None
    for i, crcs in enumerate(theirs.crcs):
        for page in enumerate(crcs):
            first.setdefault(page, i)
    for i, crcs in enumerate(ours.crcs):
        new = {page for page in enumerate(crcs)} - seen
        seen |= new
        by = sorted(first[page] - i for page in new if page in first)
        if by and by[len(by) // 2] != last:
            last = by[len(by) // 2]
            out.append("%d%+d" % (i + 1, last))
    return " ".join(out[:50])


def compare(pictures, memories, shots=None, restarts=()):
    """pictures and memories are (ours, MAME's) streams; shots gets some that differ, with their numbers; restarts: the frames at which MAME began anew, and by how many it is late"""
    ours, theirs = memories
    n = min(len(ours.crcs), len(theirs.crcs))
    shifts = SHIFTS + [frame + s for frame in restarts for s in range(-6, 7)]
    room = max(abs(s) for s in shifts) + 4
    if n < 2 * room + 40:
        return ["only %d frames came" % n]
    good = lambda s: sum(sum(x == y for x, y in zip(ours.crcs[i], theirs.crcs[i + s])) for i in range(room, n - room, 7))
    shift = int(os.environ["KIT_SHIFT"]) if "KIT_SHIFT" in os.environ else max(shifts, key=good)  # (0 to see what parts first)
    span = range(max(0, -shift), n - max(0, shift))
    pages, starts = [], {}
    for name, _, size in PARTS:
        starts[name] = sum(s for _, _, s in PARTS[:len(starts)])
    differs = {name: [] for name in starts}
    for i in span:
        x, y = ours.crcs[i], theirs.crcs[i + shift]
        bad = [p for p in range(len(x)) if x[p] != y[p]]
        for name, _, size in PARTS:
            first, last = starts[name] // PAGE, (starts[name] + size - 1) // PAGE
            if any(first <= p <= last for p in bad):
                if size >= PAGE:
                    differs[name].append(i)
                else:  # (the two chips' registers share the last page)
                    a, b = ours[i], theirs[i + shift]
                    if a[starts[name]:starts[name] + size] != b[starts[name]:starts[name] + size]:
                        differs[name].append(i)
    # (The pictures are as far apart as the memories, or a frame more or less where MAME draws them at the blank's end.)
    pairs = lambda s: [i for i in range(len(pictures[0].crcs)) if 0 <= i + s < len(pictures[1].crcs)]
    alike = lambda s: [i for i in pairs(s) if pictures[0].crcs[i] == pictures[1].crcs[i + s]]
    moved = max((shift, shift - 1, shift + 1), key=lambda s: len(alike(s)))
    both, same = pairs(moved), alike(moved)
    out = ["%d frames compared, MAME's memory %d later%s; %d pictures are the same" % (len(span), shift, "" if moved == shift else " and its pictures %d" % moved, len(same))]
    out.append("what is new in ours, and how much later it is in MAME's: " + drift(ours, theirs))
    for name, address, size in PARTS:
        if not differs[name]:
            out.append("%s: always the same" % name)
            continue
        out.append("%s at %06x: differs in %d frames: %s" % (name, address, len(differs[name]), runs([i + 1 for i in differs[name]])))
        shown = {differs[name][0], next((i for i in differs[name] if i + 3 in differs[name] and i + 9 in differs[name]), differs[name][-1]), differs[name][len(differs[name]) // 2]}
        shown |= {int(f) - 1 for f in os.environ.get("KIT_SHOW", "").split(",") if f and int(f) - 1 in differs[name]}
        for i in sorted(shown):
            at, text = words(ours[i], theirs[i + shift], starts[name], size, 24)
            out.append("  frame %d, %d words: %s" % (i + 1, len(at), text))
    if SEGA:
        # (What isn't drawn: the first part if it is called RAM, and those called other)
        sources = set().union(*(differs[name] for k, name in enumerate(starts) if not name.startswith("other ") and (k or "RAM" not in name)))
        drawn = [i for i in both if 3 < i and i not in set(same) and not sources & {i, i - 1, i - 2}]
        out.append("pictures that differ though their memories don't: %d%s" % (len(drawn), ": " + runs([i + 1 for i in drawn]) if drawn else ""))
        for i in sorted({drawn[0], drawn[len(drawn) // 4], drawn[len(drawn) // 2]}) if drawn else []:
            a, b = pictures[0][i], pictures[1][i + moved]
            out.append("  frame %d: %s" % (i + 1, places(a, b)))
            if shots is not None:
                shots.append((i + 1, a, b))
        return out
    # Pictures that differ though all that they are drawn from was the same in that frame and the two before
    known, seen = set(same), set(both)
    sources = set(differs["graphics RAM"]) | set(differs["CPS-A"]) | set(differs["CPS-B"])
    drawn = [i for i in span if 3 < i and i in seen and i not in known and not sources & {i, i - 1, i - 2, i - 3}]
    out.append("pictures that differ though their registers and graphics RAM don't: %d%s" % (len(drawn), ": " + runs([i + 1 for i in drawn]) if drawn else ""))
    for i in [drawn[0], drawn[len(drawn) // 2]] if drawn else []:
        a, b = pictures[0][i], pictures[1][i + moved]
        dots = [k // 4 for k in range(0, SIZE, 4) if a[k:k + 3] != b[k:k + 3]]
        across, down = [d % WIDTH for d in dots], [d // WIDTH for d in dots]
        out.append("  frame %d: %d dots, %d-%d across and %d-%d down" % (i + 1, len(dots), min(across), max(across), min(down), max(down)))
        if shots is not None:
            shots.append((i + 1, a, b))
        for back in 1, 2:
            m = ours[i - back]
            out.append("    registers %d before: A %s B %s" % (back, m[starts["CPS-A"]:starts["CPS-A"] + 0x24].hex(), m[starts["CPS-B"]:].hex()))
            out.append("    the list at its register: %s; at 9100: %s" % tuple(sprites(m, starts["graphics RAM"], starts["CPS-A"], fixed) for fixed in (0, 1)))
    return out
