/* Copyright (c) Nicola Salmoria, Pierpaolo Prazzoli, Quench, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's playmark/playmark.cpp, playmark_v.cpp and playmark.h, and devices/machine/ticket.cpp (BSD-3-Clause). */

// Playmark's 68000 boards of 1994 to 1996 (hrdtimes, hotmind, luckboomh, bigtwin, bigtwinb, wbeachvl, excelsr): a map for the back, another or a picture of
// 512 by 512 dots with a byte each before it, a map for the text, and a list of sprites. The sounds are played by a PIC16C57, or an S87C751, with an
// MSM6295.

#include "playmark.h"
#include "../cpu8051.h"
#include "../eeprom.h"
#include "../pic16c5x.h"
#include "pichex.h"
#include "plain.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, MOST = 240, TOP = 16, COLORS = 0x800, LIST = 0x800, CELLS = 0x2000, SIDE = 512, PART = 0x20000, CLOCK = 12000000, FRAMES = 58, LINES = 270,
	LINE = 768, MILLION = 1000000, PIC_WORDS = 0x800, WATCHED = 54000, DISPENSED = 350000, END = 0x2000,
};
enum Kind { BIGTWIN, BIGTWINB, WBEACHVL, EXCELSR, HRDTIMES, HOTMIND, LUCKBOOMH };
enum { BACK, FRONT, TEXT, SPRITES };
struct Layer {
	uint32_t at, size;              // its memory
	uint8_t words;                  // two a cell, or one with the color in it; or none: a picture
	uint8_t side;                   // of a tile
	uint8_t columns, rows;
	uint16_t first;                 // of its colors,
	uint8_t colors, planes;         // how many groups of them there are, and how large they are
	uint8_t more;                   // which group is the first
	uint8_t place;                  // its scroll registers,
	int8_t left;                    // and what is added to the first
};
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t rom, ram, ramSize, list, listSize, color, ports, scroll;
	uint16_t height;
	uint8_t level;                  // the interrupt at the blank
	uint8_t parts;                  // which bits of the PIC's port C choose the part of the MSM6295's ROM. 0: its port A does
	uint8_t shift, side;            // the sprites': of their tiles' numbers, and how large they are
	int8_t left, up;
	uint16_t hidden[3];             // and for each kind of them: behind which layers
	struct Layer layers[3];
} machines[] = {
	{ "bigtwin", BIGTWIN, 0x100000, 0xFF0000, 0x10000, 0x440000, 0x400, 0x780000, 0x700010, 0x510000, 240, 2, 0, 4, 32, 0, 0, { 0, 0, 0 },
		{ { 0x500000, 0x1000, 2, 16, 32, 32, 0x000, 8, 4, 0, 4, 6 }, { 0x600000, 0x80000, 0, 0, 0, 0, 0x100, 0, 8, 0, 2, 4 },
			{ 0x502000, 0x2000, 2, 8, 64, 32, 0x080, 8, 4, 0, 0, 2 } } },
	{ "bigtwinb", BIGTWINB, 0x040000, 0xFF0000, 0x10000, 0x201000, 0x400, 0x280000, 0x300010, 0x110000, 240, 2, 0, 4, 32, 1, 0, { 0, 0, 0 },
		{ { 0x100000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 0, 4, 4 }, { 0x104000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 8, 2, 0 },
			{ 0x108000, 0x8000, 1, 8, 64, 64, 0x200, 16, 4, 0, 0, 0 } } },
	{ "wbeachvl_pic", WBEACHVL, 0x080000, 0xFF0000, 0x10000, 0x440000, 0x1000, 0x780000, 0x710010, 0x510000, 240, 2, 0, 0, 16, 0, 0, { 0xFFF0, 0xFFFC, 0 },
		{ { 0x500000, 0x2000, 2, 16, 64, 32, 0x000, 16, 6, 0, 4, 6 }, { 0x504000, 0x2000, 2, 16, 64, 32, 0x000, 16, 6, 8, 2, 4 },
			{ 0x508000, 0x2000, 2, 8, 64, 32, 0x400, 8, 6, 0, 0, 2 } } },
	{ "wbeachvl_mcs", WBEACHVL, 0x080000, 0xFF0000, 0x10000, 0x440000, 0x1000, 0x780000, 0x710010, 0x510000, 240, 2, 7, 0, 16, 0, 0, { 0xFFF0, 0xFFFC, 0 },
		{ { 0x500000, 0x2000, 2, 16, 64, 32, 0x000, 16, 6, 0, 4, 6 }, { 0x504000, 0x2000, 2, 16, 64, 32, 0x000, 16, 6, 8, 2, 4 },
			{ 0x508000, 0x2000, 2, 8, 64, 32, 0x400, 8, 6, 0, 0, 2 } } },
	{ "excelsr", EXCELSR, 0x300000, 0xFF0000, 0x10000, 0x440000, 0xD00, 0x780000, 0x700010, 0x510000, 240, 2, 0, 2, 16, 0, 0, { 0, 0xFFFC, 0xFFF0 },
		{ { 0x500000, 0x1000, 2, 16, 32, 32, 0x000, 8, 4, 0, 4, 6 }, { 0x600000, 0x80000, 0, 0, 0, 0, 0x100, 0, 8, 0, 2, 0 },
			{ 0x501000, 0x1000, 2, 16, 32, 32, 0x080, 8, 4, 0, 0, 2 } } },
	{ "hrdtimes", HRDTIMES, 0x100000, 0x080000, 0x40000, 0x200000, 0x1000, 0x280000, 0x300010, 0x110000, 224, 6, 3, 2, 16, -8, -8, { 0xFFF0, 0xFFFC, 0 },
		{ { 0x100000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 0, 4, 12 }, { 0x104000, 0x4000, 1, 16, 128, 32, 0x000, 8, 4, 8, 2, 10 },
			{ 0x108000, 0x8000, 1, 8, 64, 64, 0x100, 8, 4, 0, 0, 14 } } },
	{ "hotmind", HOTMIND, 0x040000, 0xFF0000, 0x10000, 0x200000, 0x1000, 0x280000, 0x300010, 0x110000, 224, 6, 3, 2, 16, -9, -8, { 0xFFF0, 0xFFFC, 0 },
		{ { 0x100000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 0, 4, 14 }, { 0x104000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 8, 2, 14 },
			{ 0x108000, 0x8000, 1, 8, 64, 64, 0x100, 8, 4, 0, 0, 14 } } },
	{ "luckboomh", LUCKBOOMH, 0x040000, 0xFF8000, 0x8000, 0x200000, 0x1000, 0x280000, 0x300010, 0x110000, 224, 6, 3, 2, 16, -9, -8, { 0xFFF0, 0xFFFC, 0 },
		{ { 0x100000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 0, 4, 13 }, { 0x104000, 0x4000, 1, 16, 32, 32, 0x000, 8, 4, 8, 2, 11 },
			{ 0x108000, 0x8000, 1, 8, 64, 64, 0x100, 8, 4, 0, 0, 9 } } },
};

