/* Copyright (c) Bryan McPhail, David Haywood, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/ddragon3.cpp, technos/ddragon3_v.cpp and technos/wwfsstar.cpp (BSD-3-Clause). */

// Technos' boards of 1989 to 1991 with a 68000, and a Z80 with a YM2151 and an MSM6295 for the sound: two maps of tiles of 16 by 16 dots whose order a
// register chooses, letters on some, and sprites that are chains of tiles.

#include "ddragon3.h"

#include <stdio.h>
#include <string.h>

#include "../slices.h"
#include "../tiles.h"
#include "decosound.h"

enum {
	LINES = 272, TOP = 8, HEIGHT = 240, BOTTOM = TOP + HEIGHT, MOST_WIDTH = 320, CANVAS_HEIGHT = 256, BAND = 16,
	WORK = 0x4000, FRONT_SIZE = 0x1000, BACK_SIZE = 0x1000, LETTERS_SIZE = 0x2000, SPRITES_SIZE = 0x2000, COLORS = 0x2000, PENS = 16, PALETTES = 16,
	YM_HERTZ = 3579545, OKI_HERTZ = 1056000,
};
enum Port { IN_0, IN_1, IN_2, IN_3, IN_4, PORTS };
enum Tiles { FRONT, BEHIND, OBJECTS, LETTERS, TILE_SETS, NOTHING = TILE_SETS };
enum Register {                    // what a board's I/O addresses are, on any of them
	NONE, ORDER, LATCH, BLANK_SEEN, RASTER_SEEN, COPY, FLIP, SCROLL, IN = 0x10,  // SCROLL: the word at that place among the scrolls
};
struct Machine {
	const char* name;
	uint32_t crystal, hertz;
	uint16_t dotsLine, width;      // a line in dots, each of four ticks of that crystal; what is seen of it
	const char* ports[PORTS];
	enum Register (*place)(uint32_t address, bool write);
	uint32_t front, behind, letters, sprites, colors;  // where they are; 0 for none
	uint32_t spritesSize;
	bool copies;                   // the sprites are copied as the blank begins
	bool fifteen;                  // a color has 15 bits, not 12
	uint8_t blankLevel, rasterLevel, blankLine;
	uint16_t base[TILE_SETS];      // the first color of each
	void (*order)(uint8_t* three);  // the parts of the picture from behind, but for the letters, which are in front of all
	const struct DecoSound* sound;
	int8_t shift[4];               // a copy's picture: how far its sprites, its front map, and the other (in both orders) are away
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[WORK / 2], front[FRONT_SIZE / 2], behind[BACK_SIZE / 2], letters[LETTERS_SIZE / 2], sprites[SPRITES_SIZE / 2], shown[SPRITES_SIZE / 2];
	uint16_t colors[COLORS], scroll[8];
	uint16_t order;
	uint8_t blankAsks, rasterAsks, turned, late;
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[TILE_SETS];
	unsigned drawn;                // up to this line of the picture
	unsigned line;                 // the one that is shown
} hw;
static struct Arc68kBus bus;
static uint16_t dots[MOST_WIDTH * CANVAS_HEIGHT], pens[2][TILE_SETS][PALETTES][PENS];  // in the second half nothing shows through
static struct ArcCanvas canvas = { .dots = dots, .height = CANVAS_HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static bool whole;                                   // what is drawn now is behind all the others

static struct ArcCell frontCell(unsigned column, unsigned row) {
	const uint16_t* const at = board.front + (row * 32 + column) * 2;
	return (struct ArcCell) { .tile = at[1] & 0x1FFF, .pens = pens[whole][FRONT][at[0] & 15], .flipX = at[0] & 0x40, .flipY = at[0] & 0x80 };
}

static struct ArcCell behindCell(unsigned column, unsigned row) {
	enum { BANK = 6 };
	uint16_t const at = board.behind[row * 32 + column];
	return (struct ArcCell) { .tile = (at & 0xFFF) | (board.scroll[BANK] & 1u) << 12, .pens = pens[whole][BEHIND][at >> 12] };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	const uint16_t* const at = board.letters + (row * 64 + column) * 2;
	return (struct ArcCell) { .tile = (at[0] & 0xFF) | (at[1] & 15u) << 8, .pens = pens[0][LETTERS][at[1] >> 4 & 15] };
}

static struct ArcCell starBack(unsigned column, unsigned row) {
	const uint16_t* const at = board.behind + ((column & 15) | (row & 15) << 4 | (column & 16) << 4 | (row & 16) << 5) * 2;
	return (struct ArcCell) { .tile = (at[1] & 0xFF) | (at[0] & 15u) << 8, .pens = pens[1][BEHIND][at[0] >> 4 & 7], .flipX = at[0] & 0x80 };
}

static struct ArcCell starLetter(unsigned column, unsigned row) {
	const uint16_t* const at = board.letters + (row * 32 + column) * 2;
	return (struct ArcCell) { .tile = (at[1] & 0xFF) | (at[0] & 15u) << 8, .pens = pens[0][LETTERS][at[0] >> 4 & 15] };
}

// A chain is drawn from its lower end up, or the other way round if it is upside down
static void chainDraw(uint32_t tile, unsigned more, const uint16_t* colors, bool flipX, bool flipY, int x, int y, bool upward) {
	for (unsigned i = 0; i <= more; i++) {
		int const down = upward != flipY ? -(int) i : (int) i - (int) more;
		arcDraw(&canvas, &hw.tiles[OBJECTS], tile + i, colors, flipX, flipY, x, y + 16 * down);
	}
}

static void spritesDraw(void) {
	const struct Machine* const m = hw.machine;
	for (const uint16_t* s = board.shown; s < board.shown + m->spritesSize / 2; s += 8) {
		if (s[1] & 1) {
			unsigned const more = s[1] >> 5 & 7;
			uint32_t const mask = more > 3 ? ~7u : more > 1 ? ~3u : more ? ~1u : ~0u;
			int const x = (s[5] & 0xFF) | (s[1] & 4) << 6, y = (s[0] & 0xFF) | (s[1] & 2) << 7;
			chainDraw(((s[2] & 0xFFu) | (s[3] & 0xFFu) << 8) & mask, more, pens[0][OBJECTS][s[4] & 15], s[1] & 0x10, s[1] & 8,
				(x > 512 - 16 ? x - 512 : x) + m->shift[0], ((256 - y) & 0x1FF) - 16, true);
		}
	}
}

static void starSprites(void) {
	enum { SPRITES = 0x400 / 2 / 5 };
	for (const uint16_t* s = board.sprites; s < board.sprites + SPRITES * 5; s += 5) {
		if (s[1] & 1) {
			unsigned const more = s[1] >> 1 & 1;
			int const x = (s[4] & 0xFF) | (s[1] & 8) << 5, y = (s[0] & 0xFF) | (s[1] & 4) << 6;
			chainDraw(((s[3] & 0xFFu) | (s[2] & 0x3Fu) << 8) & ~more, more, pens[0][OBJECTS][s[1] >> 4 & 15], s[2] & 0x80, s[2] & 0x40,
				((256 - x) & 0x1FF) - 16, ((256 - y) & 0x1FF) - 16, false);
		}
	}
}

static void partDraw(enum Tiles part) {
	const struct Machine* const m = hw.machine;
	enum { OTHER_ORDER = 0x78 };
	bool const swapped = m->letters && m->front && board.order != OTHER_ORDER;  // (these registers belong to the maps in the order of the picture)
	const uint16_t* const front = board.scroll + (swapped ? 2 : 0);
	const uint16_t* const behind = board.scroll + (swapped ? 0 : 2);
	if (part == FRONT) {
		arcMap(&canvas, &hw.tiles[FRONT], 32, 32, (unsigned) (front[0] + m->shift[1]), front[1], false, false, frontCell);
	} else if (part == BEHIND) {
		arcMap(&canvas, &hw.tiles[BEHIND], 32, 32, (unsigned) (behind[0] + m->shift[swapped ? 3 : 2]), behind[1], false, false, behindCell);
	} else if (part == OBJECTS) {
		spritesDraw();
	}
}

// The whole picture takes its colors as they are when the blank begins.
static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	uint32_t hues[COLORS];
	unsigned const count = m->base[LETTERS] || !m->front || !m->letters ? 0x300 : COLORS;
	for (unsigned i = 0; i < count; i++) {
		uint32_t const c = board.colors[i];
		if (m->fifteen) {
			uint32_t const parts = (c & 0x1F) << 16 | (c >> 5 & 0x1F) << 8 | (c >> 10 & 0x1F);
			hues[i] = parts << 3 | (parts >> 2 & 0x070707);
		} else {
			hues[i] = ((c & 15) << 16 | (c >> 4 & 15) << 8 | (c >> 8 & 15)) * 17;
		}
	}
	for (unsigned y = TOP; y < BOTTOM; y++) {
		const uint16_t* const at = dots + (board.turned ? CANVAS_HEIGHT - 1 - y : y) * m->width;
		uint32_t* const out = arcPicture + (y - TOP) * m->width;
		for (unsigned x = 0; x < m->width; x++) {
			out[x] = hues[at[board.turned ? m->width - 1u - x : x]];
		}
	}
}

