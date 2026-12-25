/* Copyright (c) Pierpaolo Prazzoli, David Haywood
 * Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's f32/crospang.cpp and silvmil.cpp (BSD-3-Clause). */

// F2 System's and Para's 68000 boards of 1994 to 1998 (crospang, bestri, silvmil and others): two maps of 16 by 16 tiles and a copy of Data East's
// sprite chip 52. Beside them is a Z80 with a YM3812 or a YM2151 and an MSM6295.

#include "f32.h"
#include "decocopy.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { COLORS = 0x300, MAP = 0x800, FRONT = 0, BACK = 1 };
enum Register { NO_REGISTER, FRONT_X, FRONT_Y, BACK_X, BACK_Y };

static const struct Machine {
	const char* name;
	uint32_t hertz, ram;
	uint8_t at[7];               // what each word from 100000 on is, by enum Register
	bool scrambled;              // the program exchanges some of those registers' bits, and the board does so too
	bool silvmil;                // its sound side, and larger maps
	bool other;                  // its sprites'
	uint32_t soundHertz, chipHertz, voiceHertz;
} machines[] = {
	{ "crospang", 7159090, 0x320000, { 0, FRONT_Y, BACK_X, BACK_Y, FRONT_X }, false, false, false, 3579545, 3579545, 894886 },
	{ "pitapat", 14318181, 0x300000, { 0, FRONT_Y, BACK_X, BACK_Y, FRONT_X }, false, false, false, 3579545, 3579545, 894886 },
	{ "pitapata", 14318181, 0x300000, { 0, FRONT_X, FRONT_Y, BACK_X, BACK_Y }, false, false, false, 3579545, 3579545, 894886 },
	{ "bestri", 7159090, 0x3A0000, { 0, 0, FRONT_X, FRONT_Y, 0, BACK_Y, BACK_X }, true, false, false, 3579545, 3579545, 894886 },
	{ "bestria", 7159090, 0x340000, { 0, 0, 0, FRONT_X, FRONT_Y, BACK_X, BACK_Y }, true, false, false, 3579545, 3579545, 894886 },
	{ "silvmil", 12000000, 0x300000, { 0, FRONT_X, FRONT_Y, BACK_X, BACK_Y }, false, true, false, 4096000, 3579545, 1024000 },
	{ "puzzlove", 12000000, 0x300000, { 0, FRONT_X, FRONT_Y, BACK_X, BACK_Y }, false, true, true, 4000000, 3579545, 1000000 },
	{ "puzzlovek", 12000000, 0x300000, { 0, FRONT_X, FRONT_Y, BACK_X, BACK_Y }, false, true, true, 4000000, 3750000, 1000000 },
};

static struct {
	const struct Machine* m;
	struct ArcTiles tiles, sprites;
} hw;
static struct {
	uint16_t ram[0x8000], color[COLORS], map[2][MAP], list[DECOCOPY_WORDS];
	uint16_t scroll[BACK_Y + 1];
	uint8_t bank[4], which;
	uint8_t odd;
	uint8_t spare[8];
} board;
static struct ArcCanvas canvas;

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == 0x270000 && mask & 0xFF) {
		sideCommand(plainNow(), (uint8_t) data);
	} else if (address == 0x100000) {
		board.which = data >> 8 & 3;
	} else if (address == 0x10000E) {
		board.bank[board.which] = (uint8_t) (data >> 8 & (hw.m->silvmil ? 0x1F : 0xFF));
	} else if (address - 0x100000 < 2 * sizeof(hw.m->at)) {
		board.scroll[hw.m->at[(address - 0x100000) / 2]] = data;
	}
}

// --- The Z80 ---

static uint8_t in(uint16_t port) {
	switch (port & 0xFF) {
	case 0x00: case 0x01: return sideChipRead(sideNow(), 0, port & 1);
	case 0x02: return sideOkiRead(sideNow(), 0);
	case 0x06: return sideTake();
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x00: case 0x01: sideChipWrite(sideNow(), 0, port & 1, data); break;
	case 0x02: sideOkiWrite(sideNow(), 0, data); break;
	default: break;
	}
}

static uint8_t soundRead(uint16_t address) {             // (silvmil has the same as memory)
	return address >= 0xC000 && address < 0xC007 ? in(address == 0xC003 ? 2 : address & 0xFF) : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address >= 0xC000 && address < 0xC004) {
		out(address == 0xC003 ? 2 : address & 0xFF, data);
	}
}

// --- The picture ---

static uint16_t pens[2][16][16];

