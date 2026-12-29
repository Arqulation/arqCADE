/* Copyright (c) David Haywood, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's unico/silkroad.cpp (BSD-3-Clause). */

// Unico's SR2001A of 1999 (silkroad): a 68EC020, three maps of 1024 by 1024 dots, sprites of up to 16 tiles side by side, 64 colors a tile, a YM2151 and two MSM6295s.

#include "silkroad.h"
#include "plain.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 380, HEIGHT = 224, LEFT = 50, TOP = 16, COLORS = 0x1000, MAPS = 3, LAYER = 0x2000, LIST = 0x800, PART = 0x20000, PARTS = 3, MAPS_FROM = 0x18000,
	CLOCK = 32000000, TUNE = 3579545, FRAMES = 60, LINES = 256, LINE = 500, BEHIND = 0x7C0, END = 0xFF00,
};

static struct {
	struct ArcTiles tiles;
	const uint32_t *inputs, *switches;
} hw;
static struct {
	uint16_t ram[0x10000], list[LIST], color[COLORS], maps[MAPS * LAYER], scroll[12];
	uint8_t part;                           // of the first MSM6295's ROM, in the second half of what it sees
	uint8_t spare[3];
} board;

static uint32_t partOf(unsigned n, uint32_t at) {
	return n || at < PART ? at : PART + board.part * PART + at - PART;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint64_t const now = plainNow();
	unsigned const half = address & 2 ? 0 : 16;
	if (address >= 0x600000 && address < 0x604000) {  // (the colors are in the upper half of each longword)
		return half ? board.color[(address - 0x600000) / 4] : 0;
	}
	switch (address & ~3u) {
	case 0xC00000: return (uint16_t) (*hw.inputs >> half);
	case 0xC00004: return (uint16_t) (*hw.switches >> half);
	case 0xC00024: return half ? sideOkiRead(now, 0) : 0;
	case 0xC00028: case 0xC0002C: return half ? sideChipRead(now, 0, address >> 2 & 1) : 0;
	case 0xC00030: return half ? sideOkiRead(now, 1) : 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint64_t const now = plainNow();
	bool const upper = mask >> 8, lower = mask & 0xFF;
	if (address >= 0x600000 && address < 0x604000) {
		if (!(address & 2)) {
			plainPut(&board.color[(address - 0x600000) / 4], data, mask);
		}
	} else if (address >= 0xC0010C && address < 0xC00124) {
		plainPut(&board.scroll[(address - 0xC0010C) / 2], data, mask);
	} else if (address == 0xC00024 && lower) {
		sideOkiWrite(now, 0, (uint8_t) data);
	} else if ((address == 0xC00028 || address == 0xC0002C) && lower) {
		sideChipWrite(now, 0, address >> 2 & 1, (uint8_t) data);
	} else if (address == 0xC00030 && lower) {
		sideOkiWrite(now, 1, (uint8_t) data);
	} else if (address == 0xC00034 && upper && (data >> 8 & 3) < PARTS) {
		sideOkiTo(now, 0);
		board.part = data >> 8 & 3;
	}
}

// --- The picture ---

static uint16_t pens[64][64];
static const uint16_t* drawn;

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint16_t* const cell = drawn + (row * 64 + column) * 2;
	return (struct ArcCell) { cell[0] + (uint32_t) MAPS_FROM, pens[cell[1] & 31], cell[1] >> 7 & 1, false };
}

// Where two of them meet, the first one of the list is seen. The dots have in a bit more whether they are in front of the middle map
static void spritesDraw(struct ArcCanvas* c) {
	unsigned count = 0;
	while (count < LIST && (board.list[count + 3] & END) != END) {
		count += 4;
	}
	for (unsigned i = count; i >= 4; i -= 4) {
		const uint16_t* const s = board.list + i - 4;
		int const wide = (s[3] >> 8 & 15) + 1, x = (s[0] & 0x1FF) + 8 - LEFT;
		uint16_t own[64];
		for (unsigned k = 0; k < 64; k++) {
			own[k] = k ? (uint16_t) ((s[3] >> 12 & 1) << 12 | (s[3] & 63) << 6 | k) : ARC_CLEAR;
		}
		for (int n = 0; n < wide; n++) {
			arcDraw(c, &hw.tiles, (s[3] & 0x8000u) * 2 + s[2] + (uint32_t) n, own, s[3] & 0x80, false, x + 16 * (s[3] & 0x80 ? wide - 1 - n : n), s[1] - TOP);
		}
	}
}