static struct {
	const struct Machine* machine;
	struct ArcTiles tiles[4];       // of the three layers, and the sprites. (wbeachvl's front map and its sprites have the back map's)
	uint8_t parts;                  // of the MSM6295's ROM
	struct Pic16c5xBus pic;
	struct Arc8051Bus controller;   // instead of the PIC, if it has a ROM
	const uint32_t *system, *dispensers;
} hw;
static uint16_t program[PIC_WORDS];

struct Dispenser {
	uint32_t left;                  // microseconds until it changes
	uint8_t on, out;                // its motor runs, and a ticket is just before the lamp
	uint8_t spare[2];
};
static struct {
	uint16_t layers[3][2 * CELLS], list[LIST], color[COLORS], scroll[8], rows[LIST];
	uint16_t kept[0x200];
	struct Pic16c5x pic;
	struct Arc8051 controller;
	struct ArcClock picClock;       // of either
	struct Dispenser token, ticket;
	uint32_t dispensed;             // the time they are brought up to
	uint8_t command, waiting;       // the 68000's to the PIC, and whether that has still to look at it
	uint8_t control, data;          // what the PIC does with its other ports, by its port C; and its port B
	uint8_t part, latch;
	uint8_t spare[6];
} board;
static uint16_t ram[0x20000], picture[SIDE * SIDE];
static struct Eeprom settings;

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * MILLION / (FRAMES * LINES * LINE));
}