static struct ArcCell cellOf(unsigned layer, unsigned column, unsigned row) {
	unsigned const x = board.map[layer][(column & 31) | row << 5 | (column & 32) << 5];
	return (struct ArcCell) { (x & 0x3FF) | (uint32_t) board.bank[x >> 10 & 3] << 10, pens[layer][x >> 12], false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(BACK, column, row);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(FRONT, column, row);
}

static void draw(void) {
	static uint16_t dots[320 * 240];
	uint32_t colors[COLORS];
	unsigned const columns = hw.m->silvmil ? 64 : 32;
	unsigned x[2] = { board.scroll[FRONT_X], board.scroll[BACK_X] + 4u }, y[2] = { board.scroll[FRONT_Y] + 8u, board.scroll[BACK_Y] + 8u };
	struct DecoCopy const with = { .tiles = &hw.sprites, .pens = 16, .colors = 64, .right = 5, .down = 7, .other = hw.m->other };
	canvas = (struct ArcCanvas) { .dots = dots, .width = 320, .height = 240 };
	if (hw.m->scrambled) {
		x[FRONT] = ((board.scroll[FRONT_X] & 0x3FFu) ^ 0x1E1) - 1, y[FRONT] = 7u - ((board.scroll[FRONT_Y] & 0x3FFu) ^ 0x0AB);
		x[BACK] = ((board.scroll[BACK_X] & 0x3FFu) ^ 0x3C1) + 3, y[BACK] = 7u - ((board.scroll[BACK_Y] & 0x3FFu) ^ 0x155);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t const red = board.color[i] >> 10 & 31, green = board.color[i] >> 5 & 31, blue = board.color[i] & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned i = 0; i < 256; i++) {
		pens[FRONT][i >> 4][i & 15] = i & 15 ? (uint16_t) (0x100 + i) : ARC_CLEAR, pens[BACK][i >> 4][i & 15] = (uint16_t) (0x200 + i);
	}
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, columns, 32, x[BACK] % (columns * 16), y[BACK] % 512, false, false, backCell);
	arcMap(&canvas, &hw.tiles, columns, 32, x[FRONT] % (columns * 16), y[FRONT] % 512, false, false, frontCell);
	board.odd ^= 1;
	decoCopyDraw(&canvas, &with, board.list, board.odd);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(struct ArcTiles* t, const char* tag, bool sprites) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const half = from ? (uint32_t) from->size * 4 : 0;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .count = from ? (uint32_t) from->size / 128 : 0, .step = 512 };
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (sprites == (i < 2) ? half : 0) + (i & 1 ? 0 : 8);
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 + ((i < 8) == sprites ? 256 : 0), l.y[i] = i * 16;
	}
	return arcTilesLoad(t, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	board.which &= 3, board.odd &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct Machine* const m = hw.m;
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	uint32_t const maps = m->silvmil ? 0x1000 : 0x800;
	struct Plain const with = {
		.hertz = m->hertz, .ticks = 60 * 512 * 1000, .line = 1000, .lines = 512, .bottom = 240, .width = 320, .height = 240, .rom = 0x100000,
		.ram = { { m->ram, 0x10000, board.ram }, { 0x120000, maps, board.map[FRONT] }, { 0x122000, maps, board.map[BACK] }, { 0x200000, 2 * COLORS, board.color },
			{ 0x210000, 0x800, board.list } },
		.ports = { { 0x280000, "P1_P2" }, { 0x280002, "COIN" }, { 0x280004, "DSW" } }, .asks = { { 240, 6 } },
		.side = { .hertz = m->soundHertz, .chip = m->silvmil ? SIDE_2151 : SIDE_3812, .chips = 1, .asks = 1, .chipHertz = m->chipHertz,
			.gain = m->silvmil ? 0.25 : 1.0, .oki = { { "oki", m->voiceHertz, true, m->silvmil ? 0.25 : 1.0 } } },
		.write = writeOther, .draw = draw,
	};
	if (!sound || sound->size < 0xC000 || !tilesLoad(&hw.tiles, "tiles", false) || !tilesLoad(&hw.sprites, "sprites", true) || !plainLoad(&with)) {
		return false;
	}
	arcZ80Map(&sideBus, 0x0000, 0xBFFF, sound->data, NULL);
	if (m->silvmil) {
		arcZ80Map(&sideBus, 0xD000, 0xD7FF, sideRam, sideRam);
		sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	} else {
		arcZ80Map(&sideBus, 0xC000, 0xC7FF, sideRam, sideRam);
		sideBus.in = in, sideBus.out = out;
	}
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(arcGame.set->machine, machines[i].name) ? hw.m : &machines[i];
	}
	if (!hw.m || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.m->ram };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[FRONT], sizeof(board.map[FRONT]), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[BACK], sizeof(board.map[BACK]), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	for (unsigned i = 0; i < 4; i++) {
		board.bank[i] = (uint8_t) (hw.m->silvmil ? 0 : i);
	}
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard f32Board = { "F2 System's and Para's 68000 boards", load, unload, power, plainFrame, mode };
