/* Copyright (c) Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/equites.cpp and alpha/splendor.cpp (BSD-3-Clause). */

// Alpha Denshi's boards of 1984 to 1986: a 68000 with a helper chip that shares a RAM with it (an ALPHA-8201 or a kin of it) and a sound board
// (adsound.h), a map of letters, one of tiles, and sprites. The later ones, splendor, bend the tiles' map by two ROMs, one for the width of each line and
// one for the lines themselves, so that it lies on the ground, and zoom their sprites.

#include "equites.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../alpha8201.h"
#include "../tiles.h"
#include "adsound.h"
#include "../slices.h"

enum {
	TICKS = 6000000, REFRESH = 60, TICKS_FRAME = TICKS / REFRESH, LINES = 256, HELPER_HERTZ = 4000000 / 8 / ALPHA8201_CLOCKS,
	SIDE = 256, MAP_SIDE = 512, CELLS = 32, TILE = 16, BIG = 32, PROMS = 0x500, HUES = 0x100, PENS = 0x280,
};
enum Port { P1_P2, SWITCHES, PORTS };
struct Machine {
	const char* name;
	bool bends;                          // splendor's
	uint32_t hertz;
	uint16_t top, height, restLines;     // the picture, and the lines without one, after which the second interrupt comes
	enum AdSound sound;
	bool kept, asked;                    // gekisou: a battery holds its RAM; a bit that it writes comes back in a port
};
#define EQUITES .hertz = 12000000 / 4, .top = 24, .height = 208, .restLines = 48
static const struct Machine machines[] = {
	{ .name = "equites", EQUITES, .sound = AD_59MC07 },
	{ .name = "gekisou", EQUITES, .sound = AD_59MC07, .kept = true, .asked = true },
	{ .name = "bngotime", EQUITES, .sound = AD_60MC01 },
	{ .name = "splndrbt", .bends = true, .hertz = 24000000 / 4, .top = 32, .height = 192, .restLines = 64, .sound = AD_59MC07 },
};
// How far the trimmer for the MSM5232's clock is turned, as MAME has it from a recording of each game: percent
static const struct { const char* set; unsigned percent; } trimmers[] = {
	{ "equites", 25 }, { "gekisou", 24 }, { "bullfgtr", 33 }, { "kouyakyu", 33 }, { "splndrbt", 28 }, { "hvoltage", 27 },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, helperClock;
	struct Alpha8201 helper;
	uint16_t ram[0x800], map[0x800], sprites[0x100];
	uint8_t letters[0x800];
	uint16_t across, down;               // where the picture is in the tiles' map
	uint8_t backdrop, turned, bank, bit;
	uint8_t asks;                        // for the 68000's interrupts 1 and 2: a bit each
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *helperRom, *widths, *heights;
	struct ArcTiles letters, tiles, sprites;
	uint32_t hues[HUES];
} hw;
static struct Arc68kBus bus;
static uint16_t dots[SIDE * SIDE];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
static uint16_t letterPens[128][4], tilePens[32][8], spritePens[32][8];  // the letters': the later 64 colors are the same without a clear dot

// --- The helper, the interrupts and the latch ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void helperTo(uint64_t ticks) {
	alpha8201Run(&board.helper, hw.helperRom, arcCycles(&board.helperClock, ticks));
}

static void ask(uint8_t asks) {
	board.asks = asks;
	arc68kIrq(&board.cpu, asks & 2 ? 2 : asks & 1);
}

static void taken(int level) {
	ask((uint8_t) (board.asks & ~level));
}

static uint8_t* shared(uint32_t a) {
	helperTo(nowTicks());
	return &board.helper.shared[a >> 1 & (ALPHA8201_SHARED - 1)];
}