static void draw(void) {
	static uint16_t dots[MAPS + 1][WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	static const struct { uint8_t across, down; } places[MAPS] = { { 0, 1 }, { 5, 10 }, { 4, 2 } };
	struct ArcCanvas c = { .width = WIDTH, .height = HEIGHT };
	plainColors(colors, board.color, COLORS, PLAIN_XRGB);
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 6][i & 63] = i & 63 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned n = 0; n <= MAPS; n++) {
		c.dots = dots[n];
		arcCanvasStart(&c, ARC_CLEAR);
		if (n < MAPS) {
			drawn = board.maps + n * LAYER;
			arcMap(&c, &hw.tiles, 64, 64, board.scroll[places[n].across] + (unsigned) LEFT, board.scroll[places[n].down] + (unsigned) TOP, false, false, cellOf);
		} else {
			spritesDraw(&c);
		}
	}
	_Static_assert(WIDTH * HEIGHT % 8 == 0, "eight dots at a time");
	for (unsigned i = 0; i < WIDTH * HEIGHT; i += 8) {
		uint16_t const clear = ARC_CLEAR;
		Dots const back = dotsLoad(dots[0] + i), middle = dotsLoad(dots[1] + i), front = dotsLoad(dots[2] + i), sprite = dotsLoad(dots[MAPS] + i);
		Dots const isMiddle = (Dots) (middle != clear), above = (Dots) (sprite != clear) & ((Dots) (sprite >= COLORS) | ~isMiddle);
		Dots const maps = dotsPick(isMiddle, middle, dotsPick((Dots) (back != clear), back, (Dots) { 0 } + BEHIND));
		uint16_t seen[8];
		dotsStore(seen, dotsPick((Dots) (front != clear), front, dotsPick(above, sprite & (COLORS - 1), maps)));
		for (unsigned k = 0; k < 8; k++) {
			arcPicture[i + k] = colors[seen[k]];
		}
	}
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("gfx");
	uint32_t const third = from ? (uint32_t) (from->size / 3) * 8 : 0;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 6, .count = third / 512, .step = 512, .plane = { 8, 0, third + 8, third, 2 * third + 8, 2 * third } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 + i / 8 * 16, l.y[i] = i * 32;
	}
	return from && arcTilesLoad(&hw.tiles, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	board.part %= PARTS;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.inputs = arcPort("INPUTS"), hw.switches = arcPort("DSW");
	struct Plain const with = {                 // (60 frames a second are MAME's guess)
		.m68020 = true, .hertz = CLOCK / 2, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT,
		.rom = 0x200000, .ram = { { 0xFE0000, sizeof(board.ram), board.ram }, { 0x40C000, sizeof(board.list), board.list }, { 0x800000, sizeof(board.maps), board.maps } },
		.asks = { { TOP + HEIGHT, 4 } }, .side = { .chip = SIDE_2151, .chips = 1, .chipHertz = TUNE, .gain = 1.0, .stereo = true, .both = true,
			.oki = { { "oki1", CLOCK / 32, true, 0.45 }, { "oki2", CLOCK / 16, true, 0.45 } }, .place = partOf },
		.read = readOther, .write = writeOther, .draw = draw,
	};
	const struct ArcMemory* const oki = arcMemory("oki1");
	if (strcmp(arcGame.set->machine, "silkroad") || !oki || oki->size < (PARTS + 1) * PART || !tilesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFE0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x40C000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x600000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0x800000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.scroll, sizeof(board.scroll), 0xC0010C };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard silkroadBoard = { "Unico's SR2001A", load, unload, power, plainFrame, mode };
