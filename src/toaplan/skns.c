/* Copyright (c) David Haywood, Sylvain Glaize, Paul Priest, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/suprnova.cpp, suprnova_v.cpp and suprnova.h (BSD-3-Clause). */

// Kaneko's Super Nova System of 1996: a board with an SH-2, a system program and a slot for a game, whose cartridge fits the board's country
// only. It has two maps of 64 x 64 tiles that can be turned and stretched, the second with its tiles in RAM, packed sprites of any size, half
// of whose colors can be added to what is behind them, a YMZ280B for all of the sound, and a clock with a battery.

#include "skns.h"
#include "../cpush2.h"
#include "../msm6242.h"
#include "../ymz280b.h"
#include "dots.h"
#include "rlespr.h"

#include <stdio.h>
#include <string.h>

enum {
	CRYSTAL = 28636363, CRYSTAL_MAME = 28636000, SOUND_CRYSTAL = 33333333,  // (the YMZ280B has half of that)
	WIDTH = RLE_WIDTH, HEIGHT = RLE_HEIGHT,
	LINE = 2143, LINES = 261,                              // in cycles of the second crystal: 59.596 frames a second, 59.597 were measured
	LINES_MAME = 262, RATE_MAME = 595971,                  // (MAME's frames: 1/10000 of a second for this many)
	SYSTEM = 0x80000, GAME_AT = 0x04000000, TILES_AT = 0x04800000, RAM_AT = 0x06000000, RAM = 0x100000,
	TILE_RAM = 0x40000, MAP = 64, MAP_DOTS = 16 * MAP,
	COLORS = 0x8000, TILE_COLORS = 0x4000, SHINES = 1u << 24,  // of a color that is made ready: it is added to what is behind
	LATE_MOST = 1000,                                   // (more than an instruction can take)
	VBLANK = 5, LINE_0 = 1,                                // the interrupts' levels; those of the timers are in a table
};
enum Timer { FAST, SLOW, EACH_LINE, FIRST_LINE, TIMERS };
static const uint8_t levels[TIMERS] = { 15, 11, 9, LINE_0 };
static const uint32_t periods[TIMERS - 1] = { CRYSTAL_MAME / 500, CRYSTAL_MAME / 125, 1824 };  // 2 and 8 ms, and (nearly) a line
// So many lines in cycles of the SH-2, which are the first crystal's
#define LINES_TIME(n) ((int64_t) (n) * LINE * CRYSTAL / SOUND_CRYSTAL)
static int64_t period(unsigned timer) {
	return timer == EACH_LINE && !arcMameLike ? LINES_TIME(1) : periods[timer];
}

// The first sprite dot's place isn't the same in all games. What sets it isn't known.
static const struct Place {
	const char* init;
	int16_t right, down;
} places[] = {
	{ "galpani4", -5, -1 }, { "galpanis", -5, -1 }, { "cyvern", 0, 2 }, { "galpans2", -1, -1 }, { "gutsn", 0, 0 }, { "panicstr", -1, -1 },
	{ "senknow", 1, 1 }, { "puzzloope", -9, -1 }, { "puzzloopj", -9, -1 }, { "puzzloopa", -9, -1 }, { "puzzloopu", -9, -1 }, { "jjparads", 5, 1 },
	{ "jjparad2", 5, 1 }, { "ryouran", 5, 1 }, { "teljan", 5, 1 }, { "sengekis", -192, -272 }, { "sengekij", -192, -272 }, { "sarukani", -1, -1 },
	{ "galpans3", -1, -1 },
};

enum { HIT_X1, HIT_WIDE1, HIT_Y1, HIT_HIGH1, HIT_Z1, HIT_DEEP1, HIT_X2, HIT_WIDE2, HIT_Y2, HIT_HIGH2, HIT_Z2, HIT_DEEP2, HIT_ORIGIN, HIT_REGISTERS };