// An addressable latch: address lines 14 to 16 say which output, line 17 is its new level.
static void latchWrite(uint32_t a) {
	enum { TURNED, GO, BUS, BANK };
	unsigned const which = (a >> 14 & 7) - !hw.machine->bends;  // (equites' boards begin at the second)
	bool const on = a >> 17 & 1;
	switch (which) {
	case TURNED: board.turned = on; break;
	case GO: case BUS:
		helperTo(nowTicks());
		if (which == GO) {
			alpha8201Go(&board.helper, on);
		} else {
			alpha8201Bus(&board.helper, !on);
		}
		break;
	case BANK: board.bank = hw.machine->bends && on; break;
	default: break;
	}
}

// --- The 68000's bus ---

static uint16_t lower(uint8_t data) {
	return (uint16_t) (0xFF00 | data);
}

static uint16_t readFlat(uint32_t a, uint16_t mask) {
	uint16_t data = 0xFFFF;
	(void) mask;
	if (a >> 12 == 0x080) {
		data = lower(board.letters[a >> 1 & 0x7FF]);
	} else if (a >= 0x100000 && a < 0x100200) {
		uint16_t const word = board.sprites[(a & 0x1FF) >> 1];
		data = a < 0x100002 && word == 0x5555 ? 0 : word;  // (the first word isn't kept: a program tests it so)
	} else if (a >= 0x140000 && a < 0x140800) {
		data = lower(*shared(a));
	} else if (a >> 1 == 0x180000 >> 1) {
		data = (uint16_t) *hw.port[SWITCHES];
		data = hw.machine->asked ? (uint16_t) ((data & 0x7FFF) | board.bit << 15) : data;
	} else if (a >> 1 == 0x1C0000 >> 1) {
		data = (uint16_t) *hw.port[P1_P2];
	}
	return data;
}

static void writeFlat(uint32_t a, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF, high = mask & 0xFF00;
	if (a >> 12 == 0x080 && low) {
		board.letters[a >> 1 & 0x7FF] = (uint8_t) data;
	} else if (a >= 0x100000 && a < 0x100200) {
		uint16_t* const word = &board.sprites[(a & 0x1FF) >> 1];
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	} else if (a >= 0x140000 && a < 0x140800 && low) {
		*shared(a) = (uint8_t) data;
	} else if ((a & ~0x3C001u) == 0x180000) {
		if (high) {
			latchWrite(a);
		}
		if (low && a >> 1 == 0x180000 >> 1) {
			adSoundLatch(nowTicks(), (uint8_t) data);
		}
	} else if (a >> 1 == 0x1C0000 >> 1) {
		board.down = low ? data & 0xFF : board.down, board.across = high ? data >> 8 : board.across;
	} else if (a >> 1 == 0x380000 >> 1 && high) {
		board.backdrop = (uint8_t) (data >> 8);
	} else if ((a & ~0x20001u) == 0x580000) {
		board.bit = a >> 17 & 1;
	}
}

static uint16_t readBent(uint32_t a, uint16_t mask) {
	uint16_t data = 0xFFFF;
	(void) mask;
	if (a >= 0x200000 && a < 0x202000) {
		data = lower(board.letters[a >> 1 & 0x7FF]);
	} else if (a >= 0x600000 && a < 0x600200) {
		data = board.sprites[(a & 0x1FF) >> 1];
	} else if (a >= 0x180000 && a < 0x180800) {
		data = lower(*shared(a));
	} else if (a >> 1 == 0x080000 >> 1) {
		data = (uint16_t) *hw.port[P1_P2];
	} else if (a >> 1 == 0x0C0000 >> 1) {
		data = (uint16_t) *hw.port[SWITCHES];
	}
	return data;
}

static void writeBent(uint32_t a, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF, high = mask & 0xFF00;
	if (a >= 0x200000 && a < 0x202000 && low) {
		board.letters[a >> 1 & 0x7FF] = (uint8_t) data;
	} else if (a >= 0x600000 && a < 0x600200) {
		uint16_t* const word = &board.sprites[(a & 0x1FF) >> 1];
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	} else if (a >= 0x180000 && a < 0x180800 && low) {
		*shared(a) = (uint8_t) data;
	} else if ((a & ~0x3C001u) == 0x0C0000) {
		if (high && !(a & 0x1C000)) {
			board.backdrop = (uint8_t) (data >> 8);
		}
		if (low) {
			latchWrite(a);
		}
	} else if (a >> 1 == 0x100000 >> 1) {
		board.across = (uint16_t) ((board.across & ~mask) | (data & mask));
	} else if (a >> 1 == 0x1C0000 >> 1) {
		board.down = (uint16_t) ((board.down & ~mask) | (data & mask));
	} else if (a >> 1 == 0x140000 >> 1 && low) {
		adSoundLatch(nowTicks(), (uint8_t) data);
	}
}

