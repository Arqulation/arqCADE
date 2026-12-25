/* Copyright (c) Nicola Salmoria, Vas Crabb
 * Copyright (c) Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dooyong/dooyong.cpp and dooyong_tilemap.cpp (BSD-3-Clause). */

// Dooyong's boards of 1990 to 1996: a Z80 or a 68000, one to four maps whose tiles are listed in ROMs, a map of text in RAM, sprites that are shown
// a frame late, and a Z80 with two YM2203s or a YM2151 and an MSM6295.

#include "dooyong.h"
#include "dots.h"
#include "../tiles.h"
#include "blank.h"
#include "side.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, LEFT = 64, SIDE_X = 512, SIDE_Y = 256,
	LINE = 1000, HERTZ = 60 * SIDE_Y * LINE,                 // (nobody has measured these boards' pictures: 60 a second is a guess)
	BANK = 0x4000, TEXT = 0x1000, LIST = 0x1000, COLORS = 0x800, PLAIN_COLORS = 0x400,
	MAPS = 4, NONE = 0xFFFF, CLEAR_PEN = 15,
	SPRITE_THERE = 0x8000, SPRITE_BEHIND = 0x4000,           // (behind the maps of the front too, not the text alone)
	LAST_WORDS = -0x4000,
};
enum Kind { LASTDAY, GULFSTRM, POLLUX, BLUEHAWK, FLYTIGER, PRIMELLA, RSHARK, POPBINGO };
enum { BACK, BACK2, FRONT, FRONT2 };                         // the maps
enum { DSWA, DSWB, P1, P2, SYSTEM, PORTS };                  // for a 68000: DSW and the players together