// --- The PIC ---

static uint32_t partOf(unsigned n, uint32_t at) {
	(void) n;
	return at < PART ? at : board.part * PART + at - PART;
}

static void picTo(uint32_t ticks) {
	if (hw.controller.rom) {
		hw.controller.reloads = !arcMameLike;
		arc8051Run(&board.controller, &hw.controller, arcCycles(&board.picClock, ticks));
	} else {
		pic16c5xRun(&board.pic, &hw.pic, arcCycles(&board.picClock, ticks));
	}
}

static uint64_t picNow(void) {
	return arcTicks(&board.picClock, hw.controller.rom ? board.controller.clock : board.pic.clock);
}

static void partSet(uint8_t part) {
	sideOkiTo(picNow(), 0);
	board.part = part & (hw.parts - 1);
}

static uint8_t picIn(unsigned port) {
	if (port == 1) {
		unsigned const what = board.control & 0x38;
		return what == 0x30 ? board.command : what == 0x28 ? sideOkiRead(picNow(), 0) & 15 : 0;
	} else if (port == 2) {
		bool const waiting = board.waiting;
		board.waiting = 0;
		return waiting ? 0 : 0x40;
	}
	return 0;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		if (!hw.machine->parts || (arcMameLike && hw.machine->kind == HRDTIMES)) {  // (not wired on hrdtimes; MAME has both there)
			partSet(data & 7);
		}
	} else if (port == 1) {
		board.data = data;
	} else {
		if (hw.controller.rom && !arcMameLike) {  // (MAME has the part on the lines that latch it)
			if (data & ~board.control & 1) {
				partSet(board.data & 7);
			}
		} else if (hw.machine->parts) {
			partSet(data & hw.machine->parts);
		}
		board.control = data;
		if ((data & 0x38) == 0x18) {
			sideOkiWrite(picNow(), 0, board.data);
		}
	}
}

// An S87C751 has the PIC's port C on its port 1 and port B on its port 3, and a command interrupts it
static uint8_t controllerIn(unsigned port) {
	if (port != 3) {
		return 0xFF;
	}
	if ((board.control & 0x38) == 0x30) {
		board.waiting = board.controller.int1 = 0;
	}
	return picIn(1);
}

static void controllerOut(unsigned port, uint8_t data) {
	if (port == 1 || port == 3) {
		picOut(port == 1 ? 2 : 1, data, 0xFF);
	}
}

static void frameEnd(uint32_t ticks, int32_t* sums, unsigned n) {
	(void) sums, (void) n;
	int64_t const frame = arcClockFrame(&board.picClock, ticks);
	*(hw.controller.rom ? &board.controller.clock : &board.pic.clock) -= frame;
	eepromFrame(&settings, microseconds(ticks));
}

// --- What gives out tickets and tokens ---

static void dispenserTo(struct Dispenser* d, uint32_t passed) {
	while (d->on && passed >= d->left) {
		passed -= d->left, d->left = DISPENSED, d->out ^= 1;
	}
	d->left -= d->on ? passed : 0;
}

static void motorSet(struct Dispenser* d, bool on) {
	if (on && !d->on) {
		d->left = DISPENSED, d->out = 0;
	}
	d->on = on;
}

static void dispensersTo(uint32_t ticks) {
	uint32_t const now = (uint32_t) microseconds(ticks), passed = now - board.dispensed;
	if (now > board.dispensed) {
		dispenserTo(&board.token, passed);
		dispenserTo(&board.ticket, passed);
		board.dispensed = now;
	}
}