// The picture up to this line (without it), as the registers and the RAM are now
static void drawTo(unsigned line) {
	const struct Machine* const m = hw.machine;
	unsigned const from = hw.drawn, to = line > BOTTOM ? BOTTOM : line;
	if (from >= to) {
		return;
	}
	hw.drawn = to;
	// (Turned round, the lines come from the canvas's other end.)
	canvas.left = 0, canvas.right = m->width;
	canvas.top = (int) (board.turned ? CANVAS_HEIGHT - to : from), canvas.bottom = (int) (board.turned ? CANVAS_HEIGHT - from : to);
	if (m->order) {
		uint8_t parts[3] = { NOTHING, NOTHING, NOTHING };
		m->order(parts);
		for (unsigned i = 0; i < 3; i++) {
			whole = !i;
			partDraw((enum Tiles) parts[i]);
		}
		if (m->letters) {
			arcMap(&canvas, &hw.tiles[LETTERS], 64, 32, 0, 0, false, false, letterCell);
		}
	} else {
		arcMap(&canvas, &hw.tiles[BEHIND], 32, 32, board.scroll[0], board.scroll[1], false, false, starBack);
		starSprites();
		arcMap(&canvas, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, starLetter);
	}
}

// MAME draws 16 lines at a time, as the registers are at their end; the hardware shows a change at once.
static void drawToNow(void) {
	if (!arcMameLike && hw.line < BOTTOM) {
		drawTo(hw.line);
	}
}

