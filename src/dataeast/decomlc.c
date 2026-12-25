/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco_mlc.cpp and dataeast/deco_mlc_v.cpp (BSD-3-Clause). */

// Data East's boards of 1995 and 1996 whose program is on a board of its own that plugs into the other, which all of them share: a 156, which is an
// encrypted ARM, or an SH-2; a YMZ280B, and a picture made of nothing but sprites. A sprite is a block of up to 16 by 16 tiles at any size, and what is in it
// comes from a list in the RAM or in a ROM. The lines are made one after the other, so the program can move, bend and cut the picture on the way.

#include "decomlc.h"
#include "deco146.h"
#include "decocrypt.h"
#include "../slices.h"
#include "../cpuarm2.h"
#include "../cpush2.h"
#include "../eeprom.h"
#include "../tiles.h"
#include "../ymz280b.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	CRYSTAL = 42000000, TICKS_LINE = 442 * 6, LINES = 274, MAME_LINES = 256, MAME_HERTZ = 58, MICRO = 1000000,
	WIDE = 320, TOP = 8, HEIGHT = 240, BOTTOM = TOP + HEIGHT,
	RAM_LONGS = 0x8000, SHAPE_LONGS = 0x8000, BLOCK_WORDS = 8, LIST_WORDS = 0x3000 / 4, COLORS = 0x800, COLOR_WORDS = 0x2000, ORDERS = 0x20,
	WINDOWS = 8, ROM_SIZE = 0x100000, RAM_AT = 0x100000, SHAPE_ROM_SIZE = 0x80000, SEEN = 0xFFFFFF,  // (of an address, on the board)
};
#define NEVER INT64_MAX

// The registers, by longwords
enum Order {
	SHADES = 1,          // how the colors beyond the tiles' own are meant
	ANSWERED = 4,        // the interrupt is
	RASTER_LINE = 5,     // where the next one comes
	BENDS = 6,           // three times: what moves some blocks down and to the right, and how wide they are
	WAITS = 0x1C, LINE_NOW = 0x1D,
};

struct Machine {
	const char* name;
	uint8_t planes;
	bool apart;          // each plane of a tile has a part of the ROMs for itself
	bool guarded;        // there is a 146
	bool laced;          // the samples' address lines are crossed
	bool mono;           // both sides of the sound chip go to both speakers
	bool sh2;            // the processor is an SH-2
};
static const struct Machine machines[] = {
	{ .name = "mlc_5bpp", .planes = 5, .laced = true, .mono = true },
	{ .name = "mlc_6bpp", .planes = 6, .laced = true },
	{ .name = "stadhr96", .planes = 6, .laced = true, .guarded = true },
	{ .name = "acchi", .planes = 5, .apart = true },
	{ .name = "avengrgs", .planes = 4, .laced = true, .sh2 = true },
};

static struct {
	struct ArcArm2 cpu;
	struct ArcClock clock, ymzClock;
	int64_t raster;                    // when the next interrupt comes, in ticks from the frame's start
	struct Deco146 guard;
	struct Ymz280b ymz;
	union {
		uint32_t longs[RAM_LONGS];
		uint16_t halves[2 * RAM_LONGS]; // (an SH-2's)
	} ram;
	uint32_t shapes[SHAPE_LONGS];      // what is in a block, and lists of tiles
	uint32_t orders[ORDERS];
	uint32_t windows[WINDOWS][4];      // the first and the last line and dot that a block may be seen at
	uint32_t blocks[LIST_WORDS];       // (the upper halves aren't there, and read as ones)
	uint16_t shown[LIST_WORDS];
	uint16_t colors[COLOR_WORDS];
	uint32_t rest;                     // what is left of a tick between frames, on MAME's terms, in 1/2^32
	uint16_t loud;                     // of 256
	uint8_t frames, turns;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[3];
	const uint8_t* shapes;             // the ROM of them
	struct ArcTiles tiles;
	struct Ymz280bRom samples;
	uint32_t length, lines;            // of a frame in ticks, and how many lines it has
	uint64_t remainder;                // a frame's part of a tick, in 1/2^32
	uint32_t ticks;                    // of the present frame
} hw;
static struct ArcSh2 sh2;
static struct Eeprom eeprom;
static struct ArcArm2Bus bus;
static struct ArcStream ymz;
static uint32_t hues[COLORS];
static bool huesOld;                   // the colors have changed since
static int drawn;                      // the picture's next line to draw