struct Source {
	const char *tiles, *map;     // the memories; the same for those that have both in one
	int32_t first, words;        // where in it the map is, or from its end on (0 words: all of it)
	uint16_t color;
	int32_t colors;              // where in "tmap_hi" each tile's color is
	bool clear;                  // pen 15 is
};
static const struct Machine {
	const char* name;
	uint8_t kind;
	uint32_t hertz, soundHertz;
	uint32_t ram, io;
	uint16_t text, list, color;  // the first Z80's; a 68000 has its sprites' list in its RAM
	uint16_t in[PORTS];          // from `io` on
	uint16_t bank, control, latch, map[MAPS];
} machines[] = {
	{ "lastday", LASTDAY, 8000000, 4000000, 0xE000, 0xC000, 0xD000, 0xF000, 0xC800, { 0x13, 0x14, 0x11, 0x12, 0x10 }, 0x11, 0x10, 0x12, { 0x00, NONE, 0x08, NONE } },
	{ "gulfstrm", GULFSTRM, 8000000, 8000000, 0xC000, 0xF000, 0xE000, 0xD000, 0xF800, { 0, 1, 3, 2, 4 }, 0x00, 0x08, 0x10, { 0x18, NONE, 0x20, NONE } },
	{ "pollux", POLLUX, 8000000, 4000000, 0xC000, 0xF000, 0xE000, 0xD000, 0xF800, { 0, 1, 2, 3, 4 }, 0x00, 0x08, 0x10, { 0x18, NONE, 0x20, NONE } },
	{ "bluehawk", BLUEHAWK, 8000000, 4000000, 0xF000, 0xC000, 0xD000, 0xE000, 0xC800, { 0, 1, 2, 3, 4 }, 0x08, 0x00, 0x10, { 0x40, NONE, 0x48, 0x18 } },
	{ "flytiger", FLYTIGER, 8000000, 4000000, 0xD000, 0xE000, 0xF000, 0xC000, 0xE800, { 6, 8, 0, 2, 4 }, 0x00, 0x10, 0x20, { 0x30, NONE, 0x40, NONE } },
	{ "primella", PRIMELLA, 8000000, 4000000, 0xC000, 0xF800, 0xE000, 0, 0xF000, { 0x00, 0x10, 0x20, 0x30, 0x40 }, NONE, 0x00, 0x10, { 0x400, NONE, 0x408, NONE } },
	{ "rshark", RSHARK, 8000000, 4000000, 0x040000, 0x0C0000, 0, 0, 0, { 2, NONE, 4, NONE, 6 }, NONE, 0x14, 0x12, { 0x4000, 0x4010, 0xC000, 0xC010 } },
	{ "superx", RSHARK, 8000000, 4000000, 0x0D0000, 0x080000, 0, 0, 0, { 2, NONE, 4, NONE, 6 }, NONE, 0x14, 0x12, { 0x4000, 0x4010, 0xC000, 0xC010 } },
	{ "popbingo", POPBINGO, 10000000, 4000000, 0x040000, 0x0C0000, 0, 0, 0, { 2, NONE, 4, NONE, 6 }, NONE, 0x14, 0x12, { 0x4000, 0x4010, NONE, NONE } },
};
static const struct Source sources[][MAPS] = {
	[LASTDAY] = { [BACK] = { "bg0", "bg0_tmap", 0, 0, 768, 0, false }, [FRONT] = { "fg0", "fg0_tmap", 0, 0, 512, 0, true } },
	[GULFSTRM] = { [BACK] = { "bg0", "bg0_tmap", 0, 0, 768, 0, false }, [FRONT] = { "fg0", "fg0_tmap", 0, 0, 512, 0, true } },
	[POLLUX] = { [BACK] = { "bg0", "bg0_tmap", 0, 0, 768, 0, false }, [FRONT] = { "fg0", "fg0_tmap", 0, 0, 512, 0, true } },
	[BLUEHAWK] = { [BACK] = { "bg0", "bg0", LAST_WORDS, 0x4000, 768, 0, false }, [FRONT] = { "fg0", "fg0", LAST_WORDS, 0x4000, 512, 0, true },
		[FRONT2] = { "fg1", "fg1", LAST_WORDS, 0x4000, 0, 0, true } },
	[FLYTIGER] = { [BACK] = { "bg0", "bg0", LAST_WORDS, 0x4000, 768, 0, true }, [FRONT] = { "fg0", "fg0", LAST_WORDS, 0x4000, 512, 0, true } },
	[PRIMELLA] = { [BACK] = { "bg0", "bg0", LAST_WORDS, 0x4000, 768, 0, false }, [FRONT] = { "fg0", "fg0", LAST_WORDS, 0x4000, 512, 0, true } },
	[RSHARK] = { [BACK] = { "bg0", "bg0", 0, 0x20000, 1024, 0x60000, false }, [BACK2] = { "bg1", "bg1", 0, 0x20000, 768, 0x40000, true },
		[FRONT] = { "fg0", "fg0", 0, 0x20000, 512, 0x20000, true }, [FRONT2] = { "fg1", "fg1", 0, 0x20000, 256, 0x00000, true } },
	[POPBINGO] = { [BACK] = { "bg0", "bg0", 0, 0x4000, 0, 0, false }, [BACK2] = { "bg1", "bg1", 0, 0x4000, 0, 0, false } },
};

static struct {
	const struct Machine* m;
	struct BlankPort ports[PORTS];
	const uint8_t* rom;
	struct ArcTiles text, sprites;
	struct Map {
		struct ArcTiles tiles;
		const uint8_t *cells, *colors;
		uint32_t mask;
		uint16_t rows;
	} maps[MAPS];
	unsigned banks;
	int height, top;
	bool big;                                                // a 68000
} hw;
static struct {
	struct ArcZ80 z80;
	struct Arc68k m68;
	struct ArcClock clock;
	uint16_t ram[0x8000];                                    // a Z80 has its bytes at the start
	uint8_t text[TEXT], list[LIST];
	uint16_t color[COLORS], taken[LIST / 2];
	uint8_t map[MAPS][8];                                    // each one's registers
	uint8_t asks[2];                                         // the 68000's two interrupts, 5 and 6
	uint8_t bank, control;
	uint8_t late;
	uint8_t spare[3];
} board;
static struct ArcZ80Bus bus;
static struct Arc68kBus bigBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, hw.big ? arc68kNow() : arcZ80Now());
}