// (how the token's motor goes on when the data are 0 again is MAME's reading of the program)
static void dispensersWrite(uint8_t data) {
	dispensersTo((uint32_t) plainNow());
	if (data) {
		board.latch = board.latch & 0x80 ? board.latch : 0;
		if (data & 0x10) {
			board.latch |= 0x90;
			motorSet(&board.token, true);
		}
	} else {
		board.latch &= 0x7F;
		motorSet(&board.token, board.latch >> 4 & 1);
	}
	motorSet(&board.ticket, data >> 3 & 1);
}

static void othersTo(uint32_t ticks) {
	picTo(ticks);
	if (ticks == LINES * LINE) {
		dispensersTo(ticks);
		board.dispensed = 0;
	}
}

// --- The 68000 ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	const struct Machine* const m = hw.machine;
	int32_t const now = microseconds(plainNow());
	if (address == m->ports) {
		return m->kind == WBEACHVL ? (uint16_t) ((*hw.system & ~0x80u) | (eepromOut(&settings, now) ? 0x80 : 0)) : (uint16_t) *hw.system;
	} else if (address == m->ports + 4 && hw.dispensers) {
		dispensersTo((uint32_t) plainNow());
		uint32_t const data = (*hw.dispensers & ~0x28u) | (board.token.out ? 0 : 0x08) | (board.ticket.out ? 0 : 0x20);
		return (uint16_t) (m->kind == HOTMIND ? (data & ~0x40u) | (eepromOut(&settings, now) ? 0x40 : 0) : data);
	}
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	int32_t const now = microseconds(plainNow());
	if (!(mask & 0xFF)) {
		return;
	} else if (address == m->ports + 0x0E) {
		picTo((uint32_t) plainNow());
		board.command = (uint8_t) data, board.waiting = board.controller.int1 = 1;
	} else if (address == m->ports + 6 && m->kind == WBEACHVL) {
		eepromSet(&settings, data & 0x20, !(data & 0x40), data & 0x80, now);
	} else if (address == m->ports + 4 && hw.dispensers) {
		dispensersWrite((uint8_t) data);
		if (m->kind == HOTMIND) {
			eepromSet(&settings, data & 1, data & 2, data & 4, now);
		}
	}
}

// --- The picture ---

static uint16_t pens[3][16][64];
static const struct Layer* drawn;
static unsigned which;

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const struct Layer* const l = drawn;
	const uint16_t* const map = board.layers[which];
	if (l->words == 2) {
		const uint16_t* const cell = map + (row * l->columns + column) * 2;
		bool const wide = hw.machine->kind == WBEACHVL;
		unsigned const color = ((wide ? cell[1] >> 2 : cell[1]) + l->more) % l->colors;
		return (struct ArcCell) { wide && which != TEXT ? cell[0] & 0x7FFFu : cell[0], pens[which][color], wide && which != TEXT && cell[0] >> 15, false };
	}
	// (hrdtimes's front map has four parts of 32 columns, one after the other)
	uint16_t const cell = map[l->columns == 128 ? column / 32 * 0x400 + row * 32 + column % 32 : row * l->columns + column];
	unsigned const color = l->colors == 16 ? cell >> 12 : (cell >> 13) + l->more;
	return (struct ArcCell) { which == TEXT ? cell & 0xFFFu : cell & 0x1FFFu, pens[which][color], false, false };
}

