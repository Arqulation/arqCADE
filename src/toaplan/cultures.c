/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/cultures.cpp (BSD-3-Clause). */

// Face's board of 1994 (cultures): a Z80 with an MSM6295, three of Face's 4HA0G for a map each. The two large maps, of 4096 by 4096 dots, are in ROM behind their
// tiles, only the small one is in RAM.

#include "cultures.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, HEIGHT = 240, COLORS = 0x1800, SHARED = 0x1000, BANK = 0x4000, BANKS = 16, PART = 0x20000, PARTS = 16, MAP = 0x4000, WALLS = 0x200000, WALL = 0x80000,
	CLOCK = 16000000, FRAMES = 60, LINES = 256, LINE = 625, KEYS = 6, MAPS = 3,
};

static struct {
	struct ArcTiles tiles[MAPS];
	const uint8_t *rom, *walls[2];
	const uint32_t *switches[4], *keys[KEYS], *coins;
} hw;
static struct {
	uint8_t ram[0x2000], high[0x1000], map[MAP], color[2 * COLORS];
	uint8_t lines[8][4];                    // the ports 00 to 73: from 20 on, each map's position across and down, with a bit that turns it round
	uint8_t bank, seen, part, asks;         // the ROM at 4000, what is at 8000, the MSM6295's second half, and whether the blank interrupts
	uint8_t walls[2];                       // which of its four maps each of the large ones shows
	uint8_t spare[2];
} board;

static void banksSet(void) {
	arcZ80Map(&plainBus, 0x4000, 0x7FFF, hw.rom + board.bank * BANK, NULL);
	arcZ80Map(&plainBus, 0x8000, 0xBFFF, board.seen ? NULL : board.map, board.seen ? NULL : board.map);
	if (board.seen) {
		arcZ80Map(&plainBus, 0x8000, 0x8000 + sizeof(board.color) - 1, board.color, board.color);
	}
}

static uint8_t in(uint16_t port) {
	uint8_t const at = (uint8_t) port;
	if (at < 0x80) {
		return at & 12 ? 0 : board.lines[at >> 4][at & 3];
	}
	switch (at) {
	case 0xC0: return sideOkiRead(plainNow(), 0);
	case 0xD0: case 0xD1: case 0xD2: case 0xD3: return (uint8_t) *hw.switches[at & 3];
	case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: return (uint8_t) *hw.keys[at & 7];
	case 0xF0: case 0xF1: case 0xF2: case 0xF3: return 0xFF;
	case 0xF7: return (uint8_t) *hw.coins;
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	uint8_t const at = (uint8_t) port;
	if (at < 0x80) {
		if (!(at & 12)) {
			board.lines[at >> 4][at & 3] = data;
		}
		return;
	}
	switch (at) {
	case 0x80:
		board.bank = data & (BANKS - 1), board.seen = data >> 5 & 1;
		banksSet();
		break;
	case 0x90:
		sideOkiTo(plainNow(), 0);
		board.part = data & (PARTS - 1), board.asks = data >> 7;
		break;
	case 0xA0: board.walls[0] = data & 3, board.walls[1] = data >> 2 & 3; break;
	case 0xC0: sideOkiWrite(plainNow(), 0, data); break;
	default: break;
	}
}

static bool wants(unsigned level) {
	(void) level;
	return board.asks;
}

static uint32_t partOf(unsigned n, uint32_t at) {
	(void) n;
	return at < PART ? at : at - PART + board.part * (uint32_t) PART;
}

// --- The picture ---

static uint16_t pens[16][256], shared[2][8][256];
static unsigned drawn;

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint8_t* const cell = board.map + (row * 64 + column) * 2;
	return (struct ArcCell) { cell[0] | (uint32_t) cell[1] << 8, pens[cell[1] >> 4], false, false };
}

static struct ArcCell wallCell(unsigned column, unsigned row) {
	const uint8_t* const cell = hw.walls[drawn] + board.walls[drawn] * WALL + (row * 512 + column) * 2;
	return (struct ArcCell) { cell[0] | (uint32_t) cell[1] << 8, shared[drawn][cell[1] >> 4 & 7], false, false };
}

