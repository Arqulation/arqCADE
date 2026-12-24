/* Copyright (c) Brad Oliver
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's comad/zerozone.cpp (BSD-3-Clause). */

// Comad's EDIT00 of 1993 (zerozone, lvgirl94): a 68000 with one map of tiles that doesn't move, and a Z80 with an MSM6295.

#include "zerozone.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { LEFT = 8, WIDTH = 368, HEIGHT = 224, TOP = 16, COLORS = 0x100, CLOCK = 10000000, CRYSTAL = 16000000, FRAMES = 60, LINES = 256, LINE = 625 };

static struct {
	struct ArcTiles tiles;
} hw;
static struct {
	uint16_t ram[0x8000], map[0x1900], color[COLORS], unread[0x400], unknown;
	uint8_t bank;                           // of the tiles
	uint8_t spare;
} board;

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == 0x084000 && mask >> 8) {
		sideCommand(plainNow(), data >> 8);
		sideAsk(plainNow());
	} else if (address == 0x0B4000 && mask & 0xFF) {
		board.bank = data & 7;
	}
}

static uint8_t soundRead(uint16_t address) {
	return address == 0x9800 ? sideOkiRead(sideNow(), 0) : address == 0xA000 ? sideTake() : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address == 0x9800) {
		sideOkiWrite(sideNow(), 0, data);
	}
}

// --- The picture ---

static uint16_t pens[16][16];

static struct ArcCell cellOf(unsigned column, unsigned row) {
	uint16_t const cell = board.map[column * 32 + row];
	return (struct ArcCell) { (cell & 0x7FF) | (cell & 0x800 ? (uint32_t) board.bank << 11 : 0), pens[cell >> 12], false, false };
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	plainColors(colors, board.color, COLORS, PLAIN_RGBRGBX);
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 4][i & 15] = (uint16_t) i;
	}
	arcCanvasStart(&c, 0);
	arcMap(&c, &hw.tiles, 64, 32, LEFT, TOP, false, false, cellOf);
	arcCanvasShow(&c, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory* const from = arcMemory("gfx");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = from ? (uint32_t) from->size / 32 : 0, .step = 256, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i * 4, l.y[i] = i * 32;
	}
	return from && arcTilesLoad(&hw.tiles, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	board.bank &= 7;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	struct Plain const with = {                 // (60 frames a second are MAME's guess)
		.hertz = CLOCK, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT, .rom = 0x20000,
		.ram = { { 0x0C0000, sizeof(board.ram), board.ram }, { 0x09CE00, sizeof(board.map), board.map }, { 0x088000, sizeof(board.color), board.color },
			{ 0x0F8000, sizeof(board.unread), board.unread }, { 0x098000, sizeof(board.unknown), &board.unknown } },
		.ports = { { 0x080000, "SYSTEM" }, { 0x080002, "INPUTS" }, { 0x080008, "DSWB" }, { 0x08000A, "DSWA" } }, .asks = { { TOP + HEIGHT, 1 } },
		.side = { .hertz = CRYSTAL / 4, .oki = { { "oki", CRYSTAL / 16, true, 1.0 } } },
		.write = writeOther, .draw = draw,
	};
	if (strcmp(arcGame.set->machine, "zerozone") || !sound || sound->size < 0x8000 || !tilesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcZ80Map(&sideBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&sideBus, 0x8000, 0x87FF, sideRam, sideRam);
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x0C0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x09CE00 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x088000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard zerozoneBoard = { "Comad's EDIT00", load, unload, power, plainFrame, mode };