static void ddragon3Order(uint8_t* p) {
	switch (board.order & 0x60) {
	case 0x40: p[0] = BEHIND, p[1] = FRONT, p[2] = OBJECTS; break;
	case 0x60: p[0] = FRONT, p[1] = BEHIND, p[2] = OBJECTS; break;
	default: p[0] = BEHIND, p[1] = OBJECTS, p[2] = FRONT; break;
	}
}

static void ctribeOrder(uint8_t* p) {
	bool const other = board.order & 8;
	p[0] = other ? FRONT : BEHIND, p[1] = other ? OBJECTS : FRONT, p[2] = other ? BEHIND : OBJECTS;
}

static void wwfwfestOrder(uint8_t* p) {
	switch (board.order) {
	case 0x78: p[0] = BEHIND, p[1] = FRONT, p[2] = OBJECTS; break;
	case 0x7B: p[0] = FRONT, p[1] = BEHIND, p[2] = OBJECTS; break;
	case 0x7C: p[0] = FRONT, p[1] = OBJECTS, p[2] = BEHIND; break;
	default: break;
	}
}

// --- The 68000's bus ---

static enum Register ddragon3Place(uint32_t a, bool write) {
	static const uint8_t out[4] = { ORDER, LATCH, BLANK_SEEN, RASTER_SEEN };
	return a < 0x0C0000 || a > 0x100007 ? NONE : a < 0x0C0010 && write ? SCROLL : a < 0x100000 ? NONE : write ? (enum Register) out[a >> 1 & 3] : IN + (a >> 1 & 3);
}

