/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's comad/galspnbl.cpp and shared/tecmo_spr.cpp (BSD-3-Clause). */

// Comad's pinball boards of 1995 and 1996 (galspnbl, hotpinbl), after Tecmo's: a 68000, a picture of 512 by 256 dots in memory with 15 bits a dot, one map of
// tiles of 16 by 8 dots that doesn't move, Tecmo's sprites, and a Z80 with a YM3812 and an MSM6295.

#include "galspnbl.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 512, HEIGHT = 224, TOP = 16, COLORS = 0x400, DEEP = 0x8000, TEXT = 0x200, COLUMNS = 64, ROWS = 32, LIST = 0x800,
	CLOCK = 11059200, SIDE_CLOCK = 4000000, FRAMES = 60, LINES = 256, LINE = CLOCK / FRAMES / LINES, SMALL = 0x2000, LARGE = 0x4000,
};

static struct {
	struct ArcTiles tiles, sprites;
} hw;
static struct {
	uint16_t small[2][SMALL], large[2][LARGE];  // the RAM is at 700000 for one set, at 800000 for the other
	uint16_t list[LIST], attributes[COLUMNS * ROWS], codes[COLUMNS * ROWS], color[COLORS], picture[WIDTH * LINES];
	uint32_t frames;
} board;

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0xA01000 && address < 0xA01000 + sizeof(board.color)) {
		plainPut(&board.color[(address - 0xA01000) / 2], data, mask);
	} else if (address == 0xA80010 && mask & 0xFF) {
		sideCommand(plainNow(), (uint8_t) data);
	}
}

// --- The sound ---

static uint8_t soundRead(uint16_t address) {
	return address == 0xF800 ? sideOkiRead(sideNow(), 0) : address == 0xFC20 ? sideTake() : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address == 0xF800) {
		sideOkiWrite(sideNow(), 0, data);
	} else if ((address & 0xFFFE) == 0xF810) {
		sideChipWrite(sideNow(), 0, address & 1, data);
	}
}

// --- The picture ---

// The sprites are drawn into a picture of their own, the last of the list in front, and that is laid over or under the map by one bit of each. On this board there
// is no mixing of colors as on Tecmo's: MAME has the sprites that ask for it come and go with each frame
static void spritesDraw(struct ArcCanvas* c) {
	static uint16_t pens[2][16][16];
	for (unsigned i = 0; i < 2 * 16 * 16; i++) {
		pens[i >> 8][i >> 4 & 15][i & 15] = i & 15 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < LIST; i += 8) {
		const uint16_t* const s = board.list + i;
		unsigned const side = 1u << (s[2] & 3), mask = side * side - 1;
		bool const flipX = s[0] & 1, flipY = s[0] & 2;
		if (!(s[0] & 4) || (s[0] & 0x40 && board.frames & 1)) {
			continue;
		}
		int const x = (s[4] & 0x3FF) - (s[4] & 0x200) * 2, y = (s[3] & 0x1FF) - (s[3] & 0x100) * 2;
		for (unsigned n = 0; n < side * side; n++) {
			unsigned const column = (n & 1) | (n >> 1 & 2) | (n >> 2 & 4), row = (n >> 1 & 1) | (n >> 2 & 2) | (n >> 3 & 4);
			arcDraw(c, &hw.sprites, (s[1] & ~mask) + n, pens[s[0] >> 5 & 1][s[2] >> 4 & 15], flipX, flipY,
				x + 8 * (int) (flipX ? side - 1 - column : column), y + 8 * (int) (flipY ? side - 1 - row : row) - TOP);
		}
	}
}

