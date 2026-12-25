/* Copyright (c) David Haywood, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's playmark/powerbal.cpp (BSD-3-Clause). */

// Playmark's 68000 boards with one map (powerbal of 1994, magicstk, hotminda), and a copy of one of NMK's games on the same hardware (atombjt): tiles of 8 by
// 8 dots, 16 banks of them, before them a list of sprites, and an MSM6295 whose second half is one of a few parts of its ROM.

#include "powerbal.h"
#include "../eeprom.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { MOST = 384, HIGHEST = 240, CELLS = 0x800, LIST = 0x800, COLORS = 0x200, PART = 0x20000, CLOCK = 12000000, FRAMES = 61, LINES = 253, LINE = 800, MILLION = 1000000 };
static const struct Machine {
	const char* name;
	uint32_t rom, ram, ramSize, map, list, extra, extraSize, banks;
	uint16_t width, height;
	uint8_t top, level, clear;      // the first line, the interrupt at the blank, and which of a sprite's colors is none
	bool columns;                   // the map's cells go down first
	int16_t mapX, mapY, spriteX, spriteY;
} machines[] = {
	{ "powerbal", 0x80000, 0xF0000, 0x10000, 0x98000, 0x101000, 0x99000, 0x3000, 0x94004, 320, 240, 0, 2, 0, false, 0, 16, -43, 224 },
	{ "magicstk", 0x40000, 0xE0000, 0x20000, 0x98180, 0x100000, 0, 0, 0x94004, 320, 240, 0, 2, 0, false, 0, 0, -43, 227 },
	{ "atombjt", 0x40000, 0xF0000, 0x10000, 0x9C000, 0x101000, 0x100000, 0x1000, 0x94000, 384, 224, 16, 6, 15, true, -64, 0, 12, 241 },
};

static struct {
	const struct Machine* machine;
	struct ArcTiles tiles, sprites;
	uint8_t parts;                  // of the MSM6295's ROM
	const uint32_t* inputs;
	bool settings;                  // a 93C46 keeps them
} hw;
static struct {
	uint16_t ram[0x10000], extra[0x1800], more[0x800], map[CELLS], list[LIST], color[COLORS];
	uint8_t tiles, part;
	uint8_t spare[6];
} board;
static struct Eeprom settings;

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * MILLION / (FRAMES * LINES * LINE));
}

static uint32_t partOf(unsigned n, uint32_t at) {
	(void) n;
	return at < PART ? at : board.part * PART + at - PART;
}

// magicstk's: what it keeps, and the blank. (MAME's lasts for 2.5 ms)
static uint16_t inputs(void) {
	uint64_t const now = plainNow();
	bool const blank = arcMameLike ? microseconds(now) < 2500 : now < (LINES - HIGHEST) * LINE;
	uint16_t const pins = (uint16_t) (*hw.inputs & ~0x41u);
	return hw.settings ? (uint16_t) (pins | (eepromOut(&settings, microseconds(now)) ? 1 : 0) | (blank ? 0 : 0x40)) : (uint16_t) *hw.inputs;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	return address == 0xC2014 ? inputs() : address == 0xC201E ? sideOkiRead(plainNow(), 0) : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == hw.machine->banks) {
		board.tiles = hw.machine->banks == 0x94004 ? data >> 12 : data & 15;
	} else if (address == 0xC2014 && mask & 0xFF && hw.settings) {
		eepromSet(&settings, data & 8, !(data & 4), data & 2, microseconds(plainNow()));
	} else if (address == 0xC201C) {
		sideOkiTo(plainNow(), 0);
		board.part = data & 3 & (hw.parts - 1);
	} else if (address == 0xC201E && mask & 0xFF) {
		sideOkiWrite(plainNow(), 0, (uint8_t) data);
	}
}

static void settingsFrame(uint32_t ticks, int32_t* sums, unsigned n) {
	(void) sums, (void) n;
	eepromFrame(&settings, microseconds(ticks));
}

// --- The picture ---

static uint16_t pens[2][16][16];

static struct ArcCell cellOf(unsigned column, unsigned row) {
	uint16_t const cell = board.map[hw.machine->columns ? column * 32 + row : row * 64 + column];
	return (struct ArcCell) { (cell & 0x7FFu) | (uint32_t) board.tiles << 11 | (cell & 0x800u) << 4, pens[0][cell >> 12], false, false };
}

static void draw(void) {
	static uint16_t dots[MOST * HIGHEST];
	static uint32_t colors[COLORS];
	const struct Machine* const m = hw.machine;
	struct ArcCanvas canvas = { .dots = dots, .width = m->width, .height = m->height };
	for (unsigned i = 0; i < 256; i++) {
		pens[0][i >> 4][i & 15] = (uint16_t) i, pens[1][i >> 4][i & 15] = (i & 15) == m->clear ? ARC_CLEAR : (uint16_t) (0x100 + i);
	}
	plainColors(colors, board.color, COLORS, PLAIN_RGBRGBX);
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, (unsigned) m->mapX, (unsigned) (m->mapY + m->top), false, false, cellOf);
	for (unsigned i = 4; i < LIST && !(board.list[i - 1] & 0x8000); i += 4) {
		uint16_t const y = board.list[i - 1], x = board.list[i + 1];
		int const down = ((232 - y) & 0xFF) + m->spriteY - 232 - m->top;
		arcDraw(&canvas, &hw.sprites, board.list[i + 2], pens[1][x >> 12], y & 0x4000, false, (x & 0x1FF) + m->spriteX, down);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	plainLoaded();
	eepromLoaded(&settings);
	board.tiles &= 15, board.part &= (uint8_t) (hw.parts - 1);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct ArcMemory* const oki = arcMemory("oki");
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !oki || oki->size < 2 * PART) {
		return false;
	}
	const struct Machine* const m = hw.machine;
	hw.settings = m->map == 0x98180, hw.parts = oki->size < 4 * PART ? 2 : 4, hw.inputs = arcPort("IN2");
	const struct Plain with = {     // (powerbal's board was measured: 61 frames, 15,450 lines a second)
		.hertz = CLOCK, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = HIGHEST, .width = m->width, .height = m->height, .rom = m->rom,
		.ram = { { m->ram, m->ramSize, board.ram }, { 0x88000, sizeof(board.color), board.color }, { m->map, sizeof(board.map), board.map },
			{ m->list, sizeof(board.list), board.list }, { m->extra, m->extraSize, board.extra },
			{ m->columns ? 0x9D000 : 0x103000, m->map == 0x98180 ? 0 : 0x1000, m->columns ? board.map : board.more } },
		.ports = { { 0xC2010, "IN0" }, { 0xC2012, "IN1" }, { 0xC2016, "DSW1" }, { 0xC2018, "DSW2" } },
		.asks = { { HIGHEST, m->level } }, .side = { .oki = { { "oki", 1000000, true, 1.0 } }, .place = partOf },
		.read = readOther, .write = writeOther, .draw = draw, .mix = settingsFrame,
	};
	return plainPlanes(&hw.tiles, "tiles", 8, 4, true, 0) && plainPlanes(&hw.sprites, "sprites", 16, 4, true, 0) && plainLoad(&with);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	memset(&settings, 0, sizeof(settings));
	arcKept = (struct ArcKept) { settings.data, hw.settings ? sizeof(settings.data) : 0 };
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, hw.machine->ramSize, hw.machine->ram };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.machine->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x88000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), hw.machine->map };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), hw.machine->list };
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.part = 1;
	eepromPower(&settings, EEPROM_WORDS);
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard powerbalBoard = { "Playmark's boards with one map", load, unload, power, plainFrame, mode };