static enum Register ctribePlace(uint32_t a, bool write) {
	static const uint8_t out[5] = { ORDER, LATCH, BLANK_SEEN, RASTER_SEEN, COPY };
	if (a >= 0x0C0000 && a < 0x0C0010) {
		return SCROLL;
	}
	return write && a >= 0x140000 && a < 0x14000A ? (enum Register) out[(a & 15) >> 1] : !write && a >= 0x180000 && a < 0x180008 ? IN + (a >> 1 & 3) : NONE;
}

static enum Register wwfwfestPlace(uint32_t a, bool write) {
	if (a >= 0x100000 && a < 0x100008) {
		return SCROLL;
	}
	switch (write ? a & ~1u : 0) {
	case 0x10000A: return FLIP;
	case 0x140000: return BLANK_SEEN;
	case 0x140002: return RASTER_SEEN;
	case 0x140008: return COPY;
	case 0x14000C: return LATCH;
	case 0x140010: return ORDER;
	default: return !write && a >= 0x140020 && a < 0x140028 ? IN + (a >> 1 & 3) : NONE;
	}
}

static enum Register wwfsstarPlace(uint32_t a, bool write) {
	static const uint8_t out[6] = { BLANK_SEEN, RASTER_SEEN, SCROLL, SCROLL, LATCH, FLIP };
	return a >= 0x180000 && a < 0x18000A + (write ? 2 : 0) ? (write ? (enum Register) out[(a & 15) >> 1] : IN + ((a & 15) >> 1)) : NONE;
}

static bool isThereNow(unsigned line) {              // whether this line has begun, as the read's cycle sees it; they are counted from the blank's first
	return isThere(&board.clock, readCycle68k(), (uint64_t) line * 4 * hw.machine->dotsLine, hw.machine->crystal / 4);
}

static bool inBlank(void) {
	enum { SHOWN = HEIGHT, HIDDEN = LINES - HEIGHT, FIRST = LINES - BOTTOM };
	const struct Machine* const m = hw.machine;
	if (!m->order) {                                 // (this board makes the bit itself, from another line on than its picture ends)
		return !isThereNow(FIRST) || isThereNow(FIRST + m->blankLine);
	}
	return !isOver(&board.clock, readCycle68k(), (uint64_t) HIDDEN * 4 * m->dotsLine, m->crystal / 4) || isThereNow(HIDDEN + SHOWN);
}

static uint16_t portRead(unsigned n) {
	const struct Machine* const m = hw.machine;
	uint16_t data = (uint16_t) *hw.port[n];
	if (m->letters && m->front) {                    // its DIP switches are spread over the players' ports
		uint16_t const one = (uint16_t) *arcPort("DSW1"), two = (uint16_t) *arcPort("DSW2");
		switch (n) {
		case 0: return (data & ~0x3000) | (two >> 6 & 3) << 12;
		case 1: return (data & ~0x3F00) | (two & 0x3F) << 8;
		case 2: return (data & ~0x3F00) | (one & 0x3F) << 8;
		default: return (uint16_t) ((data & ~0x0700) | (one >> 6 & 3) << 8 | (inBlank() ? 0 : 0x400));
		}
	}
	uint16_t const blank = !m->order && n == 4 ? 1 : m->order == ctribeOrder || (m->order && !m->copies) ? (n ? 0 : 0x800) : 0;
	return (uint16_t) ((data & ~blank) | (inBlank() ? blank : 0));
}

static void ask(void) {
	const struct Machine* const m = hw.machine;
	int const blank = board.blankAsks ? m->blankLevel : 0, raster = board.rasterAsks ? m->rasterLevel : 0;
	arc68kIrq(&board.cpu, blank > raster ? blank : raster);
}

static uint32_t colorPlace(uint32_t a) {             // its address lines 5 and 6 aren't connected
	return (a >> 1 & 15) | (a >> 1 & 0x7FC0) >> 2;
}

static bool crossedColors(uint32_t a) {
	return hw.machine->letters && hw.machine->front && a >= 0x180000 && a < 0x190000;
}

