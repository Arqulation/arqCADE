/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's yunsung/yunsun16.cpp (BSD-3-Clause). */

// Yun Sung's 68000 boards of 1996 to 1998 (paprazzi, shocking, bombkick, and magicbub with a Z80 for the sound): two maps of 1024 by 1024 dots with 256
// colors a tile, and 512 sprites.

#include "yunsun16.h"
#include "plain.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum { COLORS = 0x2000, CELLS = 0x2000, LIST = 0x800, BANK = 0x20000, MOST = 380, HEIGHT = 224, TILE_COLORS = 0x1000, CLEAR_PEN = 0xFF, SILENCE = 0x3A };

static struct {
	struct ArcTiles tiles, sprites;
	int left;                                // where the picture begins
	bool z80;
} hw;
static struct {
	uint16_t ram[0x8000], color[COLORS], map[2][CELLS], list[LIST];
	uint16_t scroll[2][2], order;
	uint8_t bank;
	uint8_t spare[5];
} board;

static uint32_t bankOf(unsigned n, uint32_t at) {
	(void) n;
	return at < BANK || hw.z80 ? at : board.bank * BANK + at - BANK;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	return address == 0x800188 && !hw.z80 ? sideOkiRead(plainNow(), 0) : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == 0x8001FE && mask & 0xFF00) {
		plainServed(2);
	} else if (address == 0x800180 && mask & 0xFF && !hw.z80) {
		sideOkiTo(plainNow(), 0);
		board.bank = data & 3;
	} else if (address == 0x800188 && mask & 0xFF && !hw.z80) {
		sideOkiWrite(plainNow(), 0, (uint8_t) data);
	} else if (address == 0x800188 && mask & 0xFF && !(arcMameLike && (data & 0xFF) == SILENCE)) {  // (sent all the time: a sample of one byte. MAME leaves it out)
		sideCommand(plainNow(), (uint8_t) data);
	}
}

// --- The Z80 ---

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0x10: case 0x11: return sideChipRead(sideNow(), 0, port & 1);
	case 0x18: return sideTake();
	case 0x1C: return sideOkiRead(sideNow(), 0);
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x10: case 0x11: sideChipWrite(sideNow(), 0, port & 1, data); break;
	case 0x1C: sideOkiWrite(sideNow(), 0, data); break;
	default: break;
	}
}

// --- The picture ---

static void mapDraw(struct ArcCanvas* c, unsigned layer, bool behind) {
	unsigned const x = (unsigned) hw.left + (layer ? 0x38 : 0x34) + board.scroll[layer][0], y = 0x10u + board.scroll[layer][1];
	static uint16_t pens[16][256];
	for (unsigned i = 0; i < 16 * 256; i++) {
		pens[i >> 8][i & 0xFF] = !behind && (i & 0xFF) == CLEAR_PEN ? ARC_CLEAR : (uint16_t) (TILE_COLORS + i);
	}
	for (int top = -(int) (y % 16), row = (int) (y / 16); top < HEIGHT; top += 16, row++) {
		for (int left = -(int) (x % 16), column = (int) (x / 16); left < c->width; left += 16, column++) {
			const uint16_t* const cell = board.map[layer] + 2 * ((row & 0x30) << 6 | (column & 0x3F) << 4 | (row & 0xF));  // (columns of 16 tiles)
			arcDraw(c, &hw.tiles, cell[0], pens[cell[1] & 15], cell[1] & 0x20, false, left, top);
		}
	}
}