static void layerDraw(struct ArcCanvas* c, unsigned n) {
	const struct Machine* const m = hw.machine;
	const struct Layer* const l = &m->layers[n];
	const struct ArcTiles* const t = &hw.tiles[m->kind == WBEACHVL && n == FRONT ? BACK : n];
	const uint16_t* const scroll = board.scroll + l->place;
	unsigned const x = scroll[0] + (unsigned) l->left, down = scroll[1];
	drawn = l, which = n;
	for (unsigned group = 0; group < 16; group++) {
		for (unsigned i = 0; i < 1u << l->planes; i++) {
			pens[n][group][i] = i || n == BACK ? (uint16_t) (l->first + (group << l->planes) + i) : ARC_CLEAR;
		}
	}
	if (m->kind != WBEACHVL || n != FRONT || !(scroll[1] & 0x0800)) {
		arcMap(c, t, l->columns, l->rows, x, down + TOP, false, false, cellOf);
		return;
	}
	for (int y = 0; y < c->height; y++) {   // each line of the map is moved on its own
		unsigned const line = (down + TOP + (unsigned) y) & 511;
		c->top = y, c->bottom = y + 1;
		arcMap(c, t, l->columns, l->rows, line && line <= 256 ? board.rows[8 * (line - 1)] : x, down + TOP, false, false, cellOf);
	}
	c->top = 0, c->bottom = c->height;
}

// A picture with a byte a dot, seen as it is or half as large
static void pictureDraw(struct ArcCanvas* c) {
	const uint16_t* const scroll = board.scroll + 2;
	unsigned const half = scroll[1] & 0x0400 ? 0 : 1, left = scroll[0] + (unsigned) hw.machine->layers[FRONT].left;
	unsigned const above = scroll[1] - (hw.machine->kind == EXCELSR ? 2u : 0u) + TOP;
	for (unsigned y = 0; y < (unsigned) c->height && scroll[1] & 0x0200; y++) {
		unsigned const row = ((y + above) & 511) << half;
		for (unsigned x = 0; x < WIDTH && row < SIDE; x++) {
			unsigned const column = ((x + left) & 511) << half;
			if (!half && x + 8 <= WIDTH && column + 8 <= SIDE) {
				Dots const eight = dotsLoad(&picture[row * SIDE + column]) & 0xFF;
				dotsStore(&c->dots[y * WIDTH + x], dotsPick((Dots) (eight != 0), eight | 0x100, (Dots) { 0 } + (uint16_t) ARC_CLEAR));
				x += 7;
				continue;
			}
			uint8_t const dot = column < SIDE ? (uint8_t) picture[row * SIDE + column] : 0;
			c->dots[y * WIDTH + x] = dot ? 0x100 | dot : ARC_CLEAR;
		}
	}
}

// Of sprites in one place the last of the list is seen, or on bigtwinb the first; how it stands to the maps is its own. The dots have that in two bits more
static void spritesDraw(struct ArcCanvas* c) {
	const struct Machine* const m = hw.machine;
	bool const wide = m->kind == WBEACHVL, first = m->kind == BIGTWINB;
	unsigned const base = wide ? 0x600 : first ? 0x300 : 0x200, count = wide ? 32 : 16, words = m->listSize / 2, groups = m->parts ? 32 : 16;
	unsigned end = words - 4;
	for (unsigned i = 4; i < words; i += 4) {
		if (board.list[i - 1] == END) {
			end = i - 4;
			break;
		}
	}
	for (unsigned n = 4; n <= end; n += 4) {
		unsigned const i = first ? end + 4 - n : n;
		uint16_t const y = board.list[i - 1], w = board.list[i + 1];
		unsigned const color = first ? w >> 12 : (w >> 9 & 31) / (count / 16);
		unsigned const kind = first ? 0 : w >> 15 ? 1 : (color & 12) == 12 ? 2 : 0;
		uint16_t own[64];
		for (unsigned k = 0; k < 64; k++) {
			own[k] = k % count ? (uint16_t) (kind << 12 | (base + color % groups * count + k % count)) : ARC_CLEAR;
		}
		arcDraw(c, &hw.tiles[wide ? BACK : SPRITES], (uint32_t) board.list[i + 2] >> m->shift, own, y & 0x4000, false, (w & 0x1FF) - 23 + m->left,
			((248 - m->side - y) & 0xFF) + m->up - TOP);
	}
}