static uint16_t readOther(uint32_t a, uint16_t mask) {
	(void) mask;
	if (crossedColors(a)) {
		return board.colors[colorPlace(a)];
	}
	enum Register const what = hw.machine->place(a, false);
	return what >= IN ? portRead(what - IN) : what == SCROLL ? board.scroll[a >> 1 & 7] : 0;
}

static void scrollWrite(unsigned n, uint16_t data, uint16_t mask) {
	enum { TURN = 5 };
	drawToNow();
	board.scroll[n] = (uint16_t) ((board.scroll[n] & ~mask) | (data & mask));
	if (n == TURN && hw.machine->order) {
		board.turned = data & 1;
	}
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	if (crossedColors(a)) {
		uint16_t* const c = &board.colors[colorPlace(a)];
		*c = (uint16_t) ((*c & ~mask) | (data & mask));
		return;
	}
	if (m->front && m->letters && a - m->letters < LETTERS_SIZE) {  // (an 8-bit memory: a byte at an even address is written there too)
		board.letters[(a - m->letters) >> 1] = data & 0xFF;
		return;
	}
	switch (m->place(a, true)) {
	case ORDER:
		if (m->letters && !(mask & 0xFF)) {
			break;
		}
		drawToNow();
		board.order = m->letters ? data & 0xFF : (uint16_t) ((board.order & ~mask) | (data & mask));
		break;
	case LATCH:
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case BLANK_SEEN: board.blankAsks = 0; ask(); break;
	case RASTER_SEEN: board.rasterAsks = 0; ask(); break;
	case COPY: memcpy(board.shown, board.sprites, sizeof(board.shown)); break;
	case FLIP: drawToNow(); board.turned = data & 1; break;
	case SCROLL: scrollWrite(m->order ? a >> 1 & 7 : (a >> 1 & 7) - 2, data, mask); break;
	default: break;
	}
}

// --- The machines ---

#define PLACES(p) .places = p, .count = sizeof(p) / sizeof(p[0])
static void oneBank(uint32_t a, uint8_t data) {
	(void) a;
	decoSoundOkiBank(0, (data & 1) * 0x40000u);
}
static const struct DecoPlace highPlaces[] = { { 0xC800, 0xC801, DECO_OPM }, { 0xD800, 0xD800, DECO_OKI }, { 0xE000, 0xE000, DECO_LATCH }, { 0xE800, 0xE800, DECO_BOARD } };
static const struct DecoPlace lowPlaces[] = { { 0x8800, 0x8801, DECO_OPM }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoPlace twoOpnPlaces[] = { { 0x8800, 0x8801, DECO_OPN }, { 0x8802, 0x8803, DECO_OPN_2 }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };
#define SOUND .cpu = DECO_Z80, .hertz = YM_HERTZ, .opm = YM_HERTZ, .oki = { OKI_HERTZ }, .latchNmi = true, .opmAsks = true, .ramSize = 0x800
static const struct DecoSound ddragon3Sound = { SOUND, PLACES(highPlaces), .programTo = 0xBFFF, .ramFrom = 0xC000, .stereo = true, .opmGain = 0.25, .okiGain = { 0.75 },
	.write = oneBank };
static const struct DecoSound wwfwfestSound = { SOUND, PLACES(highPlaces), .programTo = 0xBFFF, .ramFrom = 0xC000, .opmGain = 0.33, .okiGain = { 0.66 }, .write = oneBank };
static const struct DecoSound ctribeSound = { SOUND, PLACES(lowPlaces), .ramFrom = 0x8000, .stereo = true, .opmBoth = true, .opmGain = 0.60, .okiGain = { 0.40 } };
static const struct DecoSound wwfsstarSound = { SOUND, PLACES(lowPlaces), .ramFrom = 0x8000, .stereo = true, .opmGain = 0.45, .okiGain = { 0.47 } };
static const struct DecoSound twoOpnSound = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .opn = YM_HERTZ, .opnTwice = true, .oki = { OKI_HERTZ }, .latchNmi = true, .opnAsks = true,
	.ramFrom = 0x8000, .ramSize = 0x800, PLACES(twoOpnPlaces), .fmGain = 0.45, .psgGain = 0.45, .okiGain = { 0.47 } };

