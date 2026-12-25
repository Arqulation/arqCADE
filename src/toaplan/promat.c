/* Copyright (c) David Haywood
 * Copyright (c) Mariusz Wojcieszek, David Haywood, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's promat/1945kiii.cpp and 3x3puzzl.cpp (BSD-3-Clause). */

// Promat's and Oriental Soft's boards with an SPR800E (1945kiii, slspirit, flagrall), and Ace's (3x3puzzl): a 68000 and one or two MSM6295s. The
// picture is made of a copy of the map and of the sprites that the program has taken when it is ready. Every tile has 256 colors.

#include "promat.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { BANK = 0x40000, COLORS = 0x300, LIST = 0x800, MAP = 0x400, TEXT = 0x800, SPRITE_CLOCKS = 4 + 128, MAPS = 3 };
enum Kind { TWO_VOICES, ONE_VOICE, THREE_MAPS };

static struct {
	enum Kind kind;
	uint32_t clocks;                             // that the sprites have: a frame's
	struct ArcTiles sprites, tiles[MAPS];
} hw;
static struct {
	uint16_t ram[0x8000], other[0x8000], color[COLORS], list[2][LIST], map[0x800], text[2][TEXT];
	uint16_t shownList[2][LIST], shownMap[MAP], shownText[2][TEXT];
	uint16_t right, down, control;
	uint8_t bank[2], taken;
	uint8_t spare[5];
} board;

static uint32_t bankOf(unsigned n, uint32_t at) {
	return board.bank[n] * BANK + at;
}

// --- The registers ---

static void copy(void) {
	memcpy(board.shownList, board.list, sizeof(board.shownList));
	memcpy(board.shownMap, board.map, sizeof(board.shownMap));
	memcpy(board.shownText, board.text, sizeof(board.shownText));
}

static void copyAtEdge(bool line) {
	if (line && !board.taken) {
		copy();
	}
	board.taken = line;
}

static void banksSet(uint8_t first, uint8_t second) {
	if (first != board.bank[0]) {
		sideOkiTo(plainNow(), 0);
	}
	if (second != board.bank[1]) {
		sideOkiTo(plainNow(), 1);
	}
	board.bank[0] = first, board.bank[1] = second;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address) {
	case 0x4C0000: return hw.kind == THREE_MAPS ? 0 : sideOkiRead(plainNow(), 0);
	case 0x500000: return hw.kind == TWO_VOICES ? sideOkiRead(plainNow(), 1) : 0;
	case 0x700000: return hw.kind == THREE_MAPS ? sideOkiRead(plainNow(), 0) : 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	switch (address) {
	case 0x340000: board.right = data; break;
	case 0x380000: board.down = data; break;
	case 0x3C0000:
		if (hw.kind == TWO_VOICES) {
			copyAtEdge(data & 1);
			banksSet(data >> 1 & 1, data >> 2 & 1);
		} else {
			copyAtEdge(!(data & mask & 0x20));
			banksSet((data & mask) >> 1 & 3, 0);
		}
		break;
	case 0x4C0000:                               // (with TWO_VOICES a byte at either address, and its program takes the even one)
		if (mask & 0xFF || hw.kind == TWO_VOICES) {
			sideOkiWrite(plainNow(), 0, (uint8_t) data);
		}
		break;
	case 0x500000:
		if (hw.kind == TWO_VOICES) {
			sideOkiWrite(plainNow(), 1, (uint8_t) data);
		}
		break;
	default: break;
	}
}

static void threeMapsWrite(uint32_t address, uint16_t data, uint16_t mask) {
	switch (address) {
	case 0x400000: board.right = data; break;
	case 0x480000: board.down = data; break;
	case 0x700000:
		if (mask & 0xFF) {
			sideOkiWrite(plainNow(), 0, (uint8_t) data);
		}
		break;
	case 0x800000:
		plainPut(&board.control, data, mask);
		banksSet(data >> 1 & 3, 0);
		break;
	default: break;
	}
}

static void threeMapsBlank(void) {
	if (board.control & 0x20) {
		copy();
	}
}

// --- The picture ---

static uint16_t pens[MAPS + 1][256];             // each map's, and those of a sprite that is one color
static struct ArcCanvas canvas;

static struct ArcCell cellOf(unsigned column, unsigned row) {
	return (struct ArcCell) { board.shownMap[row * 32 + column], pens[0], false, false };
}

static struct ArcCell textOf(unsigned column, unsigned row) {
	return (struct ArcCell) { board.shownText[0][row * 64 + column], pens[1], false, false };
}

static struct ArcCell textOf2(unsigned column, unsigned row) {
	return (struct ArcCell) { board.shownText[1][row * 64 + column], pens[2], false, false };
}

static void spritesDraw(void) {
	uint32_t const most = hw.clocks / SPRITE_CLOCKS;
	for (unsigned i = 0; i < LIST && i < most; i++) {
		unsigned const first = board.shownList[0][i], second = board.shownList[1][i];
		int const x = (int) (first >> 8 | (second & 1) << 8), y = first & 0xFF;
		const uint16_t* const with = pens[second & 0x8000 ? MAPS : 1];
		for (unsigned k = 0; k < 4; k++) {       // (they come in again on the other side)
			arcDraw(&canvas, &hw.sprites, second >> 1 & 0x3FFF, with, false, false, x - (k & 2 ? 0x200 : 0), y - (k & 1 ? 0x100 : 0));
		}
	}
}