static void draw(void) {
	static uint16_t backDots[MOST * HEIGHT], frontDots[MOST * HEIGHT], spriteDots[MOST * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas back = { .dots = backDots, .width = arcOutput.width, .height = HEIGHT }, front = back, sprites = back;
	unsigned const order = board.order >> 2 & 3, sprite = board.order & 3;
	front.dots = frontDots, sprites.dots = spriteDots;
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t const red = board.color[i] >> 10 & 31, green = board.color[i] >> 5 & 31, blue = board.color[i] & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	if (order == 1 || order == 2) {          // (with others nothing is drawn, and what was there stays)
		arcCanvasStart(&back, 0);
		arcCanvasStart(&front, ARC_CLEAR);
		mapDraw(&back, order == 1 ? 0 : 1, true);
		mapDraw(&front, order == 1 ? 1 : 0, false);
	}
	arcCanvasStart(&sprites, ARC_CLEAR);
	for (unsigned at = 0; at < LIST; at += 4) {
		const uint16_t* const s = board.list + at;
		uint16_t pens[16];
		for (unsigned i = 0; i < 16; i++) {
			pens[i] = i == 15 ? ARC_CLEAR : (uint16_t) ((s[3] & 31) * 16 + i);
		}
		arcDraw(&sprites, &hw.sprites, s[2], pens, s[3] & 0x20, s[3] & 0x40, s[0] - 0x40 - hw.left, s[1] - 0x0F);
	}
	_Static_assert(HEIGHT % 8 == 0, "eight dots at a time");
	uint16_t const byNear = sprite == 1 || sprite == 2 ? 0xFFFF : 0, byFar = sprite == 1 ? 0xFFFF : 0, clear = ARC_CLEAR;  // what hides the sprites
	for (int i = 0; i < arcOutput.width * HEIGHT; i += 8) {
		Dots const near = dotsLoad(frontDots + i), far = dotsLoad(backDots + i), own = dotsLoad(spriteDots + i), isNear = (Dots) (near != clear);
		Dots const hidden = (isNear & byNear) | ((Dots) ((far & 0xFF) != CLEAR_PEN) & byFar);
		uint16_t seen[8];
		dotsStore(seen, dotsPick((Dots) (own != clear) & ~hidden, own, dotsPick(isNear, near, far)) & (COLORS - 1));
		for (int k = 0; k < 8; k++) {
			arcPicture[i + k] = colors[seen[k]];
		}
	}
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 8, .step = 2048, .plane = { 48, 32, 16, 0, 56, 40, 24, 8 } };
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 4, .step = 256 };
	uint32_t const quarter = sprites ? (uint32_t) sprites->size * 2 : 0;
	l.count = tiles ? (uint32_t) tiles->size / 256 : 0, s.count = quarter / 256;
	s.plane[0] = 3 * quarter, s.plane[1] = quarter, s.plane[2] = 2 * quarter;
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 + i / 8 * 64, l.y[i] = i * 128;
		s.x[i] = i, s.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.tiles, tiles, &l) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static void stateLoaded(void) {
	plainLoaded();
	board.bank &= 3;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	hw.z80 = !strcmp(arcGame.set->machine, "magicbub"), hw.left = hw.z80 ? 0x20 : 0;
	struct Plain with = {                    // (how many dots and lines the picture has is MAME's guess)
		.hertz = 16000000, .ticks = 8000000, .line = 512, .lines = 260, .bottom = HEIGHT, .width = hw.z80 ? 320 : 380, .height = HEIGHT, .rom = 0x080000,
		.ram = { { 0xFF0000, 0x10000, board.ram }, { 0x900000, 0x4000, board.color }, { 0x908000, 0x4000, board.map[1] }, { 0x90C000, 0x4000, board.map[0] },
			{ 0x910000, 0x1000, board.list }, { 0x80010C, 4, board.scroll[1] }, { 0x800114, 4, board.scroll[0] }, { 0x800154, 2, &board.order } },
		.ports = { { 0x800000, "INPUTS" }, { 0x800018, "SYSTEM" }, { 0x80001A, "DSW1" }, { 0x80001C, "DSW2" } }, .asks = { { HEIGHT, 2 } }, .stay = true,
		.side = { .oki = { { "oki", 1000000, true, hw.z80 ? 0.8 : 1.0 } }, .place = bankOf }, .read = readOther, .write = writeOther, .draw = draw,
	};
	if (hw.z80) {
		with.side.hertz = with.side.chipHertz = 4000000, with.side.latch = SIDE_PULSE, with.side.chip = SIDE_3812, with.side.chips = with.side.asks = 1;
		with.side.gain = 0.8;
	}
	if ((!hw.z80 && strcmp(arcGame.set->machine, "shocking")) || (hw.z80 && (!sound || sound->size < 0xE000)) || !tilesLoad() || !plainLoad(&with)) {
		return false;
	}
	if (hw.z80) {
		arcZ80Map(&sideBus, 0x0000, 0xDFFF, sound->data, NULL);
		arcZ80Map(&sideBus, 0xE000, 0xE7FF, sideRam, sideRam);
		sideBus.in = in, sideBus.out = out;
	}
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFF0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[1], sizeof(board.map[1]), 0x908000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[0], sizeof(board.map[0]), 0x90C000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x910000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard yunsun16Board = { "Yun Sung's 68000 boards with maps of 1024 dots", load, unload, power, plainFrame, mode };