#define WIDE .crystal = 28000000, .dotsLine = 448, .width = 320, .blankLine = 248
#define BLUE_CASE WIDE, .hertz = 10000000, .front = 0x080000, .behind = 0x082000, .blankLevel = 6, .rasterLevel = 5, \
	.base = { [FRONT] = 256, [BEHIND] = 512, [OBJECTS] = 0 }, .spritesSize = 0x1000
#define FESTIVAL WIDE, .hertz = 12000000, .front = 0x080000, .behind = 0x082000, .letters = 0x0C0000, .sprites = 0x0C2000, .spritesSize = 0x2000, \
	.blankLevel = 3, .rasterLevel = 2, .base = { [FRONT] = 0x1000, [BEHIND] = 0x0C00, [OBJECTS] = 0x0400 }, .ports = { "P1", "P2", "P3", "P4" }, \
	.place = wwfwfestPlace, .order = wwfwfestOrder, .sound = &wwfwfestSound
#define STAR .crystal = 20000000, .dotsLine = 320, .width = 256, .blankLine = 240, .hertz = 10000000, .behind = 0x0C0000, .letters = 0x080000, \
	.sprites = 0x100000, .colors = 0x140000, .spritesSize = 0x400, .blankLevel = 6, .rasterLevel = 5, .base = { [BEHIND] = 256, [OBJECTS] = 128 }, \
	.ports = { "DSW1", "DSW2", "P1", "P2", "SYSTEM" }, .place = wwfsstarPlace
static const struct Machine machines[] = {
	{ .name = "ddragon3", BLUE_CASE, .sprites = 0x180000, .colors = 0x140000, .ports = { "P1_P2", "SYSTEM", "DSW", "P3" }, .place = ddragon3Place, .copies = true,
		.fifteen = true, .order = ddragon3Order, .sound = &ddragon3Sound },
	{ .name = "ddragon3b", BLUE_CASE, .sprites = 0x081000, .colors = 0x100000, .ports = { "IN0", "IN1", "IN2", "IN3" }, .place = ctribePlace,
		.fifteen = true, .order = ddragon3Order, .sound = &ddragon3Sound },
	{ .name = "ctribe", BLUE_CASE, .sprites = 0x081000, .colors = 0x100000, .ports = { "IN0", "IN1", "IN2", "IN3" }, .place = ctribePlace,
		.order = ctribeOrder, .sound = &ctribeSound },
	{ .name = "wwfwfest", FESTIVAL },
	{ .name = "wwfwfstb", FESTIVAL, .copies = true, .shift = { 2, -4, -4, -2 } },
	{ .name = "wwfsstar", STAR, .sound = &wwfsstarSound },
	{ .name = "wwfsstarb2", STAR, .sound = &twoOpnSound },
};

// --- Loading ---

static bool lettersLoad(const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 2, 4, 6 } };
	l.count = from ? (uint32_t) (from->size / 32) : 0;
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i / 2 * 64 + 1 - i % 2, l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[LETTERS], from, &l);
}

static bool starTiles(enum Tiles set, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const half = (uint32_t) (from->size / 2) * 8;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 64 * 8, .count = half / (64 * 8), .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 4 * 16 * 8 + 3 - i % 4, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles[set], from, &l);
}

static bool mapTiles(enum Tiles set, const char* tag) {  // two planes side by side in a word, the other two in the upper half
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	uint32_t const half = (uint32_t) (from->size / 2) * 8;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 64 * 8, .count = half / (64 * 8), .plane = { 8, 0, half + 8, half } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 8 * 32 * 8 + i % 8, l.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.tiles[set], from, &l);
}

static bool spriteTiles(void) {                      // a quarter for each plane
	const struct ArcMemory* const from = arcMemory("gfx2");
	if (!from) {
		return false;
	}
	uint32_t const quarter = (uint32_t) (from->size / 4) * 8;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 32 * 8, .count = quarter / (32 * 8), .plane = { 0, quarter, 2 * quarter, 3 * quarter } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 8 * 16 * 8 + i % 8, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles[OBJECTS], from, &l);
}