// --- The time ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, hw.machine->sh2 ? arcSh2Now() : arcArm2Now());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * MICRO / CRYSTAL);
}

static uint32_t linesGone(void) {      // since the blank began
	return (uint32_t) (nowTicks() * hw.lines / hw.ticks);
}

static void interrupt(bool asks) {
	enum { SH2_LEVEL = 1 };
	board.cpu.irq = asks;
	if (hw.machine->sh2) {
		arcSh2Irq(asks ? SH2_LEVEL : 0);
	}
}

static void rasterPlan(void) {         // the processor has to stop there
	if (hw.machine->sh2) {
		arcSh2Event(board.raster < (int64_t) hw.ticks ? arcCycles(&board.clock, (uint64_t) board.raster) : NEVER);
	} else {
		arcArm2Stop();
	}
}

static void rasterCome(int64_t now) {  // (an SH-2 calls it itself)
	(void) now;
	board.raster = NEVER;
	interrupt(true);
	if (hw.machine->sh2) {
		rasterPlan();
	}
}

static void rasterSet(uint32_t line) {
	board.raster = NEVER;
	if (line < hw.lines) {
		int64_t const now = (int64_t) nowTicks(), at = (int64_t) (((uint64_t) (line + hw.lines - BOTTOM) % hw.lines * hw.ticks + hw.lines - 1) / hw.lines);
		board.raster = at > now ? at : at + hw.ticks;
	}
	rasterPlan();
}

// --- The sound ---

static void ymzTo(uint64_t ticks) {
	uint32_t const from = ymz.count;
	ymz280bTo(&board.ymz, &hw.samples, arcCycles(&board.ymzClock, ticks), &ymz);
	for (uint32_t i = from; i < ymz.count; i++) {
		int32_t const left = ymz.left[i] / 256 * board.loud, right = ymz.right[i] / 256 * board.loud;
		ymz.left[i] = hw.machine->mono ? left + right : left, ymz.right[i] = hw.machine->mono ? left + right : right;
	}
}

// --- The memory ---

static void drawTo(int bottom);

static void changing(void) {           // what makes the picture is about to: from the next line on
	drawTo((int) linesGone() - ((int) hw.lines - BOTTOM) + 1);
}

static uint32_t portRead(unsigned n) {
	enum { EEPROM_BIT = 0x800000 };
	uint32_t const data = *hw.port[n];
	return n ? data : (data & ~(uint32_t) EEPROM_BIT) | (eepromOut(&eeprom, microseconds(nowTicks())) ? EEPROM_BIT : 0);
}

static uint32_t orderRead(unsigned n) {
	switch (n) {
	case 0: case 1: case 0x1F: return 0xFFFFFFFF;
	case WAITS: return board.turns ^= 1, board.turns ? 0 : 0xFFFFFFFF;  // (some of its bits say how far the chips are; the programs wait for either state)
	case LINE_NOW: return (linesGone() + BOTTOM) % hw.lines;
	default: return 0;
	}
}

static void orderWrite(unsigned n, uint32_t data, uint32_t mask) {
	if (n == SHADES || (n >= BENDS && n < BENDS + 9)) {
		changing();
	}
	board.orders[n] = (board.orders[n] & ~mask) | (data & mask);
	if (n == ANSWERED) {
		interrupt(false);
	} else if (n == RASTER_LINE) {
		rasterSet(board.orders[n]);
	}
}

static uint16_t noPort(unsigned n) {
	(void) n;
	return 0xFFFF;
}
static const struct Deco146Look guardLook = { .crossed = true, .wires = DECO146_STRAIGHT, .port = noPort };

enum Area { AT_ORDERS = 0x20, AT_SHAPES = 0x28, AT_COLORS = 0x30, AT_PORTS = 0x40, AT_MORE_PORTS = 0x44, AT_SETTINGS = 0x50, AT_SOUND = 0x60, AT_GUARD = 0x70 };
enum { FIRST_WINDOW = 0x20, FIRST_BLOCK = 0x1000, FIRST_GUARD = 0x3C00 };  // longwords into their areas