static void draw(void) {
	static uint16_t dots[4][WIDTH * MOST];
	static uint32_t colors[COLORS];
	const struct Machine* const m = hw.machine;
	struct ArcCanvas c[4];
	for (unsigned i = 0; i < 4; i++) {
		c[i] = (struct ArcCanvas) { .dots = dots[i], .width = WIDTH, .height = m->height };
		arcCanvasStart(&c[i], i ? ARC_CLEAR : 0);
	}
	if (m->layers[FRONT].words == 1 && !(board.scroll[6] & 1)) {  // switched off
		memset(arcPicture, 0, sizeof(arcPicture[0]) * WIDTH * m->height);
		return;
	}
	plainColors(colors, board.color, COLORS, m->kind == WBEACHVL ? PLAIN_RGBX : PLAIN_RGBRGBX);
	layerDraw(&c[BACK], BACK);
	if (m->layers[FRONT].words) {
		layerDraw(&c[FRONT], FRONT);
	} else {
		pictureDraw(&c[FRONT]);
	}
	layerDraw(&c[TEXT], TEXT);
	spritesDraw(&c[SPRITES]);
	for (int i = 0; i < WIDTH * m->height; i++) {
		if (!(i & 7) && i + 8 <= WIDTH * m->height) {  // eight dots without a sprite, as most are
			uint64_t sprites8[2];
			memcpy(sprites8, &dots[SPRITES][i], sizeof(sprites8));
			if ((sprites8[0] & sprites8[1]) == ARC_CLEAR * UINT64_C(0x0001000100010001)) {
				Dots const front = dotsLoad(&dots[FRONT][i]), text = dotsLoad(&dots[TEXT][i]);
				Dots const under = dotsPick((Dots) (front != (uint16_t) ARC_CLEAR), front, dotsLoad(&dots[BACK][i]));
				uint16_t seen[8];
				dotsStore(seen, dotsPick((Dots) (text != (uint16_t) ARC_CLEAR), text, under));
				for (int k = 0; k < 8; k++) {
					arcPicture[i + k] = colors[seen[k] % COLORS];
				}
				i += 7;
				continue;
			}
		}
		uint16_t const front = dots[FRONT][i], text = dots[TEXT][i], sprite = dots[SPRITES][i];
		bool const under = m->kind == EXCELSR && text != ARC_CLEAR;
		unsigned const covered = 1u | (front != ARC_CLEAR ? 2 : 0) | (under ? 4 : 0);
		uint16_t dot = under ? text : front != ARC_CLEAR ? front : dots[BACK][i];
		if (sprite != ARC_CLEAR && !(m->hidden[sprite >> 12] >> covered & 1)) {
			dot = sprite & 0xFFF;
		}
		arcPicture[i] = colors[(text != ARC_CLEAR && m->kind != EXCELSR ? text : dot) % COLORS];
	}
}

// --- Loading ---

// Tiles whose dots are in two bytes out of one half of the ROMs and two out of the other
static bool pairsLoad(struct ArcTiles* to, const char* tag, uint32_t start, unsigned side, uint32_t count) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const half = from ? (uint32_t) from->size * 4 : 0, at = start * 8;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .count = count, .step = side == 16 ? 512 : 128,
		.plane = { half + at + 8, half + at, at + 8, at } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i / 8 * 256 + i % 8, l.y[i] = i * 16;
	}
	return from && start * 8 + count * l.step <= half && arcTilesLoad(to, from, &l);
}

static uint32_t tilesIn(const char* tag, unsigned share) {
	const struct ArcMemory* const from = arcMemory(tag);
	return from ? (uint32_t) from->size / 64 / share : 0;
}

