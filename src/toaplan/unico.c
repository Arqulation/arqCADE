/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's unico/unico.cpp (BSD-3-Clause). */

// Unico's boards of 1997 to 1999 (burglarx, zeropnt with a 68000, zeropnt2 with a 68EC020): three maps of 1024 by 1024 dots and 256 sprites of up to 16 tiles
// side by side, all with 256 colors a tile. The last two have two light guns.

#include "unico.h"
#include "../eeprom.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, HEIGHT = 224, COLORS = 0x2000, LAYER = 0x2000, LIST = 0x400, BANK = 0x40000, HALF = 0x20000, CLOCK = 32000000, TUNE = 14318181,
	FRAMES = 60, LINES = 256, LINE = 500, MILLION = 1000000, BEHIND = 0x1F00,
};
enum Kind { BURGLARX, ZEROPNT, ZEROPNT2 };

static struct {
	enum Kind kind;
	struct ArcTiles tiles, sprites;
	uint8_t banks;                          // of the first MSM6295's ROM: whole ones on burglarx, the others' second half
	const uint32_t *inputs, *buttons, *switches[2], *guns[4];  // each gun's place down and across
} hw;
static struct {
	uint16_t ram[0x10000], maps[3 * LAYER], extra[LAYER], list[LIST], color[2 * COLORS], scroll[12];
	uint32_t frames;
	uint8_t bank;
	uint8_t spare[3];
} board;
static struct Eeprom settings;

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * MILLION / (FRAMES * LINES * LINE));
}

static uint32_t bankOf(unsigned n, uint32_t at) {
	return n ? at : hw.kind == BURGLARX ? board.bank * BANK + at : at < HALF ? at : HALF + board.bank * HALF + at - HALF;
}

// Where a gun points, as the board counts it. It moves by one from frame to frame, as a real one's does: the programs take a shot only then. (MAME's way)
static uint16_t gunRead(unsigned n) {
	unsigned at = *hw.guns[n] & 0xFF;
	int const nudge = hw.kind != ZEROPNT2 ? 0 : n & 1 ? -8 : 8;
	if (n & 1) {
		at = at * 384 / 256;
		at = at < 0x160 ? 0x30 + at * 0xD0 / 0x15F : (at - 0x160) * 0x20 / 0x1F;
	} else {
		at = 0x18 + at * 0xE0 / 0xFF;
	}
	return (uint16_t) (((int) ((at & 0xFF) ^ (board.frames & 1)) + nudge) * 256);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint64_t const now = plainNow();
	if (hw.kind != ZEROPNT2) {
		switch (address) {
		case 0x800170: case 0x800174: case 0x800178: case 0x80017C: return hw.kind == ZEROPNT ? gunRead((address - 0x800170) / 4) : 0;
		case 0x800188: return sideOkiRead(now, 0);
		case 0x80018C: return (uint16_t) (sideChipRead(now, 0, 0) << 8);
		default: return 0;
		}
	}
	unsigned const half = address & 2 ? 0 : 16;
	switch (address & ~3u) {
	case 0x800018: return (uint16_t) (*hw.inputs >> half);
	case 0x800024: return half ? sideOkiRead(now, 0) : 0;
	case 0x800028: case 0x80002C: return half ? sideChipRead(now, 0, address >> 2 & 1) : 0;
	case 0x800030: return half ? sideOkiRead(now, 1) : 0;
	case 0x800140: case 0x800144: case 0x800148: case 0x80014C: return half ? gunRead((address - 0x800140) / 4) : 0;
	case 0x800150: case 0x800154: return (uint16_t) (*hw.switches[address >> 2 & 1] >> half);
	case 0x80015C: return (uint16_t) (((*hw.buttons & 0x7FFFFFFF) | (eepromOut(&settings, microseconds(now)) ? 0x80000000 : 0)) >> half);
	default: return 0;
	}
}