static uint32_t longRead(uint32_t address, uint32_t mask) {
	unsigned const at = address >> 2 & 0x3FFF;
	switch (address >> 16) {
	case AT_ORDERS:
		return at < FIRST_WINDOW ? orderRead(at) : at < FIRST_WINDOW + 4 * WINDOWS ? board.windows[(at - FIRST_WINDOW) >> 2][at & 3] :
			at >= FIRST_BLOCK && at < FIRST_BLOCK + LIST_WORDS ? board.blocks[at - FIRST_BLOCK] : 0;
	case AT_SHAPES: case AT_SHAPES + 1: return board.shapes[address >> 2 & (SHAPE_LONGS - 1)];
	case AT_COLORS: return at < COLOR_WORDS ? board.colors[at] : 0;
	case AT_PORTS: return at ? 0 : portRead(0);
	case AT_MORE_PORTS: return at < 2 ? portRead(1 + at) : at == 2 || at == 7 ? 0xFFFFFFFF : 0;
	case AT_SOUND:
		if (at < 2 && mask >> 24) {
			ymzTo(nowTicks());
			return (uint32_t) ymz280bRead(&board.ymz, &hw.samples, at) << 24;
		}
		return 0;
	case AT_GUARD: return hw.machine->guarded && at >= FIRST_GUARD && mask >> 16 ? (uint32_t) deco146Read(&board.guard, &guardLook, (at - FIRST_GUARD) * 2) << 16 : 0;
	default: return 0;
	}
}

static void settingsWrite(uint32_t data, uint32_t mask) {
	enum { DATA = 0x100, CLOCK = 0x200, SELECT = 0x400, QUIETEST = 0xFF, FULL = 256 };
	if (mask & 0xFF00) {
		eepromSet(&eeprom, data & SELECT, data & CLOCK, data & DATA, microseconds(nowTicks()));
	} else if (mask & 0xFF) {
		ymzTo(nowTicks());
		board.loud = (uint16_t) ((QUIETEST - (data & 0xFF)) * FULL / QUIETEST);
	}
}

