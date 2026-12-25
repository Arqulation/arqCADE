/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's unico/goori.cpp (BSD-3-Clause). */

// Unico's board of 1999 that is descended from snowbros's: a 68000, one map of 512 by 512 dots that doesn't move, sprites of one tile, 256 colors a tile.

#include "goori.h"
#include "../eeprom.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 384, HEIGHT = 224, TOP = 16, COLORS = 0x2000, LIST = 0x1000, CLOCK = 16000000, TUNE = 3579545, FRAMES = 60, LINES = 262, LINE = 500, MILLION = 1000000, CLEAR = 255 };

static struct {
	struct ArcTiles tiles, sprites;
	const uint32_t* inputs;
} hw;
static struct {
	uint16_t ram[0x8000], map[0x800], color[COLORS], list[LIST];
	uint8_t shown;                          // the picture is switched on
	uint8_t spare[3];
} board;
static struct Eeprom settings;

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * MILLION / (FRAMES * LINES * LINE));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint64_t const now = plainNow();
	switch (address) {
	case 0x300000: case 0x300002: return (uint16_t) (sideChipRead(now, 0, address >> 1 & 1) << 8);
	case 0x300004: return (uint16_t) (sideOkiRead(now, 0) << 8);
	case 0x500004: return (uint16_t) ((*hw.inputs & 0x7FFF) | (eepromOut(&settings, microseconds(now)) ? 0x8000 : 0));
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint64_t const now = plainNow();
	bool const upper = mask >> 8;
	if ((address == 0x300000 || address == 0x300002) && upper) {
		sideChipWrite(now, 0, address >> 1 & 1, data >> 8);
	} else if (address == 0x300004 && upper) {
		sideOkiWrite(now, 0, data >> 8);
	} else if (address == 0x300008 && upper) {
		board.shown = data >> 12 & 1;
	} else if (address == 0x30000E && mask & 0xFF) {
		eepromSet(&settings, data & 1, data & 2, data & 4, microseconds(now));
	}
}

static void frameEnd(uint32_t ticks, int32_t* sums, unsigned n) {
	(void) sums, (void) n;
	eepromFrame(&settings, microseconds(ticks));
}

// --- The picture ---

static uint16_t pens[32][256], behind[256];

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint16_t* const cell = board.map + (row * 32 + column) * 2;
	return (struct ArcCell) { (cell[0] & 0xFF00u) | cell[1] >> 8, behind, false, false };
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	plainColors(colors, board.color, COLORS, PLAIN_XBGR);
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 8][i & 255] = (i & 255) == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 256; i++) {
		behind[i] = (uint16_t) (COLORS - 256 + i);
	}
	arcCanvasStart(&c, 0);
	if (board.shown) {
		arcMap(&c, &hw.tiles, 32, 32, 0, TOP, false, false, cellOf);
		for (unsigned i = 0; i < LIST; i += 8) {  // (the last one of the list is in front)
			const uint16_t* const s = board.list + i;
			int const x = s[4] | (s[3] & 1) << 8;
			arcDraw(&c, &hw.sprites, s[6] | (s[7] & 0x3Fu) << 8, pens[s[3] >> 3 & 31], s[7] & 0x80, false, x >= 0x3E0 ? x - 0x400 : x, s[5] - TOP);
		}
	}
	arcCanvasShow(&c, 0, 0, colors);
}

// --- Loading ---

static bool spritesLoad(void) {
	const struct ArcMemory* const from = arcMemory("sprites");
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 8, .count = from ? (uint32_t) from->size / 256 : 0, .step = 2048, .plane = { 8, 9, 10, 11, 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i & 1) * 4 + (i >> 1 & 3) * 16 + i / 8 * 512, l.y[i] = i % 8 * 64 + i / 8 * 1024;
	}
	return from && arcTilesLoad(&hw.sprites, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	eepromLoaded(&settings);
}

static void unload(void) {
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	hw.inputs = arcPort("SYSTEM");
	struct Plain const with = {                 // (60 frames a second are MAME's guess)
		.hertz = CLOCK, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT, .rom = 0x80000,
		.ram = { { 0x100000, sizeof(board.ram), board.ram }, { 0x400000, sizeof(board.map), board.map }, { 0x600000, sizeof(board.color), board.color },
			{ 0x700000, sizeof(board.list), board.list } },
		.ports = { { 0x500000, "DSW1" }, { 0x500002, "DSW2" } }, .asks = { { TOP + HEIGHT, 4 } },
		.side = { .chip = SIDE_2151, .chips = 1, .chipHertz = TUNE, .gain = 0.4, .stereo = true, .both = true, .oki = { { "oki", CLOCK / 16, true, 0.8 } } },
		.read = readOther, .write = writeOther, .draw = draw, .mix = frameEnd,
	};
	if (strcmp(arcGame.set->machine, "goori") || !plainRaw(&hw.tiles, "tiles", 16) || !spritesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	memset(settings.data, 0xFF, sizeof(settings.data));
	arcKept = (struct ArcKept) { settings.data, sizeof(settings.data) };
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x100000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x600000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x700000 };
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	eepromPower(&settings, EEPROM_WORDS);
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard gooriBoard = { "Unico's board of 1999", load, unload, power, plainFrame, mode };