// A port of the program's; gulfstrm's and pollux's have the blank in it, which MAME lets last for 2.5 ms
static uint32_t portRead(unsigned i) {
	uint64_t const blank = arcMameLike ? HERTZ / 400 : (SIDE_Y - arcOutput.height) * LINE;
	return hw.ports[i].mask ? blankRead(&hw.ports[i], nowTicks() < blank) : *hw.ports[i].value;
}

// What the control register says: each kind of board has its bits elsewhere
static bool turned(void) {
	switch (hw.m->kind) {
	case LASTDAY: return board.control & 0x40;
	case BLUEHAWK: return board.control;
	case PRIMELLA: return board.control & 0x10;
	default: return board.control & 0x01;
	}
}

static unsigned colorBank(void) {
	return hw.m->kind == POLLUX ? board.control >> 1 & 1 : hw.m->kind == FLYTIGER ? board.control >> 3 & 1 : 0;
}

// --- The first Z80 ---

static void z80Map(void) {
	uint8_t* const color = (uint8_t*) (board.color + colorBank() * PLAIN_COLORS);
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.rom + (board.bank & (hw.banks - 1)) * BANK, NULL);
	arcZ80Map(&bus, hw.m->color, hw.m->color + 0x7FF, color, color);
}

static uint8_t readOther(uint16_t address) {
	uint16_t const at = (uint16_t) (address - hw.m->io);
	for (unsigned i = 0; i < PORTS; i++) {
		if (at == hw.m->in[i]) {
			return (uint8_t) portRead(i);
		}
	}
	return 0;
}

static void controlWrite(uint16_t at, uint8_t data) {
	const struct Machine* const m = hw.m;
	for (unsigned i = 0; i < MAPS; i++) {
		if (m->map[i] != NONE && (uint16_t) (at - m->map[i]) < 8) {
			board.map[i][at - m->map[i]] = data;
			return;
		}
	}
	if (at == m->control) {
		board.control = data;
		board.bank = m->kind == PRIMELLA ? data & 7 : board.bank;
	} else if (at == m->bank) {
		board.bank = data & 7;
	} else if (at == m->latch) {
		sideCommand(nowTicks(), data);
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	controlWrite((uint16_t) (address - hw.m->io), data);
	z80Map();
}

static void acknowledge(void) {
	board.z80.irq = 0;
}

// --- The 68000 ---

static void bigAskSet(void) {
	arc68kIrq(&board.m68, board.asks[1] ? 6 : board.asks[0] ? 5 : 0);
}

static void bigAcknowledge(int level) {
	board.asks[level == 6] = 0;
	bigAskSet();
}

static uint16_t bigRead(uint32_t address, uint16_t mask) {
	uint32_t const at = (address & 0xFFFFF) - hw.m->io;
	(void) mask;
	for (unsigned i = 0; i < PORTS; i++) {
		if (at == hw.m->in[i]) {
			return (uint16_t) portRead(i);
		}
	}
	return 0;
}

static void bigWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = (address & 0xFFFFF) - hw.m->io;
	if (at - 0x8000 < 2 * COLORS) {
		uint16_t* const color = &board.color[(at - 0x8000) / 2];
		*color = (uint16_t) ((*color & ~mask) | (data & mask));
	} else if (at < 0x10000 && mask & 0xFF) {
		uint16_t const registers = at & 0x4000 ? (uint16_t) ((at & 0xFFF0) | (at & 0xF) >> 1) : (uint16_t) at;
		if (!(at & 0x4000) || !(at & 0xFE0)) {
			controlWrite(registers, (uint8_t) data);
		}
	}
}

// --- The Z80 for the sound ---

static uint8_t soundRead(uint16_t address) {
	switch (address) {
	case 0xC800: case 0xF800: return hw.m->kind <= GULFSTRM || address == 0xF800 ? sideTake() : 0;
	case 0xF000: case 0xF001: case 0xF002: case 0xF003: return sideChipRead(sideNow(), address >> 1 & 1, address & 1);
	case 0xF802: case 0xF803: case 0xF804: case 0xF805: return hw.m->kind == POLLUX ? sideChipRead(sideNow(), address >= 0xF804, address & 1) : 0;
	case 0xF808: case 0xF809: return hw.m->kind == POLLUX ? 0 : sideChipRead(sideNow(), 0, address & 1);
	case 0xF80A: return hw.m->kind == POLLUX ? 0 : sideOkiRead(sideNow(), 0);
	default: return 0;
	}
}