// --- The picture ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	enum { OPAQUE = 0x10, NO_CLEAR = 64 };
	const uint8_t* const at = board.letters + 2 * (column * CELLS + row);
	unsigned const color = at[1] & (hw.machine->bends ? 0x3F : 0x1F);
	return (struct ArcCell) { at[0] | (uint32_t) board.bank << 8, letterPens[color + (color & OPAQUE ? NO_CLEAR : 0)], false, false };
}

static struct ArcCell flatCell(unsigned column, unsigned row) {
	uint16_t const data = board.map[row * TILE + column];
	return (struct ArcCell) { data & 0x1FF, tilePens[data >> 12], data & 0x400, data & 0x200 };
}

// Three stretches of the list are sprites, and of each the first is on top.
static void flatSprites(void) {
	static const uint16_t from[3] = { 0, 0x70, 0xD2 }, to[3] = { 0x30, 0x80, 0x100 };
	enum { HIDDEN = 0x800, FLIP_X = 0x400, FLIP_Y = 0x200, LAST = 240, LEFT = 4 };
	for (unsigned part = 0; part < 3; part++) {
		for (int at = to[part] - 2; at >= from[part]; at -= 2) {
			unsigned const place = board.sprites[at], look = board.sprites[at + 1];
			int const x = place >> 8, y = place & 0xFF;
			bool const flipX = (look & FLIP_X ? 1 : 0) == board.turned, flipY = (look & FLIP_Y ? 1 : 0) == board.turned;
			if (!(look & HIDDEN)) {
				arcDraw(&canvas, &hw.sprites, look & 0x1FF, spritePens[(look >> 12) ^ 15], flipX, flipY, (board.turned ? LAST - x : x) - LEFT,
					(board.turned ? LAST - y : y) + 1);
			}
		}
	}
}

static uint16_t mapDot(unsigned x, unsigned y) {
	enum { FLIP_X = 0x400, FLIP_Y = 0x200 };
	unsigned const last = MAP_SIDE - 1, column = (board.turned ? last - x : x) & last, row = (board.turned ? last - y : y) & last;
	unsigned const data = board.map[row / TILE * CELLS + column / TILE];
	unsigned const across = data & FLIP_X ? ~column : column, down = data & FLIP_Y ? ~row : row;
	const uint8_t* const tile = hw.tiles.dots + (size_t) ((data & 0x1FF) % hw.tiles.count) * TILE * TILE;
	return tilePens[data >> 11][tile[down % TILE * TILE + across % TILE]];
}

// Each line of the picture is one of the map's, further from the one before the farther up it is. Of its dots those are left out that a ROM has a 0 for,
// from the middle to both sides alike.
static void bentMap(void) {
	enum { HALF = SIDE / 2, MIDDLE = 128 + 256, LINE_BYTES = SIDE / 8 };
	uint8_t const turn = board.turned ? 0xFF : 0;
	int const across = board.turned ? -board.across - 8 : board.across, down = board.turned ? -board.down : board.down;
	int from = 0;
	for (int y = hw.machine->top; y < SIDE - hw.machine->top; y++) {
		const uint8_t* const shown = hw.widths + (size_t) (y ^ turn) * LINE_BYTES;
		int x = 0;
		for (int i = 0; i < SIDE && x < HALF; i++) {
			if (shown[LINE_BYTES - 1 - i / 8] >> i % 8 & 1) {
				uint16_t const right = mapDot((unsigned) (MIDDLE + across + i) % MAP_SIDE, (unsigned) (from + down) % MAP_SIDE);
				uint16_t const left = mapDot((unsigned) (MIDDLE - 1 + across - i) % MAP_SIDE, (unsigned) (from + down) % MAP_SIDE);
				uint16_t* const line = dots + (size_t) y * SIDE;
				line[HALF + x] = right == ARC_CLEAR ? line[HALF + x] : right;
				line[HALF - 1 - x] = left == ARC_CLEAR ? line[HALF - 1 - x] : left;
				x++;
			}
		}
		from += 1 + hw.heights[y ^ turn];
	}
}