static struct {
	char country;                                          // of the board
	const uint32_t *ports[3], *paddles[4];
	struct { const uint8_t* data; uint32_t size; } tiles;
	uint32_t tileRamSize;                                  // as far as the numbers of the second map's tiles count
	struct RleWiring sprites;
	struct Ymz280bRom samples;
	uint32_t color[COLORS];
	uint32_t shade[2][3][32];                              // what the brightness makes of five bits of red, green and blue, in their places
	bool oldColors[2];                                     // the sprites' or the maps' have another brightness now
} hw;
static struct {
	struct ArcSh2 cpu;
	struct ArcClock frames, sound;
	int64_t next[TIMERS];                                  // when each asks for its interrupt next, in cycles from the frame's start
	uint32_t random;
	uint16_t hit[HIT_REGISTERS];
	uint16_t ram[RAM / 2];
	uint16_t tileRam[TILE_RAM / 2];
	uint16_t map[2][2 * MAP * MAP];
	uint16_t scroll[0x4000];
	uint16_t palette[2 * COLORS];
	uint16_t sprite[0x2000];
	uint16_t spriteRegister[0x20], mapRegister[0x40], colorRegister[0x10];
	uint16_t kept[0x1000];
	uint16_t asked;                                        // a bit for each level
	uint8_t locked;                                        // the cartridge's collision unit
	uint8_t colorsTold;                                    // a bit for the sprites and one for the maps: the program has said how they are to be
	uint8_t late;
	uint8_t spare;
	struct Msm6242 calendar;
} board;
static struct RleSprites sprites;
static struct Ymz280b sound;
static struct ArcStream notes;

static inline uint32_t wordOf(const uint16_t* words, unsigned n) {
	return (uint32_t) words[2 * n] << 16 | words[2 * n + 1];
}

// --- Interrupts ---

static void irqSet(void) {
	unsigned level = 15;
	while (level && !(board.asked >> level & 1)) {
		level--;
	}
	arcSh2Irq(level);
}

static int64_t nextTimer(void) {
	int64_t first = board.next[0];
	for (unsigned i = 1; i < TIMERS; i++) {
		first = board.next[i] < first ? board.next[i] : first;
	}
	return first;
}

static void event(int64_t now) {
	for (unsigned i = 0; i < TIMERS; i++) {
		if (board.next[i] <= now) {
			board.asked |= (uint16_t) (1u << levels[i]);
			board.next[i] = i == FIRST_LINE ? INT64_MAX : board.next[i] + period(i);
		}
	}
	irqSet();
	arcSh2Event(nextTimer());
}

// --- Sound ---

static void soundTo(int64_t now) {
	ymz280bTo(&sound, &hw.samples, arcCycles(&board.sound, (uint64_t) now), &notes);
}

// --- Colors ---

// Whether the sprites (0) or the maps (1) are shown (bit 8), and whether their brightness counts (bit 0): both, until the program says so
static inline unsigned controlOf(unsigned half) {
	return board.colorsTold >> half & 1 ? board.colorRegister[8 * half + 1] : 0x0101;
}

static uint32_t colorOf(unsigned n) {
	const uint32_t (*const shade)[32] = hw.shade[n >= TILE_COLORS];
	uint16_t const value = board.palette[2 * n + 1];
	return (value & 0x8000 ? SHINES : 0) | shade[0][value >> 10 & 31] | shade[1][value >> 5 & 31] | shade[2][value & 31];
}

static void shadesReady(unsigned half) {
	const uint16_t* const brightness = board.colorRegister + 8 * half;  // of green, red and blue, after the control
	uint32_t const of[3] = { brightness[5] & 0xFF, brightness[3] & 0xFF, brightness[7] & 0xFF };
	for (unsigned i = 0; i < 3 * 32; i++) {
		uint32_t const most = (i & 31) << 3 | (i & 31) >> 2, by = of[i / 32];
		hw.shade[half][i / 32][i & 31] = (!(controlOf(half) & 1) ? most : by ? most * (by + 1) >> 8 : 0) << (16 - 8 * (i / 32));
	}
}

static void colorsReady(void) {
	for (unsigned half = 0; half < 2; half++) {
		if (hw.oldColors[half]) {
			shadesReady(half);
			for (unsigned i = 0; i < TILE_COLORS; i++) {
				hw.color[half * TILE_COLORS + i] = colorOf(half * TILE_COLORS + i);
			}
			hw.oldColors[half] = false;
		}
	}
}

// --- The maps ---

struct Layer {
	unsigned which;
	bool deep;                                             // 8 bits to a dot, not 4
	uint32_t tiles;                                        // how many there are
};

static inline uint8_t byteOf(const struct Layer* l, uint32_t at) {
	return !l->which ? hw.tiles.data[at] : at < TILE_RAM ? (uint8_t) (board.tileRam[at >> 1] >> (at & 1 ? 0 : 8)) : 0;
}