static void soundWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xF000: case 0xF001: case 0xF002: case 0xF003: sideChipWrite(sideNow(), address >> 1 & 1, address & 1, data); break;
	case 0xF802: case 0xF803: case 0xF804: case 0xF805:
		if (hw.m->kind == POLLUX) {
			sideChipWrite(sideNow(), address >= 0xF804, address & 1, data);
		}
		break;
	case 0xF808: case 0xF809:
		if (hw.m->kind != POLLUX) {
			sideChipWrite(sideNow(), 0, address & 1, data);
		}
		break;
	case 0xF80A:
		if (hw.m->kind != POLLUX) {
			sideOkiWrite(sideNow(), 0, data);
		}
		break;
	default: break;
	}
}

static uint8_t nothingThere(unsigned n, unsigned port) {     // (the programs read the first port all the time and keep what they get)
	(void) n, (void) port;
	return 0;
}

// --- The picture ---

static void mapLine(unsigned n, int line, uint8_t code, uint16_t* dots, uint8_t* front) {
	const struct Map* const m = &hw.maps[n];
	const uint8_t* const r = board.map[n];
	const struct Source* const s = &sources[hw.m->kind][n];
	if (r[6] & 0x10) {
		return;
	}
	unsigned const side = m->tiles.width, y = ((unsigned) line + (r[3] | (unsigned) r[4] << 8)) % (m->rows * side);
	uint16_t const base = (uint16_t) (s->color + colorBank() * PLAIN_COLORS);
	uint32_t x = LEFT + r[0] + r[1] * 256u;
	for (int i = 0; i < WIDTH;) {
		uint32_t const at = (x / side * m->rows + y / side) & m->mask;
		unsigned const cell = (unsigned) m->cells[2 * at] << 8 | m->cells[2 * at + 1];
		unsigned tile, color = 0, turn;
		if (r[6] & 0x20) {
			tile = (cell >> 15) << 9 | (cell & 0x1FF), color = cell >> 11 & 15, turn = cell >> 9 & 3;
		} else {
			tile = cell & (hw.m->kind == RSHARK ? 0x1FFF : hw.m->kind == POPBINGO ? 0x7FF : 0x3FF), turn = cell >> 14;
			color = cell >> 10 & 15;
		}
		color = hw.m->kind == RSHARK ? m->colors[at] & 15u : hw.m->kind == POPBINGO ? 0 : color;
		const uint8_t* const from = m->tiles.dots + (tile % m->tiles.count * side + (turn & 2 ? side - 1 - y % side : y % side)) * side;
		unsigned in = x % side;
		for (; in + 8 <= side && i + 8 <= WIDTH; in += 8, x += 8, i += 8) {
			Dots const d = dotsTurned(from + (turn & 1 ? side - 8 - in : in), turn & 1);
			Dots const seen = s->clear ? (Dots) (d != CLEAR_PEN) : ~(Dots) { 0 };
			dotsStore(dots + i, dotsPick(seen, d + (uint16_t) (base + color * 16), dotsLoad(dots + i)));
			dotsMark(front + i, seen & code);
		}
		for (; in < side && i < WIDTH; in++, x++, i++) {
			uint8_t const dot = from[turn & 1 ? side - 1 - in : in];
			if (dot != CLEAR_PEN || !s->clear) {
				dots[i] = (uint16_t) (base + color * 16 + dot);
				front[i] |= code;
			}
		}
	}
}