static void longWrite(uint32_t address, uint32_t data, uint32_t mask) {
	unsigned const at = address >> 2 & 0x3FFF;
	switch (address >> 16) {
	case AT_ORDERS:
		if (at < FIRST_WINDOW) {
			orderWrite(at, data, mask);
		} else if (at < FIRST_WINDOW + 4 * WINDOWS) {
			uint32_t* const window = &board.windows[(at - FIRST_WINDOW) >> 2][at & 3];
			changing();
			*window = (*window & ~mask) | (data & mask);
		} else if (at >= FIRST_BLOCK && at < FIRST_BLOCK + LIST_WORDS) {
			uint32_t* const word = &board.blocks[at - FIRST_BLOCK];
			*word = (*word & ~mask) | (data & mask) | 0xFFFF0000;
		}
		break;
	case AT_SHAPES: case AT_SHAPES + 1: {
		uint32_t* const shape = &board.shapes[address >> 2 & (SHAPE_LONGS - 1)];
		changing();
		*shape = (*shape & ~mask) | (data & mask);
		break;
	}
	case AT_COLORS:
		if (at < COLOR_WORDS) {
			changing();
			board.colors[at] = (uint16_t) ((board.colors[at] & ~mask) | (data & mask)), huesOld = true;
		}
		break;
	case AT_SETTINGS:
		if (!at) {
			settingsWrite(data, mask);
		}
		break;
	case AT_SOUND:
		if (at < 2 && mask >> 24) {
			ymzTo(nowTicks());
			ymz280bWrite(&board.ymz, &hw.samples, at, (uint8_t) (data >> 24));
		}
		break;
	case AT_GUARD:
		if (hw.machine->guarded && at >= FIRST_GUARD && mask >> 16) {
			deco146Write(&board.guard, &guardLook, (at - FIRST_GUARD) * 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		}
		break;
	default: break;
	}
}

static uint32_t sh2Read(uint32_t address, uint32_t mask) {
	return longRead(address & SEEN, mask);
}

static void sh2Write(uint32_t address, uint32_t data, uint32_t mask) {
	longWrite(address & SEEN, data, mask);
}

// --- The picture ---

enum Mark { SHADED = 1, LIT = 2, COVERED = 0x80 };  // of a dot in the line

struct Shape {
	uint32_t tile;                     // its first one, or where the list of them is
	uint32_t bank;                     // the tiles' upper bits, for those of a list
	unsigned wide, high;               // in tiles
	int left, above;                   // where its origin is, in dots
	bool turnsX, turnsY, flickers;
	bool listed, colored, inRom;       // there is a list; its numbers have a color in their upper four bits; it is in the ROM
};

static unsigned romWord(uint32_t at) {
	return hw.shapes[2 * at] | hw.shapes[2 * at + 1] << 8;
}

static struct Shape shapeAt(unsigned index, uint32_t bank) {
	enum { IN_ROM = 0x4000 };
	uint32_t word[4];
	for (unsigned i = 0; i < 4; i++) {
		word[i] = index & IN_ROM ? romWord((index & 0x7FFF) * 4 + i) : board.shapes[(index & 0x1FFF) * 4 + i];
	}
	return (struct Shape) { .tile = (word[2] & 3) << 16 | (word[3] & 0xFFFF), .bank = index & IN_ROM ? bank : (word[2] & 0x3C) << 10,
		.wide = (((word[1] >> 8) - 1) & 15) + 1, .high = (((word[0] >> 8) - 1) & 15) + 1, .left = word[1] & 0xFF, .above = word[0] & 0xFF,
		.turnsX = word[1] >> 12 & 1, .turnsY = word[0] >> 12 & 1, .flickers = word[2] >> 8 & 1,
		.listed = word[2] & 0xC0, .colored = word[2] & 0x80, .inRom = !(index & IN_ROM) && word[2] & 3 };
}

static uint32_t listedTile(const struct Shape* s, uint32_t at, unsigned* color) {
	uint32_t const tile = s->inRom ? romWord(at & (SHAPE_ROM_SIZE / 2 - 1)) : board.shapes[at & (SHAPE_LONGS - 1)] & 0xFFFF;
	*color = s->colored ? tile >> 12 : 0;
	return s->colored ? (tile & 0xFFF) | s->bank : tile | s->bank << 2;
}

struct Strip {                         // one tile's part of a line
	const uint8_t *dots, *upper;       // its dots; and the four bits above them, if there are eight
	unsigned colors;                   // where they begin
	int32_t from, step;                // its left edge, and how wide a dot is, in 1/65536
	bool turned;
	uint8_t shade;                     // of enum Mark
};

static void stripDraw(const struct Strip* s, int left, int right, uint32_t* out, uint8_t* marks) {
	enum { TILE = 16, MEANT = 0xC0 };
	int const wide = (s->step * TILE + (s->from & 0xFFFF)) >> 16, start = s->from >> 16;
	int const step = wide ? (TILE << 16) / wide : 0, end = start + wide > right + 1 ? right + 1 - start : wide;
	bool const onlyShade = s->shade && board.orders[SHADES] & MEANT;
	for (int i = start < left ? left - start : 0; i < end; i++) {
		unsigned const at = (unsigned) ((s->turned ? wide - 1 - i : i) * step) >> 16;
		unsigned const dot = s->upper ? (unsigned) s->upper[at] << 4 | s->dots[at] : s->dots[at];
		if (!dot || marks[start + i] & COVERED) {
			continue;
		}
		marks[start + i] |= s->shade;
		if (!onlyShade) {
			out[start + i] = hues[(s->colors + dot) & (COLORS - 1)], marks[start + i] |= COVERED;
		}
	}
}

static int signedPlace(uint32_t word) {
	return (int) (word & 0x7FF) - (word & 0x400 ? 0x800 : 0);
}

// The part of one block that is in a line. `below` is the block before it, if that has the lower four bits of its dots
static void blockLine(const uint16_t* b, const uint16_t* below, uint32_t* bank, int y, uint32_t* out, uint8_t* marks) {
	enum { BENT = 0x400, TILE = 16, TILE_DOTS = TILE * TILE, USUAL = 0x100, SHAPES = 0x7FFF };
	unsigned const look = b[1], planes = hw.machine->planes, bend = look >> 7 & 3;
	const uint32_t* const window = board.windows[(look >> 9 & 1) | (look >> 7 & 2) | (look >> 9 & 4)];
	if (y < (int) window[0] || y > (int) window[1]) {
		return;
	}
	struct Shape const s = shapeAt(b[0] & SHAPES, *bank);
	if (s.flickers && board.frames & 1) {
		return;
	}
	*bank = s.bank;
	uint32_t const lowerTile = below ? shapeAt(below[0] & SHAPES, 0).tile : 0;
	int x = signedPlace(b[3]), top = signedPlace(b[2]);
	int32_t stepX = b[5] & 0x3FF, stepY = (b[4] & 0x3FF) << 8;  // how large a dot is, in 1/65536
	if (look & BENT && bend) {
		const uint32_t* const o = &board.orders[BENDS + 3 * (bend - 1)];
		top += signedPlace(o[0]), x += signedPlace(o[1]), stepX *= (int32_t) (o[2] & 0x3FF);
	} else {
		stepX *= USUAL;
	}
	if (!stepX || !stepY) {
		return;
	}
	bool const turnedX = (look >> 15 & 1) != s.turnsX, turnedY = (look >> 14 & 1) != s.turnsY;
	int32_t const above = turnedY ? (s.above - 15) - (int) (s.high - 1) * TILE : -s.above, before = turnedX ? (s.left - 15) - (int) (s.wide - 1) * TILE : -s.left;
	int const down = y - ((top * 65536 + above * stepY) >> 16);
	unsigned line = down < 0 ? s.high * TILE : (unsigned) ((down << 16) / stepY);
	if (line >= s.high * TILE) {
		return;
	}
	line = turnedY ? s.high * TILE - 1 - line : line;

	unsigned const colors = below ? below[1] & 0x7F : look & ((COLORS >> planes) - 1);
	int const left = (int) window[2] > 0 ? (int) window[2] : 0, right = (int) window[3] < WIDE ? (int) window[3] : WIDE - 1;
	struct Strip strip = { .step = stepX, .turned = turnedX, .shade = (look & 0xFF) >> (11 - planes) & 3 };
	for (unsigned i = 0; i < s.wide; i++) {
		uint32_t const count = line / TILE * s.wide + (turnedX ? s.wide - 1 - i : i);
		uint32_t tile = s.tile + count, lower = lowerTile + count;
		unsigned more = 0, unused;
		if (s.listed) {
			tile = listedTile(&s, tile, &more);
			lower = below && s.inRom ? listedTile(&s, lower, &unused) : 0;
		}
		const uint8_t* const upper = hw.tiles.dots + (size_t) (tile % hw.tiles.count) * TILE_DOTS + line % TILE * TILE;
		strip.dots = below ? hw.tiles.dots + (size_t) (lower % hw.tiles.count) * TILE_DOTS + line % TILE * TILE : upper;
		strip.upper = below ? upper : NULL;
		strip.colors = (colors + more) << planes;
		strip.from = x * 65536 + (before + (int) i * TILE) * stepX;
		stripDraw(&strip, left, right, out, marks);
	}
}

static void lineDraw(int y, uint32_t* out) {  // the nearest block first
	enum { SHOWN = 0x8000, FLICKERS = 0x2000, HAS_BOTH = 0x1000, HALF = 0xFEFEFE, HALF_WHITE = 0x808080 };
	uint8_t marks[WIDE];
	uint32_t bank = 0;
	memset(marks, 0, sizeof(marks));
	for (unsigned x = 0; x < WIDE; x++) {
		out[x] = hues[0];
	}
	for (unsigned at = 0; at < LIST_WORDS; at += BLOCK_WORDS) {
		const uint16_t *b = &board.shown[at], *below = NULL;
		if (at + BLOCK_WORDS < LIST_WORDS && b[BLOCK_WORDS] & SHOWN && b[BLOCK_WORDS + 1] & HAS_BOTH) {
			below = b, b += BLOCK_WORDS, at += BLOCK_WORDS;
		}
		if (b[0] & SHOWN && !(b[1] & FLICKERS && board.frames & 1)) {
			blockLine(b, below, &bank, y, out, marks);
		}
	}
	for (unsigned x = 0; x < WIDE; x++) {
		unsigned const shade = marks[x] & (SHADED | LIT);
		if (shade == SHADED || shade == LIT) {
			out[x] = (out[x] & HALF) >> 1 | (shade == LIT ? HALF_WHITE : 0);
		}
	}
}

static void drawTo(int bottom) {
	if (arcPictureSkipped) {
		return;
	}
	int const to = bottom < BOTTOM ? bottom : BOTTOM;
	if (to > drawn && huesOld) {
		for (unsigned i = 0; i < COLORS; i++) {
			unsigned const c = board.colors[i], red = c & 31, green = c >> 5 & 31, blue = c >> 10 & 31;
			hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
		}
		huesOld = false;
	}
	for (; drawn < to; drawn++) {
		lineDraw(drawn, arcPicture + (size_t) (drawn - TOP) * WIDE);
	}
}

// --- Loading and running ---

static void clocksSet(void) {
	// The ARM runs at 7 MHz. MAME has it at twice that, for its instructions take too long there, and so do those of cpuarm2
	enum { ARM_HERTZ = CRYSTAL / 6 * 2, SH2_HERTZ = CRYSTAL / 2, SOUND_HERTZ = CRYSTAL / 3 };
	board.clock.hertz = (uint64_t) (hw.machine->sh2 ? SH2_HERTZ : ARM_HERTZ) * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	board.ymzClock.hertz = SOUND_HERTZ, board.ymzClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	enum { FULL = 256 };
	arcArm2Loaded(&board.cpu);
	deco146Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.ymzClock.rest %= CRYSTAL;
	ymz280bLoaded(&board.ymz);
	arcStreamLoaded(&ymz);
	board.raster = board.raster < 0 ? 0 : board.raster;
	board.loud = board.loud < FULL ? board.loud : FULL, board.turns &= 1;
	huesOld = true;
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static void sh2StateLoaded(void) {
	arcSh2Loaded(&sh2);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(const struct Machine* m) {
	enum { SIDE = 16 };
	const struct ArcMemory* const from = arcMemory("gfx1");
	if (!from) {
		return false;
	}
	unsigned const parts = m->apart ? m->planes : (m->planes + 1u) / 2, row = m->apart ? SIDE : 2 * SIDE;
	uint32_t const part = (uint32_t) (from->size / parts) * 8;
	struct ArcLayout l = { .width = SIDE, .height = SIDE, .planes = m->planes, .step = row * SIDE, .count = part / (row * SIDE) };
	for (unsigned i = 0; i < m->planes; i++) {   // from the highest down
		unsigned const plane = m->planes - 1u - i;
		l.plane[i] = m->apart ? i * part : plane / 2 * part + plane % 2 * SIDE;
	}
	for (unsigned i = 0; i < SIDE; i++) {
		l.x[i] = SIDE - 1 - i, l.y[i] = i * row;
	}
	return arcTilesLoad(&hw.tiles, from, &l);
}

// (Its shapes are longwords here, whose halves would lie the wrong way round for it. So they go through the functions, as the chips do.)
static void sh2Load(struct ArcMemory* program) {
	static const struct ArcSh2Bus sh2Bus = { sh2Read, sh2Write, rasterCome, true };
	arcSh2Load(&sh2Bus);
	arcSh2Map(0, program->data, ROM_SIZE, ARC_SH2_ROM);
	arcSh2Map(RAM_AT, board.ram.halves, sizeof(board.ram), ARC_SH2_RAM);
	arcSh2Start();
}

// What MAME sees of the longwords of an SH-2 has their upper halves first.
static struct {
	uint32_t shapes[0x2000], windows[sizeof(board.windows) / 4], blocks[LIST_WORDS];
} turned;

static void turn(uint32_t* to, const uint32_t* from, size_t size) {
	for (size_t i = 0; i < size / sizeof(*to); i++) {
		to[i] = from[i] << 16 | from[i] >> 16;
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const samples = arcMemory("ymz");
	const struct ArcMemory* const shapes = arcMemory("gfx2");
	if (!m || !program || program->size < ROM_SIZE || !samples || !shapes || shapes->size < SHAPE_ROM_SIZE || !tilesLoad(m)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (m->sh2) {
		arcWordsToHost(program->data, program->size);
	} else {
		deco156Decrypt(program);
	}
	if (m->laced) {
		decoSamplesUnlace(samples);
	}
	hw.shapes = shapes->data;
	hw.samples = (struct Ymz280bRom) { samples->data, (uint32_t) samples->size, NULL };
	static const char* const ports[3] = { "INPUTS", "INPUTS2", "INPUTS3" };
	for (unsigned i = 0; i < 3; i++) {
		hw.port[i] = arcPort(ports[i]);
	}

	if (m->sh2) {
		sh2Load(program);
	} else {
		memset(&bus, 0, sizeof(bus));
		bus.readOther = longRead, bus.writeOther = longWrite;
		arcArm2Map(&bus, 0, ROM_SIZE - 1, program->data, NULL);
		arcArm2Map(&bus, RAM_AT, RAM_AT + sizeof(board.ram) - 1, board.ram.longs, board.ram.longs);
		arcArm2Map(&bus, 0x280000, 0x29FFFF, board.shapes, NULL);
	}

	hw.lines = LINES, hw.length = LINES * TICKS_LINE;
	if (arcMameLike) {
		hw.lines = MAME_LINES, hw.length = CRYSTAL / MAME_HERTZ, hw.remainder = partOfTick((double) CRYSTAL / MAME_HERTZ);
	}
	arcOutput.width = WIDE, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = arcMameLike ? MAME_HERTZ : (double) CRYSTAL / hw.length;
	arcOutput.soundRate = (double) CRYSTAL / 3 / YMZ280B_SAMPLE;

	arcWork = (struct ArcWork) { (uint8_t*) &board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) &board.ram, 0x8000, 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (m->sh2 ? turned.shapes : board.shapes), sizeof(turned.shapes), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (m->sh2 ? turned.windows : board.windows[0]), sizeof(board.windows), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (m->sh2 ? turned.blocks : board.blocks), sizeof(board.blocks), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (m->sh2) {
		arcStatePart(&sh2, sizeof(sh2), sh2StateLoaded);
	}
	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first) {
		memcpy(eeprom.data, first->data, first->size < sizeof(eeprom.data) ? first->size : sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), eepromStateLoaded);
	arcStreamSet(&ymz, 1.0, 1.0, YMZ280B_GAIN);
	arcStreamPart(&ymz);
	return true;
}

static void power(void) {
	enum { FULL = 256 };
	memset(&board, 0, sizeof(board));
	clocksSet();
	deco146Power(&board.guard);
	ymz280bPower(&board.ymz);
	for (unsigned i = 0; i < LIST_WORDS; i++) {
		board.blocks[i] = 0xFFFF0000;
	}
	if (hw.machine->sh2) {
		arcSh2Power(&sh2);
	} else {
		arcArm2Power(&board.cpu);
	}
	eepromPower(&eeprom, true);
	board.raster = NEVER, board.loud = FULL;
	huesOld = true;
}

static void armRun(void) {             // it stops where the program chooses another line for the interrupt
	int64_t const end = arcCycles(&board.clock, hw.ticks);
	while (board.cpu.clock < end) {
		bool const here = board.raster < (int64_t) hw.ticks;
		int64_t const until = here ? arcCycles(&board.clock, (uint64_t) board.raster) : end;
		arcArm2Run(&board.cpu, &bus, until);
		if (here && board.cpu.clock >= until && board.raster < (int64_t) hw.ticks && arcCycles(&board.clock, (uint64_t) board.raster) <= board.cpu.clock) {
			rasterCome(board.cpu.clock);
		}
	}
}

static void frame(void) {
	uint64_t const rest = board.rest + hw.remainder;
	clocksSet();
	hw.ticks = hw.length + (uint32_t) (rest >> 32), board.rest = (uint32_t) rest;
	drawn = TOP;
	for (unsigned i = 0; i < LIST_WORDS; i++) {
		board.shown[i] = (uint16_t) board.blocks[i];
	}
	if (hw.machine->sh2) {
		rasterPlan();
		arcSh2Run(&sh2, arcCycles(&board.clock, hw.ticks));
	} else {
		armRun();
	}
	drawTo(BOTTOM);
	board.frames++;
	board.raster -= board.raster == NEVER ? 0 : (int64_t) hw.ticks;

	static int32_t sums[2 * ARC_SOUND_MAX];
	ymzTo(hw.ticks);
	ymz280bFrame(&board.ymz, arcClockFrame(&board.ymzClock, hw.ticks));
	unsigned const n = ymz.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&ymz, sums, n);
	arcSoundFinish(sums, n);
	eepromFrame(&eeprom, microseconds(hw.ticks));
	int64_t const cycles = arcClockFrame(&board.clock, hw.ticks);
	if (hw.machine->sh2) {
		arcSh2Frame(&sh2, cycles);
		if (arcMameLike) {
			turn(turned.shapes, board.shapes, sizeof(turned.shapes));
			turn(turned.windows, board.windows[0], sizeof(turned.windows));
			turn(turned.blocks, board.blocks, sizeof(turned.blocks));
		}
	} else {
		arcArm2Frame(&board.cpu, cycles);
	}
}

static void mode(void) {
	if (hw.machine && hw.machine->sh2) {
		arcSh2Mode();
	}
}

const struct ArcBoard decomlcBoard = { "Data East's boards of 1995 and 1996 with a cassette", load, unload, power, frame, mode };