static inline uint8_t dotOf(const struct Layer* l, uint32_t tile, unsigned x, unsigned y) {
	if (l->deep) {
		return byteOf(l, tile * 256 + y * 16 + x);
	}
	return byteOf(l, tile * 128 + y * 8 + x / 2) >> (x & 1 ? 4 : 0) & 15;
}

static inline uint32_t tileOf(const struct Layer* l, uint32_t word) {
	uint32_t const tile = word & 0x1FFFFF;
	return tile < l->tiles ? tile : tile % l->tiles;
}

// A tile's color and its place in front, twice what the tile says
static inline uint16_t lookOf(uint32_t word) {
	return (uint16_t) (TILE_COLORS + ((word >> 24 & 0x3F) << 8));
}
static inline uint16_t placeOf(uint32_t word) {
	return (word >> 21 & 7) << 1;
}

// Row y of a tile, as the map has it turned
static inline void rowOf(const struct Layer* l, uint32_t word, unsigned y, Dots row[2]) {
	bool const flip = word >> 30 & 1;
	unsigned const size = l->deep ? 16 : 8;
	uint32_t const at = (tileOf(l, word) * 16 + (word >> 31 ? 15 - y : y)) * size;
	uint8_t bytes[16] = { 0 };
	if (!l->which) {
		memcpy(bytes, hw.tiles.data + at, 8);
		if (l->deep) {
			memcpy(bytes + 8, hw.tiles.data + at + 8, 8);
		}
	} else if (at < TILE_RAM) {
		for (unsigned n = 0; n < size / 2; n++) {
			bytes[2 * n] = (uint8_t) (board.tileRam[at / 2 + n] >> 8), bytes[2 * n + 1] = (uint8_t) board.tileRam[at / 2 + n];
		}
	}
	if (l->deep) {
		uint8_t back[16];
		for (unsigned n = 0; flip && n < 16; n++) {
			back[n] = bytes[15 - n];
		}
		row[0] = dotsWide(flip ? back : bytes), row[1] = dotsWide((flip ? back : bytes) + 8);
	} else {
		uint32_t const left = bytes[0] | (uint32_t) bytes[1] << 8 | (uint32_t) bytes[2] << 16 | (uint32_t) bytes[3] << 24;
		uint32_t const right = bytes[4] | (uint32_t) bytes[5] << 8 | (uint32_t) bytes[6] << 16 | (uint32_t) bytes[7] << 24;
		row[0] = dotsOf(flip ? right : left, flip), row[1] = dotsOf(flip ? left : right, flip);
	}
}

// A line of a map that is neither turned nor stretched, from the map's dot x on
static void plainLine(const struct Layer* l, const uint16_t* map, unsigned x, unsigned y, uint16_t* dots, uint16_t* front) {
	uint16_t line[WIDTH + 16], places[WIDTH + 16];
	const uint16_t* const row = map + 2 * (y / 16 * MAP);
	for (unsigned i = 0; i < WIDTH + 16; i += 16) {
		uint32_t const word = wordOf(row, (x + i) / 16 % MAP);
		Dots two[2];
		rowOf(l, word, y & 15, two);
		dotsStore(line + i, two[0] | lookOf(word)), dotsStore(line + i + 8, two[1] | lookOf(word));
		Dots const place = (Dots) { 0 } + placeOf(word);
		dotsStore(places + i, place), dotsStore(places + i + 8, place);
	}
	memcpy(dots, line + (x & 15), WIDTH * sizeof(*dots));
	memcpy(front, places + (x & 15), WIDTH * sizeof(*front));
}