static void textLine(int line, uint8_t code, uint16_t* dots, uint8_t* front) {
	bool const pairs = hw.m->kind == BLUEHAWK || hw.m->kind == PRIMELLA;  // of bytes; the others have all the low ones first
	unsigned const y = (unsigned) line & (SIDE_Y - 1);
	for (int i = 0; i < WIDTH; i += 8) {
		unsigned const at = (unsigned) (LEFT + i) / 8 * 32 + y / 8;
		unsigned const cell = pairs ? board.text[2 * at] | (unsigned) board.text[2 * at + 1] << 8 : board.text[at] | (unsigned) board.text[at + 0x800] << 8;
		const uint8_t* const from = hw.text.dots + ((cell & 0xFFF) % hw.text.count * 8 + y % 8) * 8;
		for (int x = 0; x < 8; x++) {
			if (from[x] != CLEAR_PEN) {
				dots[i + x] = (uint16_t) (colorBank() * PLAIN_COLORS + (cell >> 12) * 16 + from[x]);
				front[i + x] |= code;
			}
		}
	}
}

// The first one drawn at a dot stays.
static void spriteDraw(uint16_t (*dots)[WIDTH], unsigned tile, unsigned color, bool flipX, bool flipY, int left, int top) {
	const uint8_t* const from = hw.sprites.dots + tile % hw.sprites.count * 256;
	uint16_t const base = (uint16_t) (SPRITE_THERE | (color == 0 || color == 15 ? SPRITE_BEHIND : 0) | ((hw.big ? 0 : 256 + colorBank() * PLAIN_COLORS) + color * 16));
	left -= LEFT, top -= hw.top;
	for (int y = top < 0 ? -top : 0; y < 16 && top + y < hw.height; y++) {
		uint16_t* const out = dots[top + y];
		const uint8_t* const row = from + (flipY ? 15 - y : y) * 16;
		for (int x = left < 0 ? -left : 0; x < 16 && left + x < WIDTH; x++) {
			uint8_t const dot = row[flipX ? 15 - x : x];
			if (dot != CLEAR_PEN && !out[left + x]) {
				out[left + x] = (uint16_t) (base + dot);
			}
		}
	}
}

static void spritesDraw(uint16_t (*dots)[WIDTH], bool turn) {
	const uint8_t* const list = (const uint8_t*) board.taken;
	uint8_t const kind = hw.m->kind;
	for (unsigned at = 0; at < LIST; at += 32) {
		const uint8_t* const s = list + at;
		uint8_t const more = kind == LASTDAY ? 0 : s[0x1C];
		int const tall = kind >= POLLUX ? more >> 4 & 7 : 0;
		unsigned const tile = (s[0] | (s[1] & 0xE0u) << 3 | (more & 1u) << 11) & ~(unsigned) tall;
		bool flipX = kind >= POLLUX && more & 8, flipY = kind >= POLLUX && more & 4;
		int x = s[3] | (s[1] & 0x10) << 4, y = s[2];
		y += kind == BLUEHAWK ? 6 - (more & 2 ? 0 : 256) : kind == FLYTIGER && more & 2 ? -256 : 0;
		if (turn) {
			x = 498 - x, y = 240 - 16 * tall - y, flipX = !flipX, flipY = !flipY;
		}
		for (int i = 0; i <= tall; i++) {
			spriteDraw(dots, tile + (unsigned) i, s[1] & 15, flipX, flipY, x, y + 16 * (flipY ? tall - i : i));
		}
	}
}

static void bigSpritesDraw(uint16_t (*dots)[WIDTH], bool turn) {
	for (int at = LIST / 2 - 8; at >= 0; at -= 8) {
		const uint16_t* const s = board.taken + at;
		int const wide = s[1] & 15, tall = s[1] >> 4 & 15;
		unsigned tile = s[3];
		int x = s[4] & 0x1FF, y = (s[6] & 0x1FF) - (s[6] & 0x100 ? 0x200 : 0);
		if (!(s[0] & 1)) {
			continue;
		}
		if (turn) {
			x = 498 - 16 * wide - x, y = 240 - 16 * tall - y;
		}
		for (int row = 0; row <= tall; row++) {
			for (int column = 0; column <= wide; column++, tile++) {
				spriteDraw(dots, tile, s[7] & 15, turn, turn, x + 16 * (turn ? wide - column : column), y + 16 * (turn ? tall - row : row));
			}
		}
	}
}

