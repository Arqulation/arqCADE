/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's playmark/drtomy.cpp (BSD-3-Clause). */

// Playmark's 68000 board of 1993 (drtomy), much like Gaelco's of its time: two maps of 512 by 512 dots that stand still, sprites of one or four tiles, and an
// MSM6295 with a ROM in parts.

#include "drtomy.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 320, HEIGHT = 240, TOP = 16, CELLS = 0x800, LIST = 0x800, COLORS = 0x400, BANK = 0x40000, CLOCK = 20000000 };
enum { BACK, FRONT, SPRITES };

static struct {
	struct ArcTiles small, large;
} hw;
static struct {
	uint16_t ram[0x2000], map[2][CELLS], list[LIST], color[COLORS];
	uint8_t bank;
	uint8_t spare[7];
} board;

static uint32_t bankOf(unsigned n, uint32_t at) {
	(void) n;
	return board.bank * BANK + at;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	return address == 0x70000E ? sideOkiRead(plainNow(), 0) : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == 0x70000C && mask & 0xFF) {
		sideOkiTo(plainNow(), 0);
		board.bank = data & 3;
	} else if (address == 0x70000E && mask & 0xFF) {
		sideOkiWrite(plainNow(), 0, (uint8_t) data);
	}
}

// --- The picture ---

static uint16_t pens[3][16][16];

static struct ArcCell backCell(unsigned column, unsigned row) {
	uint16_t const cell = board.map[BACK][row * 32 + column];
	return (struct ArcCell) { cell & 0xFFF, pens[BACK][cell >> 12], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	uint16_t const cell = board.map[FRONT][row * 32 + column];
	return (struct ArcCell) { cell & 0xFFF, pens[FRONT][cell >> 12], false, false };
}

// The four tiles of a large one stand below each other first
static void spritesDraw(struct ArcCanvas* c) {
	for (unsigned at = 3; at + 3 < LIST; at += 4) {
		const uint16_t* const s = board.list + at;
		bool const flipX = s[0] & 0x4000, flipY = s[0] & 0x8000;
		unsigned const side = s[0] & 0x0800 ? 1 : 2, tile = side == 1 ? s[3] : s[3] & 0xFFFCu;
		int const x = (s[2] & 0x1FF) - 9, y = ((240 - (s[0] & 0xFF)) & 0xFF) - TOP;
		for (unsigned i = 0; i < side * side; i++) {
			unsigned const across = i >> 1, down = i & 1;
			arcDraw(c, &hw.small, tile + (flipX ? side - 1 - across : across) * 2 + (flipY ? side - 1 - down : down), pens[SPRITES][s[2] >> 9 & 15], flipX, flipY,
				x + 8 * (int) across, y + 8 * (int) down);
		}
	}
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	static const uint16_t first[3] = { 0x000, 0x200, 0x100 };
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned layer = 0; layer < 3; layer++) {
		for (unsigned i = 0; i < 256; i++) {
			pens[layer][i >> 4][i & 15] = i & 15 || layer == BACK ? (uint16_t) (first[layer] + i) : ARC_CLEAR;
		}
	}
	plainColors(colors, board.color, COLORS, PLAIN_XRGB);
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.large, 32, 32, 0, TOP, false, false, backCell);
	arcMap(&canvas, &hw.large, 32, 32, 0, TOP, false, false, frontCell);
	spritesDraw(&canvas);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	plainLoaded();
	board.bank &= 3;
}

static void unload(void) {
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct Plain with = {     // (60 frames a second are MAME's guess)
		.hertz = CLOCK / 2, .ticks = 60 * 320 * 500, .line = 500, .lines = 320, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT, .rom = 0x40000,
		.ram = { { 0xFFC000, sizeof(board.ram), board.ram }, { 0x100000, 0x1000, board.map[FRONT] }, { 0x101000, 0x1000, board.map[BACK] },
			{ 0x200000, sizeof(board.color), board.color }, { 0x440000, sizeof(board.list), board.list } },
		.ports = { { 0x700000, "DSW1" }, { 0x700002, "DSW2" }, { 0x700004, "P1" }, { 0x700006, "P2" } },
		.asks = { { TOP + HEIGHT, 6 } }, .side = { .oki = { { "oki", 1000000, false, 0.8 } }, .place = bankOf },
		.read = readOther, .write = writeOther, .draw = draw,
	};
	return !strcmp(arcGame.set->machine, "drtomy") && plainPlanes(&hw.small, "gfx1", 8, 4, false, 0) && plainPlanes(&hw.large, "gfx1", 16, 4, false, 0) &&
		plainLoad(&with);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0xFFC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[FRONT], sizeof(board.map[0]), 0x100000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[BACK], sizeof(board.map[0]), 0x101000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x200000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x440000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard drtomyBoard = { "Playmark's board of 1993", load, unload, power, plainFrame, mode };
