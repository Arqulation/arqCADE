/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's unico/drgnmst.cpp and unico/drgnmst_v.cpp (BSD-3-Clause). */

// Unico's fighting boards of 1994 and 1996: a 68000, three maps of tiles of 8, 16 and 32 dots (the middle one with a scroll for each line), and sprites of up to 16 by
// 16 tiles. drgnmst has a PIC16C55 for its sounds, which looks after two MSM6295s; mastfury a YM2151 and one MSM6295 on the 68000's own bus.

#include "drgnmst.h"
#include "../pic16c5x.h"
#include "pichex.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, HEIGHT = 224, LEFT = 64, TOP = 16, COLORS = 0x2000, MAP = 0x2000, LIST = 0x400, FRAMES = 60, LINES = 256, LINE = 500, CRYSTAL = 32000000,
	PIC_WORDS = 0x200, WATCHED = 18000, PART = 0x20000, BANK = 0x40000, END = 0xFF00, CLEAR = 15,
};
enum { TEXT, MIDDLE, BACK, SPRITES, LAYERS };

static struct {
	struct ArcTiles tiles[LAYERS];
	struct Pic16c5xBus pic;                 // without a program: a set without one
	uint32_t samples[2];                    // the sizes of the MSM6295s' ROMs
} hw;
static struct {
	uint16_t ram[0x8000], color[COLORS], maps[3 * MAP], rows[MAP], list[LIST], drawn[LIST], scroll[17], order;
	struct Pic16c5x pic;
	struct ArcClock picClock;
	uint8_t command, waiting;               // the 68000's order to the PIC, and that there is one
	uint8_t bank, data, control;            // the PIC's ports, as it last wrote them
	uint8_t spare[3];
} board;
static uint16_t program[PIC_WORDS];

// --- The PIC ---

static void picTo(uint32_t ticks) {
	if (hw.pic.program) {
		pic16c5xRun(&board.pic, &hw.pic, arcCycles(&board.picClock, ticks));
	}
}

static uint64_t picNow(void) {
	return arcTicks(&board.picClock, board.pic.clock);
}

// The first MSM6295 has the first part of its ROM always, and one of the others, which the PIC counts from 1 (0 is the first too), behind it. The second has a bank whole.
static uint32_t partOf(unsigned n, uint32_t at) {
	if (!hw.pic.program) {
		return at;
	}
	unsigned const part = (board.bank >> (n ? 0 : 2) & 3) | (board.control >> (n ? 5 : 7) & 1) << 2;
	return (n ? part * BANK + at : at < PART ? at : (part ? part : 1) * PART + at - PART) % hw.samples[n];
}

static uint8_t picIn(unsigned port) {
	if (port == 0) {
		return board.bank;
	} else if (port == 1) {
		switch (board.control & 0x1F) {
		case 0x12: return sideOkiRead(picNow(), 1) & 15;
		case 0x16: return sideOkiRead(picNow(), 0) & 15;
		case 0x0B: case 0x0F: return board.command;
		default: return 0;
		}
	}
	bool const waiting = board.waiting;
	board.waiting = 0;
	return waiting ? 0x40 : 0;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 1) {
		board.data = data;
		return;
	}
	sideOkiTo(picNow(), 0);                 // (ports A and C have the parts of their ROMs)
	sideOkiTo(picNow(), 1);
	if (port == 0) {
		board.bank = data & 15;
	} else {
		board.control = data;
		if ((data & 0x1F) == 0x11 || (data & 0x1F) == 0x15) {
			sideOkiWrite(picNow(), (data & 0x1F) == 0x11, board.data);
		}
	}
}

static void frameEnd(uint32_t ticks, int32_t* sums, unsigned n) {
	(void) sums, (void) n;
	if (hw.pic.program) {
		board.pic.clock -= arcClockFrame(&board.picClock, ticks);
	}
}

// --- The 68000's side ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	uint64_t const now = plainNow();
	if (hw.pic.program) {
		return 0;
	}
	switch (address) {
	case 0x800180: case 0x800182: return sideChipRead(now, 0, address >> 1 & 1);
	case 0x800188: return sideOkiRead(now, 0);
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint64_t const now = plainNow();
	bool const low = mask & 0xFF;
	if (address >= 0x800100 && address < 0x800122) {
		plainPut(&board.scroll[(address - 0x800100) / 2], data, mask);
	} else if (address == 0x800154) {
		plainPut(&board.order, data, mask);
	} else if (address == 0x800030) {
		arcCoinLocks(3, (unsigned) ~data >> 10 & 3);
	} else if (hw.pic.program && low && address == 0x800180) {
		picTo((uint32_t) now);
		board.command = (uint8_t) data;
	} else if (hw.pic.program && low && address == 0x800188) {
		picTo((uint32_t) now);
		board.waiting = 1;
	} else if (!hw.pic.program && low && (address == 0x800180 || address == 0x800182)) {
		sideChipWrite(now, 0, address >> 1 & 1, (uint8_t) data);
	} else if (!hw.pic.program && low && address == 0x800188) {
		sideOkiWrite(now, 0, (uint8_t) data);
	}
}