static void layersLine(int line, int textLineAt, uint16_t* dots, uint8_t* front) {
	bool const second = board.control & 0x10;                // (flytiger: the maps change places; the 68000's boards: the second one is a front one)
	switch (hw.m->kind) {
	case FLYTIGER:
		mapLine(second ? FRONT : BACK, line, 1, dots, front);
		mapLine(second ? BACK : FRONT, line, 2, dots, front);
		textLine(textLineAt, 4, dots, front);
		break;
	case PRIMELLA:
		mapLine(BACK, line, 1, dots, front);
		if (board.control & 0x08) {
			textLine(textLineAt, 4, dots, front);
		}
		mapLine(FRONT, line, 2, dots, front);
		if (!(board.control & 0x08)) {
			textLine(textLineAt, 4, dots, front);
		}
		break;
	case RSHARK:
		mapLine(BACK, line, 1, dots, front);
		mapLine(BACK2, line, second ? 2 : 1, dots, front);
		mapLine(FRONT, line, 2, dots, front);
		mapLine(FRONT2, line, 2, dots, front);
		break;
	case POPBINGO: {                                         // each dot's color is made of both
		uint16_t other[WIDTH] = { 0 };
		mapLine(BACK, line, 1, dots, front);
		mapLine(BACK2, line, 1, other, front);
		for (int x = 0; x < WIDTH; x++) {
			dots[x] = board.map[BACK][6] & board.map[BACK2][6] & 0x10 ? COLORS : (uint16_t) (0x100 | dots[x] % 16 << 4 | other[x]);
		}
		break;
	}
	default:
		mapLine(BACK, line, 1, dots, front);
		mapLine(FRONT, line, 2, dots, front);
		if (hw.m->kind == BLUEHAWK) {
			mapLine(FRONT2, line, 4, dots, front);
		}
		textLine(textLineAt, 4, dots, front);
		break;
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t sprites[SIDE_Y][WIDTH];
	uint32_t colors[COLORS + 1];
	bool const turn = turned();
	for (unsigned i = 0; i < COLORS; i++) {
		uint16_t const x = board.color[i];
		uint32_t const red = x >> 10 & 31, green = x >> 5 & 31, blue = x & 31;
		colors[i] = hw.m->kind == LASTDAY ? ((x & 0xFu) << 16 | (x & 0xF0u) << 4 | (x & 0xF00u) >> 8) * 0x11
			: (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	colors[COLORS] = 0;
	memset(sprites, 0, sizeof(sprites));
	if (hw.big) {
		bigSpritesDraw(sprites, turn);
	} else if (hw.m->list && !(hw.m->kind == LASTDAY && board.control & 0x10)) {
		spritesDraw(sprites, turn);
	}
	for (int y = 0; y < hw.height; y++) {
		uint16_t dots[WIDTH];
		uint8_t front[WIDTH] = { 0 };
		uint32_t* const out = arcPicture + y * WIDTH;
		int const line = turn ? SIDE_Y - 1 - (hw.top + y) : hw.top + y;
		for (int x = 0; x < WIDTH; x++) {
			dots[x] = COLORS;
		}
		layersLine(line, hw.m->kind <= GULFSTRM ? line + (turn ? -8 : 8) : line, dots, front);
		for (int x = 0; x < WIDTH; x++) {
			int const from = turn ? WIDTH - 1 - x : x;
			uint16_t const sprite = sprites[y][x];
			bool const seen = sprite && !(front[from] & (sprite & SPRITE_BEHIND ? 6 : 4));
			out[x] = colors[seen ? sprite & (COLORS - 1) : dots[from]];
		}
	}
}

// --- Loading ---

static bool spriteTiles(void) {
	const struct ArcMemory* const from = arcMemory("sprite");
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 16 * 16 * 4 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = hw.big ? i % 8 * 4 + i / 8 * 512 : i % 4 + i / 4 % 2 * 16 + i / 8 * 512;
		l.y[i] = i * 32;
		l.plane[i % 4] = hw.big ? i % 4 : i % 4 * 4;
	}
	l.count = from ? (uint32_t) (from->size / 128) : 0;
	return arcTilesLoad(&hw.sprites, from, &l);
}

static bool textTiles(void) {
	const struct ArcMemory* const from = arcMemory("tx");
	bool const packed = hw.m->kind == BLUEHAWK || hw.m->kind == PRIMELLA;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .step = packed ? 256 : 128 };
	uint32_t const half = from ? (uint32_t) from->size * 4 : 0;
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = packed ? i * 4 : i % 4 + i / 4 * 8;
		l.y[i] = i * (packed ? 32 : 16);
	}
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = packed ? i : i % 2 * 4 + i / 2 * half;
	}
	l.count = from ? (uint32_t) (from->size / 32) : 0;
	return arcTilesLoad(&hw.text, from, &l);
}