static void draw(void) {
	static uint16_t dots[512 * 240];
	uint32_t colors[COLORS];
	bool const wide = hw.kind == THREE_MAPS && board.control & 0x10;
	arcOutput.width = wide ? 512 : 320;
	canvas = (struct ArcCanvas) { .dots = dots, .width = arcOutput.width, .height = arcOutput.height };
	for (unsigned i = 0; i < COLORS; i++) {
		uint16_t const x = board.color[i];
		uint32_t const red = x & 31, green = x >> 5 & 31, blue = x >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned i = 0; i < 256; i++) {
		pens[0][i] = (uint16_t) i;
		pens[1][i] = i ? (uint16_t) (0x100 + i) : ARC_CLEAR, pens[2][i] = i ? (uint16_t) (0x200 + i) : ARC_CLEAR;
		pens[MAPS][i] = i ? 0x1FF : ARC_CLEAR;
	}
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles[0], 32, 32, board.right, board.down, false, false, cellOf);
	if (hw.kind == THREE_MAPS) {
		arcMap(&canvas, &hw.tiles[1], 64, 32, 0, 0, false, false, textOf);
		arcMap(&canvas, &hw.tiles[2], 64, 32, 0, 0, false, false, textOf2);
	} else {
		spritesDraw();
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	plainLoaded();
	board.bank[0] &= 3, board.bank[1] &= 1, board.taken &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static const struct Plain two = {
	.hertz = 16000000, .ticks = 27000000, .line = 432 * 4, .lines = 262, .bottom = 224, .width = 320, .height = 224, .rom = 0x100000,
	.ram = { { 0x100000, 0x10000, board.ram }, { 0x8C0000, 0x10000, board.other }, { 0x200000, 0x400, board.color }, { 0x240000, 0x1000, board.list[0] },
		{ 0x280000, 0x1000, board.list[1] }, { 0x2C0000, 0x1000, board.map } },
	.ports = { { 0x400000, "INPUTS" }, { 0x440000, "SYSTEM" }, { 0x480000, "DSW" } }, .asks = { { 224, 4 } },
	.side = { .oki = { { "oki1", 1000000, true, 1.0 }, { "oki2", 1000000, true, 1.0 } }, .place = bankOf },
	.read = readOther, .write = writeOther, .draw = draw,
};
static const struct Plain one = {
	.hertz = 16000000, .ticks = 27000000, .line = 432 * 4, .lines = 315, .bottom = 240, .width = 320, .height = 240, .rom = 0x100000,
	.ram = { { 0x100000, 0x10000, board.ram }, { 0x200000, 0x400, board.color }, { 0x240000, 0x1000, board.list[0] }, { 0x280000, 0x1000, board.list[1] },
		{ 0x2C0000, 0x1000, board.map } },
	.ports = { { 0x400000, "INPUTS" }, { 0x440000, "SYSTEM" }, { 0x480000, "DSW" } }, .asks = { { 240, 4 } },
	.side = { .oki = { { "oki1", 1000000, true, 1.0 } }, .place = bankOf },
	.read = readOther, .write = writeOther, .draw = draw,
};
static const struct Plain three = {              // (nobody has measured its picture)
	.hertz = 10000000, .ticks = 60 * 256 * 1000, .line = 1000, .lines = 256, .bottom = 240, .width = 320, .height = 240, .rom = 0x080000,
	.ram = { { 0x100000, 0x10000, board.ram }, { 0x300000, 0x600, board.color }, { 0x200000, 0x800, board.map }, { 0x201000, 0x1000, board.text[0] },
		{ 0x202000, 0x1000, board.text[1] } },
	.guessed = 2500, .ports = { { 0x280000, "VBLANK" }, { 0x500000, "P1" }, { 0x580000, "SYS" }, { 0x600000, "DSW01" } }, .asks = { { 240, 4 } },
	.side = { .oki = { { "oki", 1000000, true, 1.0 } }, .place = bankOf },
	.read = readOther, .write = threeMapsWrite, .draw = draw, .blank = threeMapsBlank,
};

static bool load(char* problem, size_t size) {
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(name, "k3") ? TWO_VOICES : !strcmp(name, "flagrall") ? ONE_VOICE : THREE_MAPS;
	const struct Plain* const p = hw.kind == TWO_VOICES ? &two : hw.kind == ONE_VOICE ? &one : &three;
	bool const known = hw.kind != THREE_MAPS || !strcmp(name, "_3x3puzzle");
	bool const tiles = hw.kind == THREE_MAPS ? plainRaw(&hw.tiles[0], "tiles1", 16) && plainRaw(&hw.tiles[1], "tiles2", 8) && plainRaw(&hw.tiles[2], "tiles3", 8)
		: plainRaw(&hw.sprites, "sprites", 16) && plainRaw(&hw.tiles[0], "tiles", 16);
	if (!known || !tiles || !plainLoad(p)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	hw.clocks = 432u * p->lines;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x100000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard promatBoard = { "Promat's 68000 boards", load, unload, power, plainFrame, mode };