// --- The picture ---

static uint16_t pens[LAYERS][32][16], full[LAYERS][32][16];  // with and without a clear color
static const uint16_t (*chosen)[32][16];

static struct ArcCell textCell(unsigned column, unsigned row) {
	const uint16_t* const cell = board.maps + 2 * MAP + 2 * ((column & 63) << 5 | (row & 31) | (row & 32) << 6);
	uint32_t const tile = ((cell[0] & 0x0FFF) | (cell[0] & 0x8000u) | (cell[0] & 0x4000u) << 2) ^ 0x18000;
	return (struct ArcCell) { tile, chosen[TEXT][cell[1] & 31], cell[1] >> 5 & 1, cell[1] >> 6 & 1 };
}

static struct ArcCell middleCell(unsigned column, unsigned row) {
	const uint16_t* const cell = board.maps + 2 * ((column & 63) << 4 | (row & 15) | (row & 48) << 6);
	uint32_t const tile = (((cell[0] & 0x3FFFu) - 0x2000) | (cell[0] & 0x4000)) ^ 0x4000;
	return (struct ArcCell) { tile, chosen[MIDDLE][cell[1] & 31], cell[1] >> 5 & 1, cell[1] >> 6 & 1 };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	const uint16_t* const cell = board.maps + MAP + 2 * ((column & 63) << 3 | (row & 7) | (row & 56) << 6);
	uint32_t const tile = (((cell[0] & 0x3FFu) + 0xC00) | (cell[0] & 0x1000)) ^ 0x1000;
	return (struct ArcCell) { tile, chosen[BACK][cell[1] & 31], cell[1] >> 5 & 1, cell[1] >> 6 & 1 };
}

static void spritesDraw(struct ArcCanvas* c) {
	for (unsigned i = 0; i < LIST; i += 4) {
		const uint16_t* const s = board.drawn + i;
		if ((s[3] & END) == END) {
			break;
		}
		bool const flipX = s[3] & 0x20, flipY = s[3] & 0x40;
		int const wide = s[3] >> 8 & 15, high = s[3] >> 12;
		for (int y = 0; y <= high; y++) {
			for (int x = 0; x <= wide; x++) {
				arcDraw(c, &hw.tiles[SPRITES], (uint32_t) (s[2] + x + 16 * y), pens[SPRITES][s[3] & 31], flipX, flipY,
					s[0] - LEFT + 16 * (flipX ? wide - x : x), s[1] - TOP + 16 * (flipY ? high - y : y));
			}
		}
	}
}

static void layerDraw(struct ArcCanvas* c, unsigned layer) {
	const uint16_t* const s = board.scroll;
	bool const older = hw.pic.program;
	if (layer == TEXT) {
		arcMap(c, &hw.tiles[TEXT], 64, 64, s[6] - (older ? 18u : 14u) + LEFT, s[7] + TOP, false, false, textCell);
	} else if (layer == BACK) {
		arcMap(c, &hw.tiles[BACK], 64, 64, s[10] - 18u + LEFT, s[older ? 11 : 16] + TOP, false, false, backCell);
	} else {
		const uint16_t* const rows = board.rows + 0x800 * (s[4] >> 4 & 3);
		for (int y = 0; y < HEIGHT; y++) {  // (each line of the map has a scroll of its own)
			unsigned const row = ((older ? s[9] : s[8]) + TOP + (unsigned) y) & 1023;
			c->top = y, c->bottom = y + 1;
			arcMap(c, &hw.tiles[MIDDLE], 64, 64, (older ? s[8] - 16u : s[9] - 14u) + rows[row] + LEFT, row - (unsigned) y, false, false, middleCell);
		}
		c->top = 0, c->bottom = HEIGHT;
	}
}

// Which map is behind, which in the middle and which in front: a list of what has been seen, as nobody has worked out what the register's bits say
static const uint8_t* orderOf(uint16_t value) {
	static const uint8_t orders[6][3] = { { BACK, TEXT, MIDDLE }, { BACK, MIDDLE, TEXT }, { MIDDLE, TEXT, BACK }, { MIDDLE, BACK, TEXT }, { TEXT, BACK, MIDDLE },
		{ TEXT, MIDDLE, BACK } };
	switch (value) {
	case 0x2CC0: case 0x38C0: return orders[1];
	case 0x2780: case 0x279A: return orders[2];
	case 0x2D80: case 0x2CDA: return orders[3];
	case 0x38DA: case 0x215A: case 0x2140: return orders[4];
	case 0x2451: case 0x2D9A: case 0x2440: case 0x245A: return orders[5];
	default: return orders[0];
	}
}