static void bankWrite(uint8_t data) {
	sideOkiTo(plainNow(), 0);
	board.bank = data & (hw.banks - 1);
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint64_t const now = plainNow();
	bool const upper = mask >> 8, lower = mask & 0xFF;
	if (hw.kind != ZEROPNT2) {
		if (address == 0x800188 && lower) {
			sideOkiWrite(now, 0, (uint8_t) data);
		} else if ((address == 0x80018A || address == 0x80018C) && upper) {
			sideChipWrite(now, 0, address == 0x80018A, data >> 8);
		} else if (address == 0x80018E && upper) {
			bankWrite(data >> 8);
		}
	} else if (address == 0x800024 && lower) {
		sideOkiWrite(now, 0, (uint8_t) data);
	} else if ((address == 0x800028 || address == 0x80002C) && lower) {
		sideChipWrite(now, 0, address >> 2 & 1, (uint8_t) data);
	} else if (address == 0x800030 && lower) {
		sideOkiWrite(now, 1, (uint8_t) data);
	} else if (address == 0x800034 && upper) {
		bankWrite(data >> 8);
	} else if (address == 0x8001F0 && upper) {
		eepromSet(&settings, data & 0x0100, data & 0x0200, data & 0x0400, microseconds(now));
	}
}

static void frameEnd(uint32_t ticks, int32_t* sums, unsigned n) {
	(void) sums, (void) n;
	eepromFrame(&settings, microseconds(ticks));
	board.frames++;
}

// --- The picture ---

static uint16_t pens[32][256];
static const uint16_t* drawn;

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const uint16_t* const cell = drawn + (row * 64 + column) * 2;
	return (struct ArcCell) { cell[0], pens[cell[1] & 31], cell[1] >> 5 & 1, cell[1] >> 6 & 1 };
}

// Where two of them meet, the last one of the list is seen; and by its place in front of or behind the maps, which the dots have in two bits more
static void spritesDraw(struct ArcCanvas* c) {
	for (unsigned i = 0; i < LIST; i += 4) {
		const uint16_t* const s = board.list + i;
		int const count = (s[3] >> 8 & 15) + 1, x = s[0] - 0x3F, y = s[1] - 0x0E;
		uint16_t own[256];
		for (unsigned k = 0; k < 256; k++) {
			own[k] = k ? (uint16_t) ((s[3] >> 12 & 3) << 13 | (s[3] & 31) << 8 | k) : ARC_CLEAR;
		}
		for (int n = 0; n < count; n++) {
			arcDraw(c, &hw.sprites, (uint32_t) s[2] + (uint32_t) n, own, s[3] & 0x20, s[3] & 0x40,
				(x & 0x1FF) - (x & 0x200) + 16 * (s[3] & 0x20 ? count - 1 - n : n), (y & 0x1FF) - (y & 0x200));
		}
	}
}