// Line y of a map: for each dot of the screen its color, 0 in the lower byte for none, and its tile's place in front
static void mapLine(unsigned which, int y, uint16_t* dots, uint16_t* front) {
	const uint16_t *const map = board.map[which], *const scroll = board.scroll + 0x800 * which;
	unsigned const first = 4 + 9 * which;
	uint32_t const control = wordOf(board.mapRegister, first), kinds = wordOf(board.mapRegister, 3) >> 8 * which;
	memset(dots, 0, WIDTH * sizeof(*dots));
	memset(front, 0, WIDTH * sizeof(*front));
	if (!(control & 1)) {
		return;
	}
	struct Layer const layer = { which, !(kinds & 1), (which ? hw.tileRamSize : hw.tiles.size) / (kinds & 1 ? 128 : 256) };
	// Where the line begins in the map, and how far a dot goes, in 65536ths of a dot
	uint32_t at[2], step[2], turn[2];
	for (unsigned i = 0; i < 2; i++) {
		at[i] = wordOf(board.mapRegister, first + 3 + i) << 8;
		step[i] = wordOf(board.mapRegister, first + 5 + i) << 8, turn[i] = wordOf(board.mapRegister, first + 7 + i) << 8;
	}
	step[0] = (uint32_t) ((int32_t) (step[0] << 5) >> 5), turn[1] = (uint32_t) ((int32_t) (turn[1] << 5) >> 5);  // (two of them have 19 bits)
	at[0] += (uint32_t) y * turn[0], at[1] += (uint32_t) y * turn[1];
	bool const ends = control & 4, columns = kinds & 2, level = !step[1] && !columns;
	uint32_t const over = (uint32_t) MAP_DOTS << 16;
	if (level && ends && at[1] >= over) {
		return;
	}
	unsigned const row = at[1] >> 16, away = scroll[2 * (row & 0x3FF) + 1];
	if (level && step[0] == 0x10000) {
		unsigned const first = at[0] >> 16;
		plainLine(&layer, map, (first - away) & (MAP_DOTS - 1), row & (MAP_DOTS - 1), dots, front);
		for (unsigned i = 0; i < WIDTH && ends; i++) {
			bool const inside = ((first + i) & 0xFFFF) < MAP_DOTS;
			dots[i] = inside ? dots[i] : 0, front[i] = inside ? front[i] : 0;
		}
		return;
	}
	uint32_t last = UINT32_MAX;
	uint16_t kept[16];
	uint16_t place = 0;
	for (int i = 0; i < WIDTH; i++, at[0] += step[0], at[1] += step[1]) {
		if (ends && (at[0] >= over || at[1] >= over)) {
			continue;
		}
		unsigned x = at[0] >> 16, down = level ? row : at[1] >> 16;
		if (level) {
			x -= away;
		} else if (columns) {
			down -= scroll[2 * (x & 0x3FF) + 1];
		} else {
			x -= scroll[2 * (down & 0x3FF) + 1];
		}
		x &= MAP_DOTS - 1, down &= MAP_DOTS - 1;
		uint32_t const cell = down / 16 * MAP + x / 16;
		uint32_t const word = wordOf(map, cell);
		if (level) {  // the tile's whole row at once: the next dots will want it
			if (cell != last) {
				Dots two[2];
				last = cell;
				rowOf(&layer, word, down & 15, two);
				dotsStore(kept, two[0] | lookOf(word)), dotsStore(kept + 8, two[1] | lookOf(word));
				place = placeOf(word);
			}
			dots[i] = kept[x & 15], front[i] = place;
		} else {
			unsigned const inX = word >> 30 & 1 ? 15 - (x & 15) : x & 15, inY = word >> 31 ? 15 - (down & 15) : down & 15;
			dots[i] = lookOf(word) | dotOf(&layer, tileOf(&layer, word), inX, inY), front[i] = placeOf(word);
		}
	}
}

// --- The picture ---