static bool mapLoad(unsigned n) {
	const struct Source* const s = &sources[hw.m->kind][n];
	struct Map* const m = &hw.maps[n];
	unsigned const side = hw.m->kind == RSHARK ? 16 : 32;
	if (!s->tiles) {
		return true;
	}
	const struct ArcMemory *const from = arcMemory(s->tiles), *const cells = arcMemory(s->map), *const colors = arcMemory("tmap_hi");
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side * 4, .plane = { 0, 4, 8, 12 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i % 4 + i / 4 % 2 * 16 + i / 8 * side * 32;
		l.y[i] = i * 32;
	}
	l.count = from ? (uint32_t) (from->size / (side * side / 2)) : 0;
	uint32_t const all = cells ? (uint32_t) (cells->size / 2) : 0, words = s->words ? (uint32_t) s->words : all;
	uint32_t const first = s->first < 0 ? all - words : (uint32_t) s->first;
	if (!words || words & (words - 1) || first + words > all || (hw.m->kind == RSHARK && (!colors || colors->size < (uint32_t) s->colors + words))) {
		return false;
	}
	m->cells = cells->data + 2 * first, m->mask = words - 1, m->rows = (uint16_t) (hw.m->kind == RSHARK ? 32 : 8);
	m->colors = colors ? colors->data + s->colors : NULL;
	return arcTilesLoad(&m->tiles, from, &l);
}

static bool z80Load(void) {
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct Machine* const m = hw.m;
	if (!rom || rom->size < 0x8000 || !textTiles()) {
		return false;
	}
	hw.rom = rom->data;
	for (hw.banks = 8; hw.banks * BANK > rom->size; hw.banks /= 2) {
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.rom, NULL);
	arcZ80Map(&bus, (uint16_t) m->ram, (uint16_t) (m->ram + (m->kind == PRIMELLA ? 0x13FF : 0xFFF)), board.ram, board.ram);
	arcZ80Map(&bus, m->text, m->text + (TEXT - 1), board.text, board.text);
	if (m->list) {
		arcZ80Map(&bus, m->list, (uint16_t) (m->list + (LIST - 1)), board.list, board.list);
	}
	return true;
}

static bool bigLoad(void) {
	struct ArcMemory* const rom = arcMemory("maincpu");
	if (!rom || rom->size < 0x40000) {
		return false;
	}
	arcWordsToHost(rom->data, rom->size);
	memset(&bigBus, 0, sizeof(bigBus));
	bigBus.readOther = bigRead, bigBus.writeOther = bigWrite, bigBus.acknowledge = bigAcknowledge;
	for (uint32_t high = 0; high < 0x1000000; high += 0x100000) {  // (its highest four lines are open)
		arc68kMap(&bigBus, high, high + 0x3FFFF, rom->data, NULL);
		arc68kMap(&bigBus, high + hw.m->ram, high + hw.m->ram + 0xFFFF, board.ram, board.ram);
	}
	return true;
}