static bool tilesLoad(void) {
	const struct Machine* const m = hw.machine;
	if (!m->order) {
		return lettersLoad("fgtiles") && starTiles(OBJECTS, "sprites") && starTiles(BEHIND, "bgtiles");
	}
	const char* const maps = m->letters ? "gfx3" : "gfx1";
	return mapTiles(FRONT, maps) && mapTiles(BEHIND, maps) && spriteTiles() && (!m->letters || lettersLoad("gfx1"));
}

static void pensMake(void) {
	for (unsigned i = 0; i < 2 * TILE_SETS * PALETTES * PENS; i++) {
		unsigned const dot = i % PENS, palette = i / PENS % PALETTES, set = i / (PALETTES * PENS) % TILE_SETS, k = i / (TILE_SETS * PALETTES * PENS);
		pens[k][set][palette][dot] = dot || k ? (uint16_t) (hw.machine->base[set] + palette * PENS + dot) : ARC_CLEAR;
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = hw.machine->crystal;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	clocksSet();
	board.clock.rest %= board.clock.base;
	board.turned &= 1, board.blankAsks &= 1, board.rasterAsks &= 1, board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { PAGE = 0x1000, WORK_AT = 0x1C0000 };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	if (!m || !program || !player || player->size < (m->sound->programTo ? 0x10000 : 0x8000) || !samples || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	pensMake();
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i] ? m->ports[i] : "-");
	}
	canvas.width = m->width;

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0, (uint32_t) program->size - 1, program->data, NULL);
	arc68kMap(&bus, WORK_AT, WORK_AT + WORK - 1, board.ram, board.ram);
	if (m->front) {
		arc68kMap(&bus, m->front, m->front + FRONT_SIZE - 1, board.front, board.front);
	}
	arc68kMap(&bus, m->behind, m->behind + BACK_SIZE - 1, board.behind, board.behind);
	if (m->letters) {
		arc68kMap(&bus, m->letters, m->letters + (m->front ? LETTERS_SIZE : PAGE) - 1, board.letters, m->front ? NULL : board.letters);
	}
	arc68kMap(&bus, m->sprites, m->sprites + (m->spritesSize < PAGE ? PAGE : m->spritesSize) - 1, board.sprites, board.sprites);
	if (m->colors) {
		arc68kMap(&bus, m->colors, m->colors + PAGE - 1, board.colors, board.colors);
	}

	struct DecoSound sound = *m->sound;
	sound.program = player->data, sound.samples[0] = samples;
	decoSoundLoad(&sound, m->crystal);
	arcOutput.width = m->width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) m->crystal / (4 * m->dotsLine * LINES);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), WORK, WORK_AT };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, FRONT_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.behind, BACK_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.letters, LETTERS_SIZE, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.sprites, SPRITES_SIZE, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

static void lineReached(unsigned line) {
	const struct Machine* const m = hw.machine;
	if (line % BAND == 0) {
		drawTo(line);
		board.rasterAsks = 1;
	}
	if (line == m->blankLine) {
		drawTo(line);
		board.blankAsks = 1;
	}
	ask();
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	uint32_t const ticksLine = 4u * m->dotsLine, whole = ticksLine * LINES;
	clocksSet();
	hw.drawn = BOTTOM;
	for (unsigned i = 0; i < LINES; i++) {
		hw.line = (i + BOTTOM) % LINES;
		hw.drawn = hw.line ? hw.drawn : TOP;
		if (!i) {
			memcpy(board.shown, board.sprites, m->copies ? sizeof(board.shown) : 0);
		}
		board.late = board.late && hw.line;
		if (!board.late) {
			lineReached(hw.line);
		}
		arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, (uint64_t) (i + 1) * ticksLine, m->crystal / 4));
		decoSoundTo((uint64_t) (i + 1) * ticksLine);
	}
	drawTo(BOTTOM);
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(whole, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, whole));
}

static void mode(void) {
}

const struct ArcBoard ddragon3Board = { "Technos' 68000 boards of 1989 to 1991", load, unload, power, frame, mode };