static void draw(void) {
	static uint16_t dots[2][WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	uint16_t pens[16][16];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const w = board.color[i];
		colors[i] = (w & 15) * 0x110000u | (w >> 4 & 15) * 0x1100u | (w >> 8 & 15) * 0x11u;
	}
	for (unsigned i = 0; i < 16 * 16; i++) {
		pens[i >> 4][i & 15] = i & 15 ? (uint16_t) (TEXT + i) : ARC_CLEAR;
	}
	struct ArcCanvas text = { .dots = dots[0], .width = WIDTH, .height = HEIGHT }, sprites = { .dots = dots[1], .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&text, ARC_CLEAR);
	arcCanvasStart(&sprites, ARC_CLEAR);
	for (unsigned i = 0; i < COLUMNS * ROWS; i++) {
		if (!(board.attributes[i] & 8)) {      // (those of the bit were half transparent on Tecmo's board)
			arcDraw(&text, &hw.tiles, board.codes[i], pens[board.attributes[i] >> 4 & 15], false, false, (int) (i % COLUMNS) * 16, (int) (i / COLUMNS) * 8 - TOP);
		}
	}
	spritesDraw(&sprites);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		uint16_t const sprite = dots[1][i], w = board.picture[TOP * WIDTH + i];
		if (sprite != ARC_CLEAR && (sprite >> 8 || dots[0][i] == ARC_CLEAR)) {
			arcPicture[i] = colors[sprite & 0xFF];
		} else if (dots[0][i] != ARC_CLEAR) {
			arcPicture[i] = colors[dots[0][i]];
		} else {
			uint32_t const red = w >> 6 & 31, green = w >> 11, blue = w >> 1 & 31;
			arcPicture[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
		}
	}
	board.frames++;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	struct ArcLayout l = { .width = 16, .height = 8, .planes = 4, .count = tiles ? (uint32_t) tiles->size / 64 : 0, .step = 512, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 * 4 + i / 8 * 256, l.y[i % 8] = i % 8 * 32;
	}
	if (!tiles || !sprites || !arcTilesLoad(&hw.tiles, tiles, &l)) {
		return false;
	}
	l.width = 8, l.count = (uint32_t) sprites->size / 32, l.step = 256;
	return arcTilesLoad(&hw.sprites, sprites, &l);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	struct Plain const with = {                 // (60 frames a second are MAME's guess, and the clocks those of Tecmo's board)
		.hertz = CLOCK, .ticks = CLOCK, .line = LINE, .lines = LINES, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT, .rom = 0x400000,
		.ram = { { 0x700000, sizeof(board.small[0]), board.small[0] }, { 0x708000, sizeof(board.large[0]), board.large[0] },
			{ 0x800000, sizeof(board.small[1]), board.small[1] }, { 0x808000, sizeof(board.large[1]), board.large[1] }, { 0x880000, sizeof(board.list), board.list },
			{ 0x900000, sizeof(board.attributes), board.attributes }, { 0x904000, sizeof(board.codes), board.codes }, { 0x980000, sizeof(board.picture), board.picture } },
		.ports = { { 0xA80000, "IN0" }, { 0xA80010, "IN1" }, { 0xA80020, "SYSTEM" }, { 0xA80030, "DSW1" }, { 0xA80040, "DSW2" } }, .asks = { { TOP + HEIGHT, 3 } },
		.side = { .hertz = SIDE_CLOCK, .latch = SIDE_PULSE, .chip = SIDE_3812, .chips = 1, .asks = 1, .chipHertz = SIDE_CLOCK, .gain = 1.0,
			.oki = { { "oki", SIDE_CLOCK / 4, true, 0.5 } } },
		.write = writeOther, .draw = draw,
	};
	if (strcmp(arcGame.set->machine, "galspnbl") || !sound || sound->size < 0xF000 || !tilesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcZ80Map(&sideBus, 0x0000, 0xEFFF, sound->data, NULL);
	arcZ80Map(&sideBus, 0xF000, 0xF7FF, sideRam, sideRam);
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	bool const other = !strcmp(arcGame.wiredAs->name, "hotpinbl");
	arcWork = (struct ArcWork) { ARC_BIG(board.small[other]), sizeof(board.small[0]), other ? 0x800000 : 0x700000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x880000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.attributes, sizeof(board.attributes), 0x900000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.codes, sizeof(board.codes), 0x904000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0xA01000 };
	arcStatePart(&board, sizeof(board), plainLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard galspnblBoard = { "Comad's pinball boards", load, unload, power, plainFrame, mode };