static void draw(void) {
	static uint16_t dots[4][WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	static const struct { uint16_t at; uint8_t across, down, left; } layers[3] = { { 2 * LAYER, 0, 1, 0x32 }, { 0, 5, 10, 0x30 }, { LAYER, 4, 2, 0x2E } };
	static const uint8_t hidden[4] = { 0xFE, 0xF0, 0xFC, 0x00 };  // behind which layers each kind of sprites is, by all that are there
	struct ArcCanvas c = { .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t const raw = (uint32_t) board.color[2 * i] << 8 | board.color[2 * i + 1] >> 8;  // (six bits each)
		colors[i] = (raw & 0xFCFCFC) | (raw >> 6 & 0x030303);
		pens[i >> 8][i & 255] = i & 255 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned n = 0; n < 4; n++) {
		c.dots = dots[n];
		arcCanvasStart(&c, ARC_CLEAR);
		if (n < 3) {
			drawn = board.maps + layers[n].at;
			arcMap(&c, &hw.tiles, 64, 64, board.scroll[layers[n].across] + layers[n].left, board.scroll[layers[n].down] + 0x0Fu, false, false, cellOf);
		} else {
			spritesDraw(&c);
		}
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		uint16_t dot = BEHIND;
		unsigned covered = 0;
		for (unsigned n = 0; n < 3; n++) {
			if (dots[n][i] != ARC_CLEAR) {
				dot = dots[n][i], covered |= 1u << n;
			}
		}
		uint16_t const sprite = dots[3][i];
		arcPicture[i] = colors[sprite != ARC_CLEAR && !(hidden[sprite >> 13] >> covered & 1) ? sprite & (COLORS - 1) : dot];
	}
}

// --- Loading ---

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const quarter = from ? (uint32_t) (from->size / 4) * 8 : 0;
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 8, .count = quarter / 512, .step = 512 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 + i / 8 * 16, l.y[i] = i * 32;
	}
	for (unsigned i = 0; i < 8; i++) {
		l.plane[i] = (3 - i / 2) * quarter + (i & 1 ? 0 : 8);
	}
	return from && arcTilesLoad(to, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	eepromLoaded(&settings);
	board.bank &= (uint8_t) (hw.banks - 1);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	static const char* const guns[4] = { "Y0", "X0", "Y1", "X1" };
	const char* const machine = arcGame.set->machine;
	hw.kind = !strcmp(machine, "burglarx") ? BURGLARX : !strcmp(machine, "zeropnt") ? ZEROPNT : ZEROPNT2;
	bool const wide = hw.kind == ZEROPNT2;
	const struct ArcMemory* const oki = arcMemory(wide ? "oki1" : "oki");
	struct Plain with = {                           // (60 frames a second are MAME's guess)
		.m68020 = wide, .hertz = CLOCK / 2, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = HEIGHT, .width = WIDTH, .height = HEIGHT,
		.rom = wide ? 0x200000 : 0x100000,
		.ram = { { hw.kind == BURGLARX ? 0xFF0000 : wide ? 0xFE0000 : 0xEF0000, wide ? 0x20000 : 0x10000, board.ram }, { 0x904000, sizeof(board.maps), board.maps },
			{ 0x920000, sizeof(board.extra), board.extra }, { 0x930000, sizeof(board.list), board.list }, { 0x940000, sizeof(board.color), board.color },
			{ 0x80010C, wide ? 24 : 22, board.scroll } },
		.ports = { { 0x80001A, "DSW1" }, { 0x80001C, "DSW2" }, { 0x800018, hw.kind == BURGLARX ? "SYSTEM" : "INPUTS" }, { 0x800000, "INPUTS" } },
		.asks = { { HEIGHT, 2 } }, .side = { .oki = { { "oki", CLOCK / 32, true, 0.8 } }, .place = bankOf }, .read = readOther, .write = writeOther,
		.draw = draw, .mix = frameEnd,
	};
	if (hw.kind == ZEROPNT) {
		with.ports[3].tag = NULL;
	}
	with.side.chips = 1, with.side.chipHertz = TUNE / 4, with.side.chip = wide ? SIDE_2151 : SIDE_3812, with.side.gain = wide ? 0.7 : 0.4;
	if (wide) {
		with.ports[0].tag = NULL, with.side.stereo = with.side.both = true;
		with.side.oki[0] = (struct SideOki) { "oki1", CLOCK / 32, true, 0.4 }, with.side.oki[1] = (struct SideOki) { "oki2", TUNE / 4, true, 0.2 };
	}
	if (hw.kind == ZEROPNT2 && strcmp(machine, "zeropnt2")) {
		return false;
	}
	hw.banks = wide ? 4 : 2, hw.inputs = arcPort("SYSTEM"), hw.buttons = arcPort("BUTTONS");
	hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	for (unsigned i = 0; i < 4; i++) {
		hw.guns[i] = arcPort(guns[i]);
	}
	return oki && oki->size >= 2 * BANK && tilesLoad(&hw.tiles, "tiles") && tilesLoad(&hw.sprites, "sprites") && plainLoad(&with);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	uint32_t const at = hw.kind == BURGLARX ? 0xFF0000 : hw.kind == ZEROPNT ? 0xEF0000 : 0xFE0000;
	memset(settings.data, 0xFF, sizeof(settings.data));
	arcKept = (struct ArcKept) { settings.data, hw.kind == ZEROPNT2 ? sizeof(settings.data) : 0 };
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, hw.kind == ZEROPNT2 ? 0x20000 : 0x10000, at };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), at };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0x904000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x930000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x940000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.scroll, 22, 0x80010C };
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	eepromPower(&settings, EEPROM_BYTES);
	plainPower();
}

static void mode(void) {
}

const struct ArcBoard unicoBoard = { "Unico's boards", load, unload, power, plainFrame, mode };