// One of 32 by 32 dots, drawn from its middle line up and down: a ROM has the lines that are left of it at each of its sixteen heights. What there is for
// the width isn't known, so that is spread evenly, as in MAME.
static void bentSprite(const uint16_t* one, const uint16_t* two) {
	const uint8_t* const lines = arcMemory("scale2")->data + 0x100;
	unsigned const high = one[0] >> 8 & 15, wide = two[1] & 15, color = one[1] >> 8 & 31;
	bool const flipX = (one[0] >> 13 & 1) != board.turned, flipY = (one[0] >> 12 & 1) != board.turned;
	const uint8_t* const tile = hw.sprites.dots + (size_t) ((one[0] & 0x7F) % hw.sprites.count) * BIG * BIG;
	int const middle = board.turned ? (two[0] & 0xFF) + 16 : SIDE - ((two[0] & 0xFF) + 16);
	for (unsigned i = 0; i <= high; i++) {
		unsigned const line = lines[high * 16 + 15 - high + i] & 15;
		for (unsigned half = 0; half < 2; half++) {
			int const y = half ? middle + 1 + (int) i : middle - (int) i;
			if (y < hw.machine->top || y >= SIDE - hw.machine->top) {
				continue;
			}
			const uint8_t* const from = tile + (size_t) (flipY != (half != 0) ? 16 + line : 15 - line) * BIG;
			for (unsigned x = 0; x <= 2 * wide; x++) {
				unsigned const column = wide ? (x * 29 + wide) / (2 * wide) + 1 : 16;
				uint16_t const pen = spritePens[color][from[flipX ? 31 - column : column]];
				if (pen != ARC_CLEAR) {
					dots[y * SIDE + (((one[1] & 0xFF) + x) & 0xFF)] = pen;
				}
			}
		}
	}
}

static void lettersDraw(void) {
	arcMap(&canvas, &hw.letters, CELLS, CELLS, hw.machine->bends ? SIDE - 8 : 0, 0, board.turned, board.turned, letterCell);
}

static void show(void) {
	const struct Machine* const m = hw.machine;
	enum { FIRST = 0x3F, END = 0x6F, TURNED_BY = 10 };
	arcCanvasStart(&canvas, board.backdrop);
	if (!m->bends) {
		arcMap(&canvas, &hw.tiles, TILE, TILE, board.across + (board.turned ? SIDE - TURNED_BY : 0u), board.down, board.turned, board.turned, flatCell);
		flatSprites();
		lettersDraw();
	} else {
		bentMap();
		if (board.bank) {
			lettersDraw();
		}
		for (unsigned i = FIRST; i < END; i += 2) {
			bentSprite(board.sprites + i, board.sprites + 0x80 + i);
		}
		if (!board.bank) {
			lettersDraw();
		}
	}
	arcCanvasShow(&canvas, 0, m->top, hw.hues);
}

// --- Loading ---

// Some ROMs have two halves of a byte that belong to different tiles: the upper ones go 2000h further on.
static bool unpacked(struct ArcTiles* tiles, const char* tag, const struct ArcLayout* layout) {
	enum { SIZE = 0x8000, PART = 0x2000 };
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < SIZE) {
		return false;
	}
	struct ArcMemory whole = *from;
	whole.data = malloc(from->size);
	if (!whole.data) {
		return false;
	}
	memcpy(whole.data, from->data, from->size);
	for (unsigned part = 0; part < SIZE; part += 2 * PART) {
		for (unsigned i = part; i < part + PART; i++) {
			whole.data[i + PART] = whole.data[i] >> 4, whole.data[i] &= 15;
		}
	}
	bool const done = arcTilesLoad(tiles, &whole, layout);
	free(whole.data);
	return done;
}

