/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's yunsung/nmg5.cpp (BSD-3-Clause). */

// Yun Sung's 68000 boards of 1997 to 2002 (nmg5, searchey, pclubys, garogun and others): two maps of small tiles with 256 colors, a picture of 512 by 256
// dots with 16 colors, and a copy of Data East's sprite chip 52, in an order that a register gives. Beside them is a Z80 with a YM3812 and an MSM6295.

#include "nmg5.h"
#include "decocopy.h"
#include "plain.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COLORS = 0x400, CELLS = 0x1000, DOTS = 0x8000, BANK = 0x40000, PICTURE = 0x300, AS_USUAL = 7 };

static struct {
	uint32_t registers;                      // where they begin
	uint8_t guard;                           // what the board answers the program's question with
	struct ArcTiles tiles, sprites;
} hw;
static struct {
	uint16_t ram[0x8000], color[COLORS], list[DECOCOPY_WORDS], map[2][CELLS], dots[DOTS], scroll[4];
	uint8_t asked, order, tileBank, voiceBank;
	uint8_t odd;
	uint8_t spare[3];
} board;
static struct ArcCanvas canvas;

static uint32_t bankOf(unsigned n, uint32_t at) {
	(void) n;
	return board.voiceBank * BANK + at;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	return address == hw.registers + 4 ? hw.guard | board.asked : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const scroll = hw.registers == 0x180000 ? 0x300002 : 0x500002;
	switch (address - hw.registers) {
	case 0x0:
		if (mask & 0xFF) {
			sideCommand(plainNow(), (uint8_t) data);
		}
		break;
	case 0x4: board.asked = data & 0x0F; break;
	case 0x6: board.tileBank = data & 3; break;
	case 0xE: board.order = data & 7; break;
	default:
		if (address - scroll < sizeof(board.scroll)) {
			plainPut(&board.scroll[(address - scroll) / 2], data, mask);
		}
		break;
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
	case 0x00: sideOkiTo(sideNow(), 0); board.voiceBank = data & 1; break;
	case 0x10: case 0x11: sideChipWrite(sideNow(), 0, port & 1, data); break;
	case 0x1C: sideOkiWrite(sideNow(), 0, data); break;
	default: break;
	}
}

// --- The picture ---

static uint16_t pens[2][256];

static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.map[0][row * 64 + column] | (uint32_t) board.tileBank << 16, pens[0], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.map[1][row * 64 + column] | (uint32_t) board.tileBank << 16, pens[1], false, false };
}

static void part(char which) {
	struct DecoCopy const with = { .tiles = &hw.sprites, .pens = 32, .base = 0x200, .colors = 16, .down = 8, .turned = true };
	switch (which) {
	case 'm': arcMap(&canvas, &hw.tiles, 64, 64, (board.scroll[0] - 1u) % 512, (board.scroll[1] + 9u) % 512, false, false, frontCell); break;
	case 's': decoCopyDraw(&canvas, &with, board.list, board.odd); break;
	default:
		for (int y = 0; y < 240; y++) {
			for (int x = 0; x < 320; x++) {
				unsigned const at = (unsigned) (x + 12), dot = board.dots[(y + 9) * 128 + at / 4] >> (12 - at % 4 * 4) & 15;
				canvas.dots[y * 320 + x] = dot ? (uint16_t) (PICTURE + dot) : canvas.dots[y * 320 + x];
			}
		}
		break;
	}
}