static bool tilesLoad(void) {
	struct ArcTiles* const t = hw.tiles;
	uint32_t const quarter = tilesIn("tiles", 4), sprites = tilesIn("sprites", 2);
	switch (hw.machine->kind) {
	case BIGTWIN:
		return plainPlanes(&t[BACK], "tiles", 16, 4, true, 0) && plainPlanes(&t[TEXT], "tiles", 8, 4, true, 32) && plainPlanes(&t[SPRITES], "sprites", 32, 4, true, 0);
	case EXCELSR:
		return plainPlanes(&t[BACK], "tiles", 16, 4, true, 0) && plainPlanes(&t[TEXT], "tiles", 16, 4, true, 0) && plainPlanes(&t[SPRITES], "sprites", 16, 4, true, 0);
	case WBEACHVL: return plainPlanes(&t[BACK], "tiles", 16, 6, true, 0) && plainPlanes(&t[TEXT], "tiles", 8, 6, true, 0);
	case BIGTWINB:
		return pairsLoad(&t[BACK], "tiles", 0, 16, quarter) && pairsLoad(&t[FRONT], "tiles", 0x40000, 16, quarter) &&
			pairsLoad(&t[TEXT], "tiles", 0x40000, 8, 0x1000) && plainPlanes(&t[SPRITES], "sprites", 32, 4, true, 0);
	case HRDTIMES:
		return pairsLoad(&t[BACK], "tiles", 0, 16, quarter) && pairsLoad(&t[FRONT], "tiles", 0x80000, 16, quarter) &&
			pairsLoad(&t[TEXT], "tiles", 0xFC000, 8, 0x400) && pairsLoad(&t[SPRITES], "sprites", 0, 16, sprites);
	case HOTMIND:
		return pairsLoad(&t[BACK], "tiles", 0, 16, quarter) && pairsLoad(&t[FRONT], "tiles", 0x20000, 16, quarter) &&
			pairsLoad(&t[TEXT], "tiles", 0x30000, 8, 0x1000) && pairsLoad(&t[SPRITES], "sprites", 0, 16, sprites);
	default:
		return pairsLoad(&t[BACK], "tiles", 0, 16, 2 * quarter) && pairsLoad(&t[FRONT], "tiles", 0, 16, 2 * quarter) &&
			pairsLoad(&t[TEXT], "tiles", 0x30000, 8, 0x1000) && pairsLoad(&t[SPRITES], "sprites", 0, 16, sprites);
	}
}

// Some of the PICs were read out as text, with their fuses
static bool picLoad(void) {
	const struct ArcMemory* const controller = arcMemory("audiomcs");
	if (controller && controller->size == 0x1000) {
		hw.controller = (struct Arc8051Bus) { .rom = controller->data, .mask = 0xFFF, .in = controllerIn, .out = controllerOut };
		return true;
	}
	const struct ArcMemory *const plainly = arcMemory("audiopic"), *const text = arcMemory("pic_hex");
	if (!plainly || plainly->size < 2 * PIC_WORDS) {
		return false;
	}
	for (unsigned i = 0; i < PIC_WORDS; i++) {
		program[i] = (uint16_t) (plainly->data[2 * i] | plainly->data[2 * i + 1] << 8);
	}
	bool const watched = text && picHexRead(text, program, PIC_WORDS) & PIC_WATCHDOG;
	hw.pic = (struct Pic16c5xBus) { .program = program, .mask = PIC_WORDS - 1, .banked = true, .three = true, .watchdog = watched ? WATCHED : 0, .in = picIn,
		.out = picOut };
	return true;
}

static void clocksSet(void) {
	board.picClock.hertz = CLOCK / (hw.controller.rom ? ARC_8051_DIVIDER : PIC16C5X_CLOCKS), board.picClock.base = FRAMES * LINES * LINE;
}

static void stateLoaded(void) {
	plainLoaded();
	eepromLoaded(&settings);
	pic16c5xLoaded(&board.pic);
	arc8051Loaded(&board.controller);
	board.part &= (uint8_t) (hw.parts - 1);
	board.picClock.rest %= FRAMES * LINES * LINE;
	board.dispensed = 0;
	clocksSet();
}