static void mapDraw(struct ArcCanvas* c, unsigned map) {
	const uint8_t *const x = board.lines[2 + 2 * map], *const y = board.lines[3 + 2 * map];
	bool const turnX = x[3] & 1, turnY = y[3] & 1;
	unsigned const across = (x[0] | x[2] << 8) + (turnX ? 0x10000u + 246 : 0x10000u - 502), down = (y[0] | y[2] << 8) + (turnY ? 0x10000u + 32 : 0x10000u - 255);
	drawn = map - 1;
	if (map) {
		arcMap(c, &hw.tiles[map], 512, 512, across % 4096, down % 4096, turnX, turnY, wallCell);
	} else {
		arcMap(c, &hw.tiles[0], 64, 128, across % 512, down % 1024, turnX, turnY, cellOf);
	}
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {     // four bits a color, and the lowest of each above them
		unsigned const w = board.color[2 * i] | (unsigned) board.color[2 * i + 1] << 8;
		uint32_t const red = (w >> 7 & 30) | (w >> 14 & 1), green = (w >> 3 & 30) | (w >> 13 & 1), blue = (w << 1 & 30) | (w >> 12 & 1);
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned i = 0; i < SHARED; i++) {
		pens[i >> 8][i & 255] = i & 255 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 8 * 256; i++) {
		shared[1][i >> 8][i & 255] = (uint16_t) (SHARED + i), shared[0][i >> 8][i & 255] = i & 255 ? (uint16_t) (SHARED + i) : ARC_CLEAR;
	}
	arcCanvasStart(&c, 0);
	mapDraw(&c, 2);
	mapDraw(&c, 0);
	mapDraw(&c, 1);
	arcCanvasShow(&c, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(void) {
	static const char* const tags[MAPS] = { "bg0", "bg1", "bg2" };
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 8, .step = 512, .plane = { 0, 1, 2, 3, 4, 5, 6, 7 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = (i ^ 1) * 8, l.y[i] = i * 64;
	}
	for (unsigned n = 0; n < MAPS; n++) {
		const struct ArcMemory* const from = arcMemory(tags[n]);
		if (!from || from->size < WALLS + 4 * WALL) {
			return false;
		}
		l.count = (uint32_t) from->size / 64;
		if (!arcTilesLoad(&hw.tiles[n], from, &l)) {
			return false;
		}
		if (n) {
			hw.walls[n - 1] = from->data + WALLS;
		}
	}
	return true;
}

static void stateLoaded(void) {
	plainLoaded();
	board.bank &= BANKS - 1, board.seen &= 1, board.part &= PARTS - 1, board.walls[0] &= 3, board.walls[1] &= 3;
	banksSet();
}

static void unload(void) {
	for (unsigned n = 0; n < MAPS; n++) {
		arcTilesFree(&hw.tiles[n]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const switches[4] = { "SW1_A", "SW1_B", "SW2_A", "SW2_B" };
	static const char* const keys[KEYS] = { "KEY0", "KEY1", "KEY2", "KEY3", "KEY4", "START" };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const oki = arcMemory("oki");
	struct Plain const with = {                 // (60 frames a second are MAME's guess)
		.z80 = true, .hertz = CLOCK / 2, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = HEIGHT, .width = WIDTH, .height = HEIGHT,
		.rom = BANKS * BANK, .asks = { { HEIGHT, PLAIN_INT } }, .wants = wants, .side = { .oki = { { "oki", CLOCK / 8, true, 0.3 } }, .place = partOf }, .draw = draw,
	};
	if (strcmp(arcGame.set->machine, "cultures") || !rom || !oki || oki->size < PARTS * PART || !tilesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = rom->data, hw.coins = arcPort("COINS");
	for (unsigned i = 0; i < 4; i++) {
		hw.switches[i] = arcPort(switches[i]);
	}
	for (unsigned i = 0; i < KEYS; i++) {
		hw.keys[i] = arcPort(keys[i]);
	}
	arcZ80Map(&plainBus, 0x0000, 0x3FFF, hw.rom, NULL);
	arcZ80Map(&plainBus, 0xC000, 0xDFFF, board.ram, board.ram);
	arcZ80Map(&plainBus, 0xF000, 0xFFFF, board.high, board.high);
	plainBus.in = in, plainBus.out = out;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.high, sizeof(board.high), 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.map, sizeof(board.map), 0x8000 };
	arcWatched[3] = (struct ArcWork) { board.color, sizeof(board.color), 0x8000 };
	arcWatched[4] = (struct ArcWork) { board.lines[2], 6 * 4, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.seen = 1;
	plainPower();
	banksSet();
}

static void mode(void) {
}

const struct ArcBoard culturesBoard = { "Face's board of 1994", load, unload, power, plainFrame, mode };