static inline uint32_t added(uint32_t behind, uint32_t color, uint32_t red, uint32_t green, uint32_t blue) {
	uint32_t const r = (behind >> 16 & 0xFF) + ((color >> 16 & 0xFF) * red >> 8), g = (behind >> 8 & 0xFF) + ((color >> 8 & 0xFF) * green >> 8);
	uint32_t const b = (behind & 0xFF) + ((color & 0xFF) * blue >> 8);
	return (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

static void draw(void) {
	uint16_t dots[2][WIDTH] = { { 0 } }, front[2][WIDTH] = { { 0 } };
	bool const spritesOn = controlOf(0) & 0x100, mapsOn = controlOf(1) & 0x100;
	uint16_t const more[2] = { board.mapRegister[2 * 4 + 1] >> 1 & 1, board.mapRegister[2 * 13 + 1] >> 1 & 1 };
	uint32_t const green = board.colorRegister[3] >> 8, second = board.colorRegister[5] >> 8, third = board.colorRegister[7] >> 8;
	uint32_t const red = arcMameLike ? third : second, blue = arcMameLike ? second : third;  // (MAME has these two the wrong way round)
	Dots const none = { 0 };
	colorsReady();
	for (int y = 0; y < HEIGHT; y++) {
		const uint16_t* const sprite = rleLine(&sprites, y);
		uint32_t* const out = arcPicture + y * WIDTH;
		for (unsigned i = 0; i < 2 && mapsOn; i++) {
			mapLine(i, y, dots[i], front[i]);
		}
		for (int x = 0; x < WIDTH; x += 8) {
			// Of the two maps' dots the one in front, or the other where that is clear, or the maps' and the sprites' first color
			Dots const a = dotsLoad(dots[0] + x), b = dotsLoad(dots[1] + x);
			Dots const placeA = dotsLoad(front[0] + x) | more[0], placeB = dotsLoad(front[1] + x) | more[1];
			Dots const aFirst = (Dots) (placeB <= placeA), clearA = (Dots) ((a & 0xFF) == 0), clearB = (Dots) ((b & 0xFF) == 0);
			Dots const both = clearA & clearB, isA = dotsPick(aFirst, ~clearA | both, clearB & ~clearA);
			Dots const color = dotsPick(both, a & aFirst, dotsPick(isA, a, b)), place = dotsPick(both, none, dotsPick(isA, placeA, placeB));
			// Before it a sprite's, by its own place
			Dots const s = dotsLoad(sprite + x), own = s & 0x3FFF;
			Dots const seen = spritesOn ? (Dots) ((s & 0xFF) != 0) & (Dots) ((s >> 14) * 4 + 3 > place) : none;
			uint16_t last[8], behind[8], shown[8];
			dotsStore(last, dotsPick(seen, own, color)), dotsStore(behind, color), dotsStore(shown, seen);
			for (unsigned i = 0; i < 8; i++) {
				uint32_t const c = hw.color[last[i]];
				out[x + (int) i] = (shown[i] && c & SHINES ? added(hw.color[behind[i]], c, red, green, blue) : c) & 0xFFFFFF;
			}
		}
	}
}

// --- The cartridge's collision unit ---

// Two boxes in space. A box's place is its first corner, its middle, its last corner, or the middle of one twice as large.
static void sides(uint16_t place, uint16_t size, unsigned kind, uint16_t* first, uint16_t* last) {
	uint16_t const before = kind == 1 ? size / 2 : kind ? size : 0;
	*first = place - before;
	*last = kind == 2 ? place : kind == 3 ? (uint16_t) (place + size) : (uint16_t) (*first + size);
}

struct Axis {
	uint16_t place[2], last, first;                        // the first box's last side and the second's first one
	int16_t depth;                                         // how far they are inside each other
};

static struct Axis axisOf(unsigned n) {
	const uint16_t *const one = board.hit + 2 * n, *const two = board.hit + HIT_X2 + 2 * n;
	uint16_t const origin = board.hit[HIT_ORIGIN];
	struct Axis a = { .place = { one[0], two[0] } };
	uint16_t other;
	sides(one[0], one[1], origin & 3, &other, &a.last);
	sides(two[0], two[1], origin >> 8 & 3, &a.first, &other);
	a.depth = (int16_t) (a.last - a.first);
	return a;
}

static uint16_t hitFlags(void) {
	struct Axis const x = axisOf(0), y = axisOf(1), z = axisOf(2);
	bool const inX = x.depth >= 0, inY = y.depth >= 0, inZ = z.depth >= 0;
	unsigned flags = 0;
	const struct { const struct Axis* axis; unsigned up; } parts[3] = { { &y, 12 }, { &x, 8 }, { &z, 4 } };
	for (unsigned i = 0; i < 3; i++) {
		const struct Axis* const a = parts[i].axis;
		flags |= (a->place[1] > a->place[0] ? 8u : a->place[1] == a->place[0] ? 4u : 2u) << parts[i].up;
		flags |= (a->depth >= 0 ? 0u : 1u) << parts[i].up;
	}
	return (uint16_t) (flags | (inX && inY && inZ ? 8u : 0) | (inZ && inX ? 4u : 0) | (inY && inZ ? 2u : 0) | (inX && inY ? 1u : 0));
}

static uint16_t randomNumber(void) {
	board.random = board.random * 1664525 + 1013904223;
	return (uint16_t) (board.random >> 16);
}

static uint16_t hitRead(unsigned at) {
	static const uint8_t registers[12] = { HIT_X1, HIT_WIDE1, HIT_Y1, HIT_HIGH1, HIT_Z1, HIT_DEEP1, HIT_X2, HIT_WIDE2, HIT_Y2, HIT_HIGH2, HIT_Z2, HIT_DEEP2 };
	if (board.locked) {
		return 0;
	} else if (at >= 0x40 && at < 0x70) {
		return board.hit[registers[(at - 0x40) / 4]];
	} else if (at >= 0x90 && at < 0xC0) {
		struct Axis const a = axisOf((at - 0x90) / 16);
		return at & 8 ? (at & 4 ? a.first : a.last) : a.place[at >> 2 & 1];
	}
	struct Axis a;
	switch (at) {
	case 0x00: case 0x10:
		return (uint16_t) axisOf(0).depth;
	case 0x04: case 0x14:
		return (uint16_t) axisOf(1).depth;
	case 0x18:
		return (uint16_t) axisOf(2).depth;
	case 0x08: case 0x1C:
		return hitFlags();
	case 0x28:
		return randomNumber();
	case 0x70:
		return board.hit[HIT_ORIGIN];
	case 0x80: case 0x84: case 0x88:
		a = axisOf((at - 0x80) / 4);
		return a.place[1] - a.place[0];
	default:
		return 0;
	}
}

static void hitWrite(unsigned at, uint16_t data) {
	// Two orders of the same registers: the boxes' places and sizes one after the other, and the first box's before the second's
	static const uint8_t registers[29] = {
		HIT_X1, HIT_WIDE1, HIT_Y1, HIT_HIGH1, HIT_X2, HIT_WIDE2, HIT_Y2, HIT_HIGH2, HIT_Z2, HIT_DEEP2,
		HIT_X1, HIT_WIDE1, HIT_Y1, HIT_HIGH1, HIT_Z1, HIT_DEEP1, HIT_REGISTERS, HIT_REGISTERS, HIT_REGISTERS, HIT_REGISTERS, HIT_Z1, HIT_DEEP1,
		HIT_X2, HIT_WIDE2, HIT_Y2, HIT_HIGH2, HIT_Z2, HIT_DEEP2, HIT_ORIGIN,
	};
	if (at / 4 < sizeof(registers) && registers[at / 4] < HIT_REGISTERS) {
		board.hit[registers[at / 4]] = data;
	}
}

// The game says which country its board has to be of
static void countryWrite(uint8_t data) {
	switch (hw.country) {
	case 'J':
		board.locked = data != 0;
		break;
	case 'U':
		board.locked = data != 1;
		break;
	case 'K':
		board.locked = data != 2;
		break;
	case 'E':
		board.locked = data != 3;
		break;
	default:
		board.locked = data > 1;
		break;
	}
}

// --- The SH-2's bus ---

enum { PLAINS = 8 };
static const struct Plain {
	uint32_t at, size;
	uint16_t* words;
} plains[PLAINS] = {                                           // the smaller memories
	{ 0x02000000, sizeof(board.sprite), board.sprite }, { 0x02100000, sizeof(board.spriteRegister), board.spriteRegister },
	{ 0x02400000, sizeof(board.mapRegister), board.mapRegister }, { 0x02500000, sizeof(board.map), board.map[0] },
	{ 0x02600000, sizeof(board.scroll), board.scroll }, { 0x02A00000, sizeof(board.colorRegister), board.colorRegister },
	{ 0x02A40000, sizeof(board.palette), board.palette }, { 0x00800000, sizeof(board.kept), board.kept },
};

static const struct Plain* plainOf(uint32_t at) {
	for (unsigned i = 0; i < PLAINS; i++) {
		if (at - plains[i].at < plains[i].size) {
			return &plains[i];
		}
	}
	return NULL;
}

static uint32_t bytesRead(uint32_t at, uint32_t mask, uint8_t (*read)(unsigned n)) {
	uint32_t data = 0;
	for (unsigned i = 0, down = 24; i < 4; i++, down -= 8) {
		data |= mask >> down & 0xFF ? (uint32_t) read((at & 15) + i) << down : 0;
	}
	return data;
}

static uint8_t soundRead(unsigned n) {
	return n < 2 ? ymz280bRead(&sound, &hw.samples, n) : 0;
}

static uint8_t calendarRead(unsigned n) {
	return msm6242Read(&board.calendar, n);
}

static uint32_t portRead(unsigned n) {
	const uint32_t* const* const paddles = hw.paddles;
	switch (n) {
	case 0:
		return *hw.ports[0];
	case 1:
		return *paddles[0] << 24 | (*paddles[1] & 0xFF) << 16 | (*paddles[2] & 0xFF) << 8 | (*hw.ports[1] & 0xFF);
	case 3:
		return (*hw.ports[2] & 0xFFFFFF00) | (*paddles[3] & 0xFF);
	default:
		return 0;
	}
}

static uint32_t busRead(uint32_t at, uint32_t mask) {
	const struct Plain* const plain = plainOf(at);
	if (plain) {
		return wordOf(plain->words, (at - plain->at) / 4);
	} else if (at - 0x02F00000 < 0x100) {
		return hitRead(at & 0xFF);
	} else if (at - 0x00400000 < 16) {
		return portRead(at >> 2 & 3);
	} else if (at == 0x00C00000) {
		soundTo(arcSh2Now());
		return bytesRead(at, mask, soundRead);
	} else if (at - 0x01000000 < 16) {
		return bytesRead(at, mask, calendarRead);
	}
	return 0;
}

static void colorsChanged(uint32_t at) {
	unsigned const n = (at - 0x02A40000) / 4;
	if (!hw.oldColors[n >= TILE_COLORS]) {
		hw.color[n] = colorOf(n);
	}
}

static void busWrite(uint32_t at, uint32_t data, uint32_t mask) {
	const struct Plain* const plain = plainOf(at);
	if (plain) {
		uint16_t* const words = plain->words + (at - plain->at) / 2;
		words[0] = (uint16_t) ((words[0] & ~(mask >> 16)) | (data & mask) >> 16);
		words[1] = (uint16_t) ((words[1] & ~mask) | (data & mask));
		if (plain->words == board.palette) {
			colorsChanged(at);
		} else if (plain->words == board.colorRegister) {
			hw.oldColors[at >> 4 & 1] = true;
			board.colorsTold |= at & 12 ? 0 : (uint8_t) (1u << (at >> 4 & 1));
		}
	} else if (at - 0x02F00000 < 0x100) {
		hitWrite(at & 0xFF, (uint16_t) data);
	} else if (at == 0x0040000C) {
		if (mask & 0xFF00) {  // a 0 takes an interrupt back, of two levels each
			for (unsigned i = 0; i < 8; i++) {
				board.asked &= data >> (8 + i) & 1 ? 0xFFFF : (uint16_t) ~(3u << 2 * i);
			}
			irqSet();
		}
	} else if (at == 0x00C00000) {
		soundTo(arcSh2Now());
		for (unsigned i = 0; i < 2; i++) {
			if (mask >> (24 - 8 * i) & 0xFF) {
				ymz280bWrite(&sound, &hw.samples, i, (uint8_t) (data >> (24 - 8 * i)));
			}
		}
	} else if (at - 0x01000000 < 16) {
		for (unsigned i = 0; i < 4; i++) {
			if (mask >> (24 - 8 * i) & 0xFF) {
				msm6242Write(&board.calendar, (at & 15) + i, (uint8_t) (data >> (24 - 8 * i)));
			}
		}
	} else if (at == 0x01800000) {
		countryWrite((uint8_t) (data >> 24));
	}
}

static const struct ArcSh2Bus bus = { busRead, busWrite, event, true };

// --- Loading ---

static void stateLoaded(void) {
	arcSh2Loaded(&board.cpu);
	arcStreamLoaded(&notes);
	ymz280bLoaded(&sound);
	msm6242Loaded(&board.calendar);
	hw.oldColors[0] = hw.oldColors[1] = true;
	for (unsigned i = 0; i < TIMERS - 1; i++) {
		board.next[i] = board.next[i] < -LATE_MOST || board.next[i] > period(i) ? period(i) : board.next[i];
	}
	irqSet();
}

static bool load(char* problem, size_t size) {
	static const char* const tags[3] = { "400000", "400004", "40000c" };
	static const char* const paddles[4] = { "PADDLE.A", "PADDLE.B", "PADDLE.C", "PADDLE.D" };
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory *const program = arcMemory("maincpu"), *const game = arcMemory("game");
	const struct ArcMemory *const tiles = arcMemory("tiles0"), *const second = arcMemory("tiles1"), *const packed = arcMemory("spritegen"), *const samples = arcMemory("ymz");
	memset(&hw, 0, sizeof(hw));
	if (strncmp(set->machine, "skns", 4) || !set->machine[4] || !program || program->size < SYSTEM || !game || !tiles || !second || !packed || !samples) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.country = (char) (set->machine[4] - 'a' + 'A');
	for (unsigned i = 0; i < 3; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.paddles[i] = arcPort(paddles[i]);
	}
	hw.tiles.data = tiles->data, hw.tiles.size = (uint32_t) tiles->size, hw.tileRamSize = (uint32_t) second->size;
	hw.sprites = (struct RleWiring) { .rom = packed->data, .size = (uint32_t) packed->size, .low = 1 };
	for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		if (!strcmp(set->init, places[i].init)) {
			hw.sprites.right = places[i].right, hw.sprites.down = places[i].down;
		}
	}
	hw.samples = (struct Ymz280bRom) { samples->data, (uint32_t) samples->size, NULL };
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(game->data, game->size);

	arcSh2Load(&bus);
	arcSh2Map(0, program->data, SYSTEM, ARC_SH2_ROM);
	arcSh2Map(GAME_AT, game->data, (uint32_t) game->size, ARC_SH2_ROM);
	arcSh2Map(TILES_AT, board.tileRam, TILE_RAM, ARC_SH2_DATA);
	arcSh2Map(RAM_AT, board.ram, RAM, ARC_SH2_RAM);
	arcSh2Start();

	memset(board.kept, 0xFF, sizeof(board.kept));
	arcKept = (struct ArcKept) { (uint8_t*) board.kept, sizeof(board.kept) };
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike ? RATE_MAME / 10000.0 : (double) SOUND_CRYSTAL / (LINE * LINES);
	arcOutput.soundRate = SOUND_CRYSTAL / 2.0 / YMZ280B_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), RAM_AT };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x10000, RAM_AT };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x02500000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.scroll, 0x2000, 0x02600000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0x02A40000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.sprite, sizeof(board.sprite), 0x02000000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.spriteRegister, sizeof(board.spriteRegister), 0x02100000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.mapRegister, sizeof(board.mapRegister), 0x02400000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.colorRegister, sizeof(board.colorRegister), 0x02A00000 };
	arcStatePart(&sprites, sizeof(sprites), NULL);
	arcStatePart(&sound, sizeof(sound), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	static uint16_t kept[sizeof(board.kept) / 2];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memset(&sprites, 0, sizeof(sprites));
	memcpy(board.kept, kept, sizeof(kept));
	uint32_t const crystal = arcMameLike ? CRYSTAL_MAME : CRYSTAL;
	board.frames = arcMameLike ? (struct ArcClock) { .hertz = (uint64_t) CRYSTAL_MAME * 10000, .base = RATE_MAME }
		: (struct ArcClock) { .hertz = (uint64_t) LINE * LINES * CRYSTAL, .base = SOUND_CRYSTAL };
	board.sound = (struct ArcClock) { .hertz = SOUND_CRYSTAL, .base = 2 * (uint64_t) crystal };
	for (unsigned i = 0; i < TIMERS - 1; i++) {
		board.next[i] = period(i);
	}
	board.next[FIRST_LINE] = INT64_MAX;
	board.random = 0x9D14ABD7;
	board.locked = hw.country != 'A';
	hw.oldColors[0] = hw.oldColors[1] = true;
	msm6242Power(&board.calendar, arcTime());
	ymz280bPower(&sound);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, YMZ280B_GAIN);
	arcSh2Power(&board.cpu);
	irqSet();
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