static void unload(void) {
	for (unsigned i = 0; i < 4; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	const struct ArcMemory *const oki = arcMemory("oki"), *const rom = arcMemory("maincpu");
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !oki || oki->size < 2 * PART || !rom || !picLoad() || !tilesLoad()) {
		return false;
	}
	const struct Machine* const m = hw.machine;
	const struct Layer* const l = m->layers;
	struct Plain with = {           // (58 frames a second are MAME's guess)
		.hertz = CLOCK, .ticks = FRAMES * LINES * LINE, .line = LINE, .lines = LINES, .bottom = TOP + MOST, .width = WIDTH, .height = m->height, .rom = m->rom,
		.ram = { { m->ram, m->ramSize, ram }, { l[BACK].at, l[BACK].size, board.layers[BACK] },
			{ l[FRONT].at, l[FRONT].size, l[FRONT].words ? board.layers[FRONT] : picture }, { l[TEXT].at, l[TEXT].size, board.layers[TEXT] },
			{ m->list, m->listSize, board.list }, { m->color, sizeof(board.color), board.color }, { m->scroll, 14, board.scroll },
			{ m->kind == WBEACHVL ? 0x50F000 : 0xFF0000, m->kind == WBEACHVL ? 0x1000 : m->kind == LUCKBOOMH ? sizeof(board.kept) : 0,
				m->kind == WBEACHVL ? board.rows : board.kept } },
		.ports = { { m->ports + 2, "P1" }, { m->ports + 12, "DSW1" }, { m->ports + 10, "DSW2" }, { m->ports + 4, "P2" } },
		.asks = { { TOP + MOST, m->level } }, .side = { .oki = { { "oki", 1000000, true, 1.0 } }, .place = partOf }, .read = readOther, .write = writeOther,
		.others = othersTo, .draw = draw, .mix = frameEnd,
	};
	hw.parts = 1;
	while (hw.parts < 8 && 2 * (size_t) hw.parts * PART <= oki->size) {
		hw.parts *= 2;
	}
	hw.system = arcPort(m->kind == HOTMIND || m->kind == LUCKBOOMH ? "COINS" : "SYSTEM");
	if (m->kind == HOTMIND || m->kind == LUCKBOOMH) {
		hw.dispensers = arcPort("DISPENSER");
		with.ports[3].tag = NULL;
	} else if (m->kind == WBEACHVL) {
		with.ports[1].at = m->ports + 8, with.ports[1].tag = "P3", with.ports[2].tag = "P4";
	}
	if (m->kind == LUCKBOOMH) {
		with.ports[1].tag = "SERVICE", with.ports[2].tag = NULL;
	}
	return plainLoad(&with);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	memset(&settings, 0, sizeof(settings));
	memset(board.kept, 0, sizeof(board.kept));
	arcKept = m->kind == LUCKBOOMH ? (struct ArcKept) { (uint8_t*) board.kept, sizeof(board.kept) } :
		(struct ArcKept) { settings.data, m->kind == WBEACHVL || m->kind == HOTMIND ? sizeof(settings.data) : 0 };
	arcWork = (struct ArcWork) { ARC_BIG(ram), m->ramSize, m->ram };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) ram, 0x10000, m->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.layers[BACK], sizeof(board.layers[0]), m->layers[BACK].at };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.layers[FRONT], sizeof(board.layers[0]), m->layers[FRONT].at };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.layers[TEXT], sizeof(board.layers[0]), m->layers[TEXT].at };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), m->list };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), m->color };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.scroll, 14, m->scroll };
	arcStatePart(ram, m->ramSize, NULL);
	if (!m->layers[FRONT].words) {
		arcStatePart(picture, sizeof(picture), NULL);
	}
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	static uint16_t kept[sizeof(board.kept) / 2];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, sizeof(kept));
	memset(ram, 0, sizeof(ram));
	memset(picture, 0, sizeof(picture));
	clocksSet();
	board.part = hw.parts > 1;
	eepromPower(&settings, EEPROM_WORDS);
	plainPower();
	pic16c5xPower(&board.pic, &hw.pic);
	arc8051Reset(&board.controller);
}

static void mode(void) {
}

const struct ArcBoard playmarkBoard = { "Playmark's boards with a PIC for the sound", load, unload, power, plainFrame, mode };