static bool soundLoad(void) {
	struct Side with = { .ticks = HERTZ, .hertz = hw.m->soundHertz, .latch = SIDE_PLAIN };
	const struct ArcMemory* const rom = arcMemory("audiocpu");
	if (hw.m->kind <= POLLUX) {
		with.chip = SIDE_2203, with.chips = with.asks = 2, with.chipHertz = hw.m->kind == LASTDAY ? 4000000 : 1500000;
		with.gain = with.psgGain = 0.40, with.pins = nothingThere;
	} else {
		with.chip = SIDE_2151, with.chips = with.asks = 1, with.chipHertz = hw.m->kind == BLUEHAWK || hw.m->kind == FLYTIGER ? 3579545 : 4000000;
		with.gain = 0.35, with.oki[0] = (struct SideOki) { "oki", 1000000, true, 0.42 };
	}
	if (!rom || rom->size < 0xF000 || !sideLoad(&with)) {
		return false;
	}
	bool const low = hw.m->kind <= GULFSTRM;
	arcZ80Map(&sideBus, 0x0000, low ? 0x7FFF : 0xEFFF, rom->data, NULL);
	arcZ80Map(&sideBus, low ? 0xC000 : 0xF000, low ? 0xC7FF : 0xF7FF, sideRam, sideRam);
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	return true;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.m->hertz * arcCpuPercent / 100, board.clock.base = HERTZ;
}

static void stateLoaded(void) {
	board.clock.rest %= HERTZ;
	clocksSet();
	board.late &= 1, board.bank &= 7, board.asks[0] &= 1, board.asks[1] &= 1;
	if (hw.big) {
		arc68kLoaded(&board.m68);
	} else {
		arcZ80Loaded(&board.z80);
		z80Map();
	}
	sideLoaded();
}

static void unload(void) {
	for (unsigned i = 0; i < MAPS; i++) {
		arcTilesFree(&hw.maps[i].tiles);
	}
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const ports[PORTS] = { "DSWA", "DSWB", "P1", "P2", "SYSTEM" }, *const bigPorts[PORTS] = { "DSW", "DSW", "P1_P2", "P1_P2", "SYSTEM" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(arcGame.set->machine, machines[i].name)) {
			hw.m = &machines[i], hw.big = machines[i].kind >= RSHARK;
		}
	}
	bool good = hw.m && (hw.big ? bigLoad() : z80Load()) && (hw.m->kind == PRIMELLA || spriteTiles()) && soundLoad();
	for (unsigned i = 0; good && i < MAPS; i++) {
		good = mapLoad(i);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.ports[i] = blankPort((hw.big ? bigPorts : ports)[i]);
	}
	hw.top = hw.m->kind == PRIMELLA ? 0 : 8, hw.height = SIDE_Y - 2 * hw.top;
	arcOutput.width = WIDTH, arcOutput.height = hw.height;
	arcOutput.frameRate = (double) HERTZ / LINE / SIDE_Y;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), hw.big ? sizeof(board.ram) : 0x1000, hw.m->ram };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.m->ram };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0 };
	arcWatched[2] = (struct ArcWork) { board.list, sizeof(board.list), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	sidePower();
	if (hw.big) {
		arc68kPower(&board.m68, &bigBus);
	} else {
		arcZ80Power(&board.z80);
		z80Map();
	}
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.clock, ticks);
	if (hw.big) {
		arc68kRun(&board.m68, &bigBus, until);
	} else {
		arcZ80Run(&board.z80, &bus, until);
	}
}

// From one blank's start to the next
static void frame(void) {
	enum { END = SIDE_Y * LINE };
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	memcpy(board.taken, hw.big ? (const void*) (board.ram + 0xD000 / 2) : board.list, sizeof(board.taken));
	if (!board.late) {
		board.z80.irq = 1, board.asks[0] = 1;
	}
	board.late = 0;
	if (hw.big) {
		bigAskSet();
		runTo(END / 2);                                      // (line 120: what asks for this interrupt isn't known)
		board.asks[1] = 1;
		bigAskSet();
	}
	runTo(END);
	unsigned const n = sideFrame(END, sums);
	show();
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.clock, END);
	if (hw.big) {
		arc68kFrame(&board.m68, cycles);
	} else {
		arcZ80Frame(&board.z80, cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard dooyongBoard = { "Dooyong's boards", load, unload, power, frame, mode };