static void draw(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	static const uint16_t first[LAYERS] = { 0x200, 0x400, 0x600, 0 };
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {  // four bits a color, and four that all of them are as bright as
		unsigned const raw = board.color[i], bright = 5 + (raw >> 12);
		colors[i] = (raw >> 8 & 15) * 0x11 * bright / 20 << 16 | (raw >> 4 & 15) * 0x11 * bright / 20 << 8 | (raw & 15) * 0x11 * bright / 20;
	}
	for (unsigned layer = 0; layer < LAYERS; layer++) {
		for (unsigned i = 0; i < 32 * 16; i++) {
			full[layer][i / 16][i % 16] = (uint16_t) (first[layer] + i);
			pens[layer][i / 16][i % 16] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) (first[layer] + i);
		}
	}
	arcCanvasStart(&c, 0);
	const uint8_t* const order = orderOf(board.order);
	for (unsigned i = 0; i < 3; i++) {
		chosen = (const uint16_t (*)[32][16]) (i ? pens : full);
		layerDraw(&c, order[i]);
	}
	spritesDraw(&c);
	arcCanvasShow(&c, 0, 0, colors);
}

static void blank(void) {
	memcpy(board.drawn, board.list, sizeof(board.drawn));
}

// --- Loading ---

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const bits = from ? (uint32_t) from->size * 8 : 0, half = side == 8 ? 0 : bits / 2, size = side * side * (side == 8 ? 4 : 2);
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .count = (half ? half : bits) / size, .step = size, .plane = { 24, 8, 16, 0 } };
	for (unsigned i = 0; i < side; i++) {   // eight dots out of the second half of the ROMs, then eight out of the first
		l.x[i] = i % 8 + i / 16 * 32 + (i & 8 ? 0 : half), l.y[i] = i * (side == 32 ? 64 : 32);
	}
	return from && arcTilesLoad(to, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	if (hw.pic.program) {
		pic16c5xLoaded(&board.pic);
	}
	board.bank &= 15;
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	bool const pic = !strcmp(arcGame.set->machine, "drgnmst_with_pic");
	const struct ArcMemory *const text = arcMemory("user1"), *const first = arcMemory(pic ? "oki1" : "oki"), *const second = arcMemory("oki2");
	if ((!pic && strcmp(arcGame.set->machine, "drgnmst_ym")) || !first || !first->size || (pic && (!text || !second || !second->size))) {
		return false;
	}
	if (pic) {
		memset(program, 0, sizeof(program));
		bool const watched = picHexRead(text, program, PIC_WORDS) & PIC_WATCHDOG;
		hw.pic = (struct Pic16c5xBus) { .program = program, .mask = PIC_WORDS - 1, .three = true, .watchdog = watched ? WATCHED : 0, .in = picIn, .out = picOut };
		hw.samples[1] = (uint32_t) second->size;
	}
	hw.samples[0] = (uint32_t) first->size;
	struct Plain with = {                       // (60 frames were measured, and a line rate of 15.625 kHz, which would be 260 lines)
		.hertz = 12000000, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = TOP + HEIGHT, .width = WIDTH, .height = HEIGHT, .rom = 0x100000,
		.ram = { { 0xFF0000, sizeof(board.ram), board.ram }, { 0x900000, sizeof(board.color), board.color }, { 0x904000, sizeof(board.maps), board.maps },
			{ 0x920000, sizeof(board.rows), board.rows }, { 0x930000, sizeof(board.list), board.list } },
		.ports = { { 0x800000, "P1_P2" }, { 0x800018, "SYSTEM" }, { 0x80001A, "DSW1" }, { 0x80001C, "DSW2" }, { 0x800176, "EXTRA" } },
		.asks = { { TOP + HEIGHT, 2 } }, .side = { .oki = { { "oki1", CRYSTAL / 32, true, 1.0 }, { "oki2", CRYSTAL / 32, true, 1.0 } }, .place = partOf },
		.read = readOther, .write = writeOther, .others = picTo, .draw = draw, .blank = blank, .mix = frameEnd,
	};
	if (!pic) {
		with.side.oki[0] = (struct SideOki) { "oki", CRYSTAL / 32, true, 0.9 }, with.side.oki[1] = (struct SideOki) { 0 };
		with.side.chip = SIDE_2151, with.side.chips = 1, with.side.chipHertz = 14318181 / 4, with.side.gain = 0.05;
	}
	return tilesLoad(&hw.tiles[TEXT], "gfx2", 8) && tilesLoad(&hw.tiles[MIDDLE], "gfx2", 16) && tilesLoad(&hw.tiles[BACK], "gfx2", 32) &&
		tilesLoad(&hw.tiles[SPRITES], "gfx1", 16) && plainLoad(&with);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0xFF0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0x904000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.rows, sizeof(board.rows), 0x920000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x930000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.scroll, sizeof(board.scroll) + sizeof(board.order), 0x800100 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
	if (hw.pic.program) {
		pic16c5xPower(&board.pic, &hw.pic);
		arcClockSet(&board.picClock, CRYSTAL / 8 / PIC16C5X_CLOCKS, FRAMES * LINES * LINE);
	}
}

static void mode(void) {
}

const struct ArcBoard drgnmstBoard = { "Unico's fighting boards", load, unload, power, plainFrame, mode };
