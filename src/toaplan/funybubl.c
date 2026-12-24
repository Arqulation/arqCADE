/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's comad/funybubl.cpp (BSD-3-Clause). */

// A board of 1999 with two Z80s (funybubl, funybublc): one map of tiles that doesn't move, sprites of 16 by 16 dots, 256 colors a tile, an MSM6295.

#include "funybubl.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	LEFT = 96, WIDTH = 320, HEIGHT = 224, TOP = 16, COLORS = 0x300, BLACK = COLORS, BANK = 0x4000, BANKS = 16, PAGE = 0x1000, ENTRY = 0x20, PART = 0x20000,
	CLOCK = 6000000, SIDE_CLOCK = 4000000, FRAMES = 60, LINES = 256, LINE = 625,
};

static struct {
	struct ArcTiles tiles, sprites;
	const uint8_t* rom;
	const uint32_t* ports[4];
} hw;
static struct {
	uint8_t ram[0x2000], map[PAGE], list[PAGE], color[4 * COLORS];
	uint8_t bank, view;                     // at 8000, and whether the sprites are at D000 in place of the map
	uint8_t part;                           // of the MSM6295's ROM, in the second half of what it sees
	uint8_t spare;
} board;

static void banksSet(void) {
	uint8_t* const seen = board.view ? board.list : board.map;
	arcZ80Map(&plainBus, 0x8000, 0xBFFF, hw.rom + board.bank * BANK, NULL);
	arcZ80Map(&plainBus, 0xD000, 0xDFFF, seen, seen);
}

static uint8_t in(uint16_t port) {
	uint8_t const n = (uint8_t) port;
	return n < 4 ? (uint8_t) *hw.ports[n] : 0;
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0: board.view = data & 1; banksSet(); break;
	case 1: board.bank = data & (BANKS - 1); banksSet(); break;
	case 3: sideCommand(plainNow(), data); break;
	default: break;
	}
}

// --- The sound ---

static uint8_t soundRead(uint16_t address) {
	return address == 0x9800 ? sideOkiRead(sideNow(), 0) : address == 0xA000 ? sideTake() : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address == 0x9000) {
		sideOkiTo(sideNow(), 0);
		board.part = data & 1;
	} else if (address == 0x9800) {
		sideOkiWrite(sideNow(), 0, data);
	}
}

static uint32_t partOf(unsigned n, uint32_t at) {
	(void) n;
	return at < PART ? at : at + board.part * (uint32_t) PART;
}

// --- The picture ---

static uint16_t pens[2][256];

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint8_t* const cell = board.map + (row * 64 + column) * 2;
	return (struct ArcCell) { cell[0] | (cell[1] & 0x7Fu) << 8, pens[cell[1] >> 7], false, false };
}

static uint32_t wide(unsigned bits) {
	bits &= 63;
	return bits << 2 | bits >> 4;
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS + 1] = { 0 };
	uint16_t own[256];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		const uint8_t* const b = board.color + 4 * i;
		uint32_t const w = b[0] | (uint32_t) b[1] << 8 | (uint32_t) b[2] << 16;
		colors[i] = wide(w >> 12) << 16 | wide(w) << 8 | wide(w >> 6);
	}
	for (unsigned i = 0; i < 256; i++) {
		pens[0][i] = i ? (uint16_t) (0x100 + i) : ARC_CLEAR, pens[1][i] = i ? (uint16_t) (0x200 + i) : ARC_CLEAR;
		own[i] = i < 255 ? (uint16_t) i : ARC_CLEAR;
	}
	arcCanvasStart(&c, BLACK);
	arcMap(&c, &hw.tiles, 64, 32, LEFT, TOP, false, false, cellOf);
	for (unsigned i = PAGE; i; i -= ENTRY) {    // (the first of the list is in front)
		const uint8_t* const s = board.list + i - ENTRY;
		int const x = s[3] + (s[1] & 0x20 && s[3] < 0xE0 ? 0x100 : 0);
		arcDraw(&c, &hw.sprites, s[0] | (s[1] & 15u) << 8 | (s[1] & 0x80u) << 5, own, false, false, x - LEFT, s[2] - TOP);
	}
	arcCanvasShow(&c, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	uint32_t const eighth = tiles ? (uint32_t) (tiles->size / 8) * 8 : 0, quarter = sprites ? (uint32_t) (sprites->size / 4) * 8 : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 8, .count = eighth / 64, .step = 64,
		.plane = { 3 * eighth, 2 * eighth, eighth, 0, 7 * eighth, 6 * eighth, 5 * eighth, 4 * eighth } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	if (!tiles || !sprites || !arcTilesLoad(&hw.tiles, tiles, &l)) {
		return false;
	}
	l.width = 16, l.height = 16, l.count = quarter / 512, l.step = 512;
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 4 + (i >> 2 & 1) * 8 + (i >> 3) * 256, l.y[i] = i * 16;
		if (i < 8) {
			l.plane[i] = (3 - i / 2) * quarter + (i & 1 ? 0 : 4);
		}
	}
	return arcTilesLoad(&hw.sprites, sprites, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	board.bank &= BANKS - 1, board.view &= 1, board.part &= 1;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[4] = { "SYSTEM", "P1", "P2", "DSW" };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const oki = arcMemory("oki");
	struct Plain const with = {                 // (60 frames a second are MAME's guess)
		.z80 = true, .hertz = CLOCK, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT,
		.rom = BANKS * BANK, .asks = { { TOP + HEIGHT, PLAIN_INT } },
		.side = { .hertz = SIDE_CLOCK, .latch = SIDE_INT, .oki = { { "oki", SIDE_CLOCK / 4, true, 1.0 } }, .place = partOf },
		.draw = draw,
	};
	if (strcmp(arcGame.set->machine, "funybubl") || !rom || !sound || sound->size < 0x8000 || !oki || oki->size < 3 * PART || !tilesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = rom->data;
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	arcZ80Map(&plainBus, 0x0000, 0x7FFF, hw.rom, NULL);
	arcZ80Map(&plainBus, 0xC400, 0xCFFF, board.color, board.color);
	arcZ80Map(&plainBus, 0xE000, 0xFFFF, board.ram, board.ram);
	plainBus.in = in, plainBus.out = out;
	arcZ80Map(&sideBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&sideBus, 0x8000, 0x87FF, sideRam, sideRam);
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.list, sizeof(board.list), 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.color, sizeof(board.color), 0xC400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
	banksSet();
}

static void mode(void) {
}

const struct ArcBoard funybublBoard = { "Comad's board with two Z80s", load, unload, power, plainFrame, mode };
