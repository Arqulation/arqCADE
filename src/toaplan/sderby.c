/* Copyright (c) David Haywood, Roberto Fresca
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's playmark/sderby.cpp (BSD-3-Clause). */

// Playmark's 68000 boards of 1996 for games of chance (sderby, spacewin, shinygld, luckboom): three maps and a list of sprites, all with 32 colors a tile
// out of the same ROMs, an MSM6295, and a RAM with a battery.

#include "sderby.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, HEIGHT = 240, LEFT = 32, TOP = 24, LIST = 0x800, CELLS = 0x800, COLORS = 0x800, KEPT = 0x400, SHADES = 32, END = 0x2000,
	CLOCK = 12000000, MEASURED = 57470, SMALL = 0x4000, LARGE = 0x10000,
};
enum { BACK, MIDDLE, FRONT, SPRITES };  // whose colors are which quarter
static const struct Machine {
	const char* name;
	uint32_t rom, ram, ramSize, kept, list;
	uint8_t level;                  // the interrupt at the blank
	bool over;                      // the sprites are before the middle map, not behind it
} machines[] = {
	{ "sderby", 0x80000, 0xFFC000, SMALL, 0xD00000, 0x200000, 2, false }, { "sderbya", 0x80000, 0xCFC000, SMALL, 0xCF0000, 0x200000, 2, false },
	{ "luckboom", 0x80000, 0xFF0000, LARGE, 0xE00000, 0x200000, 4, false }, { "spacewin", 0x40000, 0x8FC000, SMALL, 0x8F0000, 0x800000, 2, true },
	{ "shinygld", 0x40000, 0x7F0000, LARGE, 0x700000, 0x400000, 4, false },
};

static struct {
	const struct Machine* machine;
	struct ArcTiles small, large;
	const uint32_t* inputs;
} hw;
static struct {
	uint16_t ram[LARGE / 2], kept[KEPT], extra[0x100], map[3][2 * CELLS], list[LIST], color[COLORS];
	uint16_t scroll[6];             // of the front, the middle and the back map
	uint16_t spare[2];
} board;

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address == 0x30800E) {
		return sideOkiRead(plainNow(), 0);
	}
	// (what is at the others isn't known: the hopper and what takes notes, probably. The programs start over if they hear of a fault)
	return address == 0x308000 ? (uint16_t) *hw.inputs : address > 0x308000 && address < 0x30800E ? 0xFFFF : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == 0x30800E && mask & 0xFF) {
		sideOkiWrite(plainNow(), 0, (uint8_t) data);
	}
}

// --- The picture ---

static uint16_t pens[4][16][SHADES];
static unsigned drawn;                  // which map it is

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint16_t* const cell = board.map[drawn] + (row * (drawn == FRONT ? 64 : 32) + column) * 2;
	return (struct ArcCell) { cell[0], pens[drawn][cell[1] & 15], false, false };
}

static void mapDraw(struct ArcCanvas* c, unsigned map) {
	const uint16_t* const scroll = board.scroll + 2 * (FRONT - map);
	bool const front = map == FRONT;
	drawn = map;
	arcMap(c, front ? &hw.small : &hw.large, front ? 64 : 32, 32, scroll[0] + LEFT + 2 + 2 * (FRONT - map), scroll[1] + TOP - 8u, false, false, cellOf);
}

static void spritesDraw(struct ArcCanvas* c) {
	for (unsigned i = 4; i < LIST; i += 4) {
		uint16_t const y = board.list[i - 1], x = board.list[i + 1];
		if (y == END) {
			return;
		}
		arcDraw(c, &hw.large, board.list[i + 2], pens[SPRITES][x >> 10 & 15], y & 0x4000, false, (x & 0x1FF) - 23 - LEFT, ((240 - y) & 0xFF) - TOP);
	}
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 9][i >> 5 & 15][i & 31] = i & 31 || i >> 9 == BACK ? (uint16_t) i : ARC_CLEAR;
	}
	plainColors(colors, board.color, COLORS, PLAIN_RGBX);
	arcCanvasStart(&canvas, 0);
	mapDraw(&canvas, BACK);
	if (hw.machine->over) {
		mapDraw(&canvas, MIDDLE);
		spritesDraw(&canvas);
	} else {
		spritesDraw(&canvas);
		mapDraw(&canvas, MIDDLE);
	}
	mapDraw(&canvas, FRONT);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void unload(void) {
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		return false;
	}
	const struct Machine* const m = hw.machine;
	struct Plain with = {           // (60 frames a second are MAME's guess)
		.hertz = CLOCK, .ticks = CLOCK, .line = 500, .lines = 400, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT, .rom = m->rom,
		.ram = { { m->ram, m->ramSize, board.ram }, { m->kept, sizeof(board.kept), board.kept }, { 0x100000, 0x1000, board.map[BACK] },
			{ 0x101000, 0x1000, board.map[MIDDLE] }, { 0x102000, 0x2000, board.map[FRONT] }, { 0x104000, sizeof(board.scroll), board.scroll },
			{ m->list, sizeof(board.list), board.list }, { 0x380000, sizeof(board.color), board.color }, { 0xD00000, m->over ? sizeof(board.extra) : 0, board.extra } },
		.asks = { { TOP + HEIGHT, m->level } }, .side = { .oki = { { "oki", 1056000, true, 1.0 } } }, .read = readOther, .write = writeOther, .draw = draw,
	};
	if (!strcmp(m->name, "shinygld")) {     // its board was measured: 57.47 frames a second, which 272 lines of 768 clocks nearly have
		with.ticks = arcMameLike ? MEASURED * 200 : CLOCK, with.line = arcMameLike ? 400 : 768, with.lines = arcMameLike ? 500 : 272;
	}
	hw.inputs = arcPort("IN0");
	return plainPlanes(&hw.small, "gfx", 8, 5, true, 0) && plainPlanes(&hw.large, "gfx", 16, 5, true, 0) && plainLoad(&with);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	memset(board.kept, 0, sizeof(board.kept));
	arcKept = (struct ArcKept) { (uint8_t*) board.kept, sizeof(board.kept) };
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, hw.machine->ramSize, hw.machine->ram };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.machine->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.kept, sizeof(board.kept), hw.machine->kept };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[BACK], 0x1000, 0x100000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[MIDDLE], 0x1000, 0x101000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.map[FRONT], 0x2000, 0x102000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), hw.machine->list };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x380000 };
	arcStatePart(&board, sizeof(board), plainLoaded);
	return true;
}

static void power(void) {
	static uint16_t kept[KEPT];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard sderbyBoard = { "Playmark's boards for games of chance", load, unload, power, plainFrame, mode };