// From one blank to the next. At a blank the picture is made from what the memories hold, with the sprites that were drawn since the one before.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const cycles = arcCycles(&board.frames, 1);
	board.asked |= board.late ? 0 : 1u << VBLANK;
	board.late = 0;
	board.next[FIRST_LINE] = arcMameLike ? (cycles * (LINES_MAME - HEIGHT) + LINES_MAME - 1) / LINES_MAME : LINES_TIME(LINES - HEIGHT);
	if (!arcMameLike && board.next[EACH_LINE] > 0) {  // (a frame begins with a line)
		board.next[EACH_LINE] = period(EACH_LINE);
	}
	irqSet();
	arcSh2Event(nextTimer());
	arcSh2Run(&board.cpu, cycles);
	soundTo(cycles);
	draw();
	rleDraw(&sprites, &hw.sprites, board.sprite, sizeof(board.sprite) / 2 / RLE_SPRITE_WORDS, board.spriteRegister);

	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	ymz280bFrame(&sound, arcCycles(&board.sound, (uint64_t) cycles));
	arcClockFrame(&board.sound, (uint64_t) cycles);
	arcClockFrame(&board.frames, 1);
	arcSh2Frame(&board.cpu, cycles);
	msm6242Run(&board.calendar, (uint32_t) cycles, arcMameLike ? CRYSTAL_MAME : CRYSTAL);
	for (unsigned i = 0; i < TIMERS - 1; i++) {
		board.next[i] -= cycles;
	}
}

static void mode(void) {
	arcSh2Mode();
}

const struct ArcBoard sknsBoard = { "Kaneko's Super Nova System", load, unload, power, frame, mode };