#define FOUR(n) (n) + 3, (n) + 2, (n) + 1, (n)
#define ROWS_16(n, step) (n), (n) + (step), (n) + 2 * (step), (n) + 3 * (step), (n) + 4 * (step), (n) + 5 * (step), (n) + 6 * (step), (n) + 7 * (step), \
	(n) + 8 * (step), (n) + 9 * (step), (n) + 10 * (step), (n) + 11 * (step), (n) + 12 * (step), (n) + 13 * (step), (n) + 14 * (step), (n) + 15 * (step)
static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("gfx1"), *const tiles = arcMemory("gfx2"), *const sprites = arcMemory("gfx3");
	if (!letters || !tiles || !sprites) {
		return false;
	}
	uint32_t const half = (uint32_t) sprites->size * 4, tileHalf = (uint32_t) tiles->size * 4;  // in bits
	struct ArcLayout const letter = { .width = 8, .height = 8, .planes = 2, .count = (uint32_t) letters->size / 16, .step = 16 * 8, .plane = { 0, 4 },
		.x = { FOUR(64), FOUR(0) }, .y = { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout const flat = { .width = TILE, .height = TILE, .planes = 3, .count = (uint32_t) tiles->size / 2 / 64, .step = 64 * 8,
		.plane = { 4, tileHalf, tileHalf + 4 }, .x = { FOUR(128), FOUR(256), FOUR(384), FOUR(0) }, .y = { ROWS_16(0, 8) } };
	struct ArcLayout const small = { .width = 16, .height = 14, .planes = 3, .count = (uint32_t) sprites->size / 2 / 64, .step = 64 * 8,
		.plane = { 4, half, half + 4 }, .x = { FOUR(0), FOUR(128), FOUR(256), FOUR(384) },
		.y = { 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112 } };
	struct ArcLayout const ground = { .width = TILE, .height = TILE, .planes = 2, .count = (uint32_t) tiles->size / 64, .step = 64 * 8, .plane = { 0, 4 },
		.x = { FOUR(128), FOUR(256), FOUR(384), FOUR(0) }, .y = { ROWS_16(0, 8) } };
	struct ArcLayout big = { .width = BIG, .height = BIG, .planes = 3, .count = (uint32_t) sprites->size / 2 / 256, .step = 256 * 8,
		.plane = { 4, half, half + 4 }, .x = { FOUR(0), FOUR(8), FOUR(16), FOUR(24), FOUR(32), FOUR(40), FOUR(48), FOUR(56) }, .y = { ROWS_16(0, 64) } };
	for (unsigned i = 0; i < 16; i++) {
		big.y[16 + i] = (31 - i) * 64;
	}
	bool const bends = hw.machine->bends;
	return arcTilesLoad(&hw.letters, letters, &letter) && (bends ? arcTilesLoad(&hw.tiles, tiles, &ground) : unpacked(&hw.tiles, "gfx2", &flat))
		&& unpacked(&hw.sprites, "gfx3", bends ? &big : &small);
}

// The PROMs: red, green and blue of 256 hues, and which hue each dot of a sprite and of splendor's tiles has. A hue of 0 there is clear.
static void colorsMake(const uint8_t* proms) {
	enum { TILES_FLAT = 0x80, SPRITES_FLAT = 0x380, TILES_BENT = 0x300, SPRITES_BENT = 0x400, GROUND = 0x10 };
	bool const bends = hw.machine->bends;
	for (unsigned i = 0; i < HUES; i++) {
		hw.hues[i] = (proms[i] & 15) * 0x110000u | (proms[i + 0x100] & 15) * 0x1100u | (proms[i + 0x200] & 15) * 0x11u;
	}
	for (unsigned i = 0; i < 64 * 4; i++) {
		letterPens[i / 4 + 64][i % 4] = (uint16_t) i;
		letterPens[i / 4][i % 4] = i % 4 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 16 * 8; i++) {
		if (!bends) {
			tilePens[i / 8][i % 8] = i % 8 ? (uint16_t) (TILES_FLAT + i) : ARC_CLEAR;
		} else {
			uint8_t const hue = proms[TILES_BENT + i];
			tilePens[i / 4][i % 4] = hue ? (hue + GROUND) & 0xFF : ARC_CLEAR;
		}
	}
	for (unsigned i = 0; i < (bends ? 0x100 : 0x80); i++) {
		uint8_t const hue = proms[(bends ? SPRITES_BENT : SPRITES_FLAT) + i];
		spritePens[i / 8][i % 8] = hue ? hue : ARC_CLEAR;
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.helperClock.hertz = HELPER_HERTZ;
	board.clock.base = board.helperClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= TICKS, board.helperClock.rest %= TICKS;
	board.turned &= 1, board.bank &= 1, board.bit &= 1, board.asks &= 3, board.late &= 1;
	arc68kLoaded(&board.cpu);
	alpha8201Loaded(&board.helper);
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool memoriesLoad(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const helper = arcMemory("alpha_8201:mcu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const widths = arcMemory("scale1"), *const heights = arcMemory("scale2");
	if (!program || program->size < 0x10000 || !helper || helper->size < ALPHA8201_ROM || !proms || proms->size < (m->bends ? PROMS : 0x400) || !tilesLoad()
			|| (m->bends && (!widths || widths->size < 0x2100 || !heights || heights->size < 0x200))) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.helperRom = helper->data;
	hw.widths = m->bends ? widths->data : NULL, hw.heights = m->bends ? widths->data + 0x2000 : NULL;
	colorsMake(proms->data);
	unsigned percent = 0;
	for (unsigned i = 0; i < sizeof(trimmers) / sizeof(trimmers[0]); i++) {
		percent = !strncmp(arcGame.wiredAs->name, trimmers[i].set, strlen(trimmers[i].set)) ? trimmers[i].percent : percent;
	}
	bus = (struct Arc68kBus) { .readOther = m->bends ? readBent : readFlat, .writeOther = m->bends ? writeBent : writeFlat, .acknowledge = taken };
	arc68kMap(&bus, 0, 0xFFFF, program->data, NULL);
	arc68kMap(&bus, 0x040000, 0x040FFF, board.ram, board.ram);
	uint32_t const map = m->bends ? 0x400000 : 0x0C0000;
	arc68kMap(&bus, map, map + 0xFFF, board.map, board.map);
	return adSoundLoad(m->sound, percent, TICKS, problem, size);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !memoriesLoad(problem, size)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcOutput.width = SIDE, arcOutput.height = hw.machine->height, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = REFRESH;
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.machine->kept) {
		arcKept = (struct ArcKept) { (uint8_t*) board.ram, sizeof(board.ram) };
	}
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x040000 };
	arcWatched[1] = (struct ArcWork) { board.letters, sizeof(board.letters), 0x080000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x0C0000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0x100000 };
	return true;
}

// --- Running ---

static void power(void) {
	uint16_t kept[sizeof(board.ram) / 2];
	memcpy(kept, board.ram, sizeof(kept));
	memset(&board, 0, sizeof(board));
	if (hw.machine->kept) {
		memcpy(board.ram, kept, sizeof(kept));
	}
	clocksSet();
	alpha8201Power(&board.helper);
	adSoundPower();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint64_t const second = (uint64_t) TICKS_FRAME * hw.machine->restLines / LINES;
	clocksSet();
	if (!board.late) {
		ask(board.asks | 2);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, second, REFRESH));
	ask(board.asks | 1);
	arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, TICKS_FRAME, REFRESH));
	helperTo(TICKS_FRAME);
	show();
	arcSoundFinish(sums, adSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.helper.clock -= arcClockFrame(&board.helperClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard equitesBoard = { "Alpha Denshi's boards of 1984 to 1986", load, unload, power, frame, mode };
