/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's yunsung/yunsung8.cpp (BSD-3-Clause). */

// Yun Sung's Z80 boards of 1995 (magix, cannball): two maps of 512 by 256 dots that don't move, one with 256 colors a tile and one with 16, and no
// sprites. A second Z80 has a YM3812 and an MSM5205.

#include "yunsung8.h"
#include "../msm5205.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 384, HEIGHT = 240, LEFT = 64, TOP = 8, BACK = 0, TEXT = 1, CELLS = 0x800, BANK = 0x4000, BANKS = 8, COLORS = 0x800, OFF = 0x10 };

static struct {
	const uint8_t *rom, *sound;
	struct ArcTiles tiles[2];
} hw;
static struct {
	uint8_t ram[0x2000], colors[2][COLORS], cells[2][2 * CELLS], kinds[2][CELLS];
	uint8_t bank;            // and which maps are off, from bit 4 on
	uint8_t view;            // what lies behind the two windows
	uint8_t turned;
	uint8_t voiceBank, silent, nibbles, second;
	uint8_t spare;
	struct Msm5205 msm;
} board;

// --- The main Z80 ---

static void banksSet(void) {
	unsigned const map = board.view & 1 ? BACK : TEXT, colors = board.view >> 1 & 1;
	arcZ80Map(&plainBus, 0x8000, 0xBFFF, hw.rom + board.bank % BANKS * BANK, NULL);
	arcZ80Map(&plainBus, 0xC000, 0xC7FF, board.colors[colors], board.colors[colors]);
	arcZ80Map(&plainBus, 0xC800, 0xCFFF, board.kinds[map], board.kinds[map]);
	arcZ80Map(&plainBus, 0xD000, 0xDFFF, board.cells[map], board.cells[map]);
	arcZ80Map(&sideBus, 0x8000, 0xBFFF, hw.sound + board.voiceBank * BANK, NULL);
}

static void bankWrite(uint8_t data) {
	board.bank = data & 0x37;
	banksSet();
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address == 1) {
		bankWrite(data);
	}
}

static uint8_t in(uint16_t port) {
	static const char* const tags[5] = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" };
	return (port & 0xFF) < 5 ? (uint8_t) *arcPort(tags[port & 0xFF]) : 0;
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0: board.view = data & 3; banksSet(); break;
	case 1: bankWrite(data); break;
	case 2: sideCommand(plainNow(), data); break;
	case 6: board.turned = data & 1; break;
	case 7: plainServed(PLAIN_INT); break;
	default: break;
	}
}

// --- The Z80 of the sound ---

static uint8_t soundRead(uint16_t address) {
	return address == 0xF800 ? sideTake() : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xE000: board.silent = data >> 5 & 1; board.voiceBank = data & 7; banksSet(); break;
	case 0xE400: board.nibbles = data; break;
	case 0xEC00: case 0xEC01: sideChipWrite(sideNow(), 0, address & 1, data); break;
	default: break;
	}
}

static int drop(void) {      // (a flip-flop gives every second nibble's edge to the Z80)
	board.second ^= 1;
	if (board.second) {
		sideNmi();
	}
	if (board.silent) {
		msm5205Reset(&board.msm);
		return 0;
	}
	return msm5205Next(&board.msm, board.second ? board.nibbles >> 4 : board.nibbles & 15);
}

// --- The picture ---

static uint16_t pens[2][64][256];

static struct ArcCell cellOf(unsigned map, unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	return (struct ArcCell) { board.cells[map][2 * at] | (uint32_t) board.cells[map][2 * at + 1] << 8, pens[map][board.kinds[map][at] & (map == BACK ? 7 : 63)], false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(BACK, column, row);
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return cellOf(TEXT, column, row);
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		const uint8_t* const two = board.colors[i / 0x400] + i % 0x400 * 2;
		uint32_t const color = two[0] | (uint32_t) two[1] << 8, red = color & 31, green = color >> 5 & 31, blue = color >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		pens[BACK][i >> 8][i & 255] = (uint16_t) i;
	}
	for (unsigned i = 0; i < 64 * 16; i++) {
		pens[TEXT][i >> 4][i & 15] = i & 15 ? (uint16_t) i : ARC_CLEAR;
	}
	arcCanvasStart(&canvas, 0);
	if (!(board.bank & OFF)) {
		arcMap(&canvas, &hw.tiles[BACK], 64, 32, LEFT, TOP, board.turned, board.turned, backCell);
	}
	if (!(board.bank & OFF << 1)) {
		arcMap(&canvas, &hw.tiles[TEXT], 64, 32, LEFT, TOP, board.turned, board.turned, textCell);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const back = arcMemory("bgfx"), *const text = arcMemory("text");
	uint32_t const quarter = back ? (uint32_t) back->size * 2 : 0, half = text ? (uint32_t) text->size * 4 : 0;
	struct ArcLayout b = { .width = 8, .height = 8, .planes = 8, .count = quarter / 128, .step = 128 };
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128 };
	static const uint8_t order[4] = { 4, 0, 12, 8 };
	for (unsigned i = 0; i < 8; i++) {
		b.plane[i] = i, b.x[i] = i % 4 * quarter + i / 4 * 8, b.y[i] = i * 16;
		t.plane[i % 4] = i % 4, t.x[i] = order[i / 4 * 2 + i % 2] + (i % 4 < 2 ? half : 0), t.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.tiles[BACK], back, &b) && arcTilesLoad(&hw.tiles[TEXT], text, &t);
}

static void stateLoaded(void) {
	plainLoaded();
	msm5205Loaded(&board.msm);
	board.voiceBank &= 7, board.second &= 1, board.turned &= 1;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles[BACK]);
	arcTilesFree(&hw.tiles[TEXT]);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	struct Plain const with = {              // (how many dots and lines the picture has is MAME's guess)
		.z80 = true, .hertz = 8000000, .ticks = 8000000, .line = 512, .lines = 262, .bottom = 248, .width = WIDTH, .height = HEIGHT, .rom = BANKS * BANK,
		.asks = { { 248, PLAIN_INT } }, .stay = true,
		.side = { .hertz = 4000000, .latch = SIDE_INT, .chip = SIDE_3812, .chips = 1, .chipHertz = 4000000, .gain = 1.0,
			.dropHertz = 400000, .dropClocks = 96, .dropGain = 0.8, .drop = drop },
		.draw = draw,
	};
	if (strcmp(arcGame.set->machine, "yunsung8") || !sound || sound->size < BANKS * BANK || !tilesLoad() || !plainLoad(&with)) {
		return false;
	}
	hw.rom = rom->data, hw.sound = sound->data;
	arcZ80Map(&plainBus, 0x0000, 0x7FFF, hw.rom, NULL);
	arcZ80Map(&plainBus, 0xE000, 0xFFFF, board.ram, board.ram);
	plainBus.writeOther = writeOther, plainBus.in = in, plainBus.out = out;
	arcZ80Map(&sideBus, 0x0000, 0x7FFF, hw.sound, NULL);
	arcZ80Map(&sideBus, 0xF000, 0xF7FF, sideRam, sideRam);
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.colors[0], sizeof(board.colors), 0 };
	arcWatched[2] = (struct ArcWork) { board.cells[0], sizeof(board.cells), 0 };
	arcWatched[3] = (struct ArcWork) { board.kinds[0], sizeof(board.kinds), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
	msm5205Reset(&board.msm);
	banksSet();
}

static void mode(void) {
}

const struct ArcBoard yunsung8Board = { "Yun Sung's Z80 boards", load, unload, power, plainFrame, mode };