static void draw(void) {
	static uint16_t dots[320 * 240];
	static const char* const orders[8] = { "smp", "psm", "spm", "msp", "", "", "", "mps" };  // (the map in front, the sprites, the picture; nobody has seen 4 to 6)
	uint32_t colors[COLORS];
	canvas = (struct ArcCanvas) { .dots = dots, .width = 320, .height = 240 };
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t const red = board.color[i] & 31, green = board.color[i] >> 5 & 31, blue = board.color[i] >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned i = 0; i < 256; i++) {
		pens[0][i] = (uint16_t) (0x100 + i), pens[1][i] = i ? (uint16_t) i : ARC_CLEAR;
	}
	board.odd ^= 1;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 64, (board.scroll[2] + 3u) % 512, (board.scroll[3] + 9u) % 512, false, false, backCell);
	for (const char* o = orders[board.order]; *o; o++) {
		part(*o);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(bool pairs) {
	const struct ArcMemory *const from = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!from || !sprites) {
		return false;
	}
	uint32_t const each = (uint32_t) from->size, own = (uint32_t) (sprites->size / 5 * 8);  // (an eighth of the tiles, and a fifth of the sprites, in bits)
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 8, .count = (uint32_t) (from->size / 64), .step = pairs ? 128 : 64 };
	static const uint8_t quarters[8] = { 1, 2, 0, 0, 3, 3, 2, 1 }, seconds[8] = { 8, 0, 8, 0, 8, 0, 8, 0 };
	for (unsigned i = 0; i < 8; i++) {
		l.plane[i] = pairs ? quarters[i] * each * 2 + seconds[i] : (7 - i) * each;
		l.x[i] = i, l.y[i] = i * (pairs ? 16 : 8);
	}
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 5, .count = own / 256, .step = 256, .plane = { 2 * own, 3 * own, own, 4 * own, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		s.x[i] = i % 8 + (i < 8 ? 128 : 0), s.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles, from, &l) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static void stateLoaded(void) {
	plainLoaded();
	board.voiceBank &= 1, board.order &= 7, board.tileBank &= 3, board.odd &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const char* const name = arcGame.set->machine;
	bool const second = !strcmp(name, "pclubys") || !strcmp(name, "garogun"), slow = !strcmp(name, "searchp2");
	bool const first = !strcmp(name, "nmg5") || !strcmp(name, "_7ordi") || slow;
	bool const pairs = !strcmp(name, "pclubys") || slow, large = second || !strcmp(name, "_7ordi");
	const struct ArcMemory* const sound = arcMemory("soundcpu");
	uint32_t const io = second ? 0x480000 : 0x180000, maps = second ? 0x520000 : 0x320000;
	struct Plain const with = {                  // (nobody has measured the pictures but for searchp2's, which is slower)
		.hertz = 16000000, .ticks = (slow ? 55 : 60) * 256 * 1000, .line = 1000, .lines = 256, .bottom = 240, .width = 320, .height = 240, .rom = 0x100000,
		.ram = { { second ? 0x200000 : 0x120000, 0x10000, board.ram }, { io - 0x40000, 0x800, board.color }, { io - 0x20000, 0x800, board.list },
			{ maps, 0x2000, board.map[0] }, { maps + 0x2000, 0x2000, board.map[1] }, { 0x800000, 0x10000, board.dots } },
		.ports = { { io + 0x8, "DSW" }, { io + 0xA, "SYSTEM" }, { io + 0xC, "INPUTS" } }, .asks = { { 240, 6 } },
		.side = { .hertz = 4000000, .latch = SIDE_PULSE, .chip = SIDE_3812, .chips = 1, .asks = 1, .chipHertz = 4000000, .gain = 1.0,
			.oki = { { "oki", 1000000, true, 1.0 } }, .place = bankOf },
		.read = readOther, .write = writeOther, .draw = draw,
	};
	if (!(first || second) || !sound || sound->size < 0x10000 || !tilesLoad(pairs) || !plainLoad(&with)) {
		return false;
	}
	const char* const value = strrchr(arcGame.set->init, '_');  // (prot_val_10)
	hw.registers = io, hw.guard = value ? (uint8_t) strtol(value + 1, NULL, 16) : 0;
	arcZ80Map(&sideBus, 0x0000, large ? 0xF7FF : 0xDFFF, sound->data, NULL);
	arcZ80Map(&sideBus, large ? 0xF800 : 0xE000, large ? 0xFFFF : 0xE7FF, sideRam, sideRam);
	sideBus.in = in, sideBus.out = out;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), with.ram[0].at };
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.dots, sizeof(board.dots), 0x800000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.order = AS_USUAL;                      // (some programs never write it)
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard nmg5Board = { "Yun Sung's 68000 boards", load, unload, power, plainFrame, mode };
