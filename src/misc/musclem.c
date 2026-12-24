/* Copyright (c) Phil Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/musclem.cpp (BSD-3-Clause). */

// Inter Geo's board of 1997: a 68000, three maps and 512 objects of 256 colors each, and two MSM6295s

#include "musclem.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {                                                  // ticks: halves of a dot
	BASE_HERTZ = 14318181, TICKS_FRAME = 440 * 273 * 2, CPU_HERTZ = 12000000, OKI_HERTZ = 1000000, SAMPLES = 800,
	WIDTH = 312, HEIGHT = 240, LEFT = 16, RAM = 0x10000, MAP = 0x800, OBJECTS = 0x1000, COLORS = 0x400, LAYERS = 3, CHIPS = 2,
};
enum Port { DSW, PORT1, PORT2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Oki6295 oki[CHIPS];
	uint16_t ram[RAM / 2], map[LAYERS][MAP / 2], objects[OBJECTS / 2], shades[COLORS];
	uint16_t scroll[4];                            // of the two maps behind, across and down
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[LAYERS + 1];             // the last: the objects'
	struct Oki6295Rom voices[CHIPS];
} hw;
static struct Arc68kBus bus;
static struct ArcStream said[CHIPS];

static void saidTo(unsigned n, uint64_t ticks) {
	oki6295To(&board.oki[n], &hw.voices[n], arcCycles(&board.okiClock, ticks), &said[n]);
}

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0xC00000: return (uint16_t) *hw.port[DSW];
	case 0xC00088: case 0xC0008A:
		saidTo(at >> 1 & 1, now());
		return oki6295Read(&board.oki[at >> 1 & 1]);
	case 0xC00090: return (uint16_t) *hw.port[PORT1];
	case 0xC00092: return (uint16_t) *hw.port[PORT2];
	default:
		return at >= 0x800000 && at < 0x800800 ? board.map[0][(at & 0x7FE) / 2] : at >= 0x880000 && at < 0x880800 ? board.map[1][(at & 0x7FE) / 2]
			: at >= 0x8C0000 && at < 0x8C0800 ? board.map[2][(at & 0x7FE) / 2] : 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | data);
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	switch (at) {
	case 0xC00080: case 0xC00082: case 0xC00084: case 0xC00086:
		put(&board.scroll[at >> 1 & 3], data, mask);
		return;
	case 0xC00088: case 0xC0008A:
		if (mask & 0xFF) {
			saidTo(at >> 1 & 1, now());
			oki6295Write(&board.oki[at >> 1 & 1], &hw.voices[at >> 1 & 1], (uint8_t) data);
		}
		return;
	case 0xC0008C:
		saidTo(0, now());
		board.oki[0].bank = (data & 3u) * 0x40000;
		return;
	default:                                       // (C00094: two lamps)
		break;
	}
	if (at >= 0x800000 && at < 0x800800) {
		put(&board.map[0][(at & 0x7FE) / 2], data, mask);
	} else if (at >= 0x880000 && at < 0x880800) {
		put(&board.map[1][(at & 0x7FE) / 2], data, mask);
	} else if (at >= 0x8C0000 && at < 0x8C0800) {
		put(&board.map[2][(at & 0x7FE) / 2], data, mask);
	} else if (at >= 0x900000 && at < 0x901000 && !(at & 0x200)) {
		put(&board.shades[(at >> 10 & 3) << 8 | (at >> 1 & 0xFF)], data, mask);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static uint16_t pens[LAYERS + 1][256];

static struct ArcCell cellOf(unsigned layer, unsigned column, unsigned row) {
	return (struct ArcCell) { board.map[layer][row * 32 + column], pens[layer], false, false };
}

static struct ArcCell first(unsigned column, unsigned row) {
	return cellOf(0, column, row);
}

static struct ArcCell second(unsigned column, unsigned row) {
	return cellOf(1, column, row);
}

static struct ArcCell third(unsigned column, unsigned row) {
	return cellOf(2, column, row);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles[2], 32, 32, board.scroll[2] + LEFT - 1u, board.scroll[3], false, false, third);
	arcMap(&canvas, &hw.tiles[1], 32, 32, board.scroll[0] + (unsigned) LEFT, board.scroll[1], false, false, second);
	for (unsigned i = 0; i < OBJECTS / 8; i++) {
		uint16_t const tile = board.objects[i];
		int const y = (int) ((board.objects[0x200 + i] & 0x1FF) ^ 0x100) - 0x100, x = (board.objects[0x400 + i] & 0x3FF) - 1;
		if (tile) {
			arcDraw(&canvas, &hw.tiles[LAYERS], tile, pens[LAYERS], false, false, x - LEFT, y);
			if (x > 512 - 16) {
				arcDraw(&canvas, &hw.tiles[LAYERS], tile, pens[LAYERS], false, false, x - 512 - LEFT, y);
			}
		}
	}
	arcMap(&canvas, &hw.tiles[0], 32, 32, 0, 0, false, false, first);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw & 31, g = raw >> 5 & 31, b = raw >> 10 & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t okiRest) {
	uint64_t const okiBase = (uint64_t) BASE_HERTZ * oki6295Clocks(true);
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, okiBase);
	board.clock.rest = rest % BASE_HERTZ, board.okiClock.rest = okiRest % okiBase;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.okiClock.rest);
	arc68kLoaded(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Loaded(&board.oki[n]);
		arcStreamLoaded(&said[n]);
	}
	board.oki[0].bank &= 0xC0000, board.oki[1].bank = 0;
	board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i <= LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

// These have a byte to a dot already.
static bool tilesLoad(struct ArcTiles* t, const struct ArcMemory* from) {
	t->dots = from ? malloc(from->size) : NULL;
	if (!t->dots) {
		return false;
	}
	memcpy(t->dots, from->data, from->size);
	t->count = from->size / 256, t->width = t->height = 16;
	return true;
}

static bool load(char* problem, size_t size) {
	static const char *const tags[PORTS] = { "DSW", "PORT1", "PORT2" }, *const drawn[LAYERS + 1] = { "gfx1", "gfx2", "gfx3", "gfx4" };
	static uint16_t const bases[LAYERS + 1] = { 0, 0x200, 0x300, 0x100 };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const first1 = arcMemory("oki1"), *const second1 = arcMemory("oki2");
	bool fine = program && program->size >= 0x40000 && first1 && first1->size >= 0x100000 && second1 && second1->size >= 0x40000;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; fine && i <= LAYERS; i++) {
		fine = tilesLoad(&hw.tiles[i], arcMemory(drawn[i]));
		for (unsigned n = 0; n < 256; n++) {
			pens[i][n] = !n && i != 2 ? ARC_CLEAR : (uint16_t) (bases[i] + n);
		}
	}
	if (!fine) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.voices[0] = (struct Oki6295Rom) { first1->data, 0x100000, 0 }, hw.voices[1] = (struct Oki6295Rom) { second1->data, 0x40000, 0 };
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x03FFFF, program->data, NULL);
	arc68kMap(&bus, 0x200000, 0x20FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x840000, 0x840FFF, board.objects, board.objects);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x200000 };
	for (unsigned i = 0; i < LAYERS; i++) {
		arcWatched[1 + i] = (struct ArcWork) { (uint8_t*) board.map[i], MAP, 0x800000 };
	}
	arcWatched[1 + LAYERS] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x840000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said[0]);
	arcStreamPart(&said[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	arc68kPower(&board.cpu, &bus);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Power(&board.oki[n], true);
		arcStreamSet(&said[n], (double) OKI_HERTZ / oki6295Clocks(true), arcOutput.soundRate, 16);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		saidTo(n, TICKS_FRAME);
		arcStreamMix(&said[n], sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const samples = arcClockFrame(&board.okiClock, TICKS_FRAME);
	oki6295Frame(&board.oki[0], samples);
	oki6295Frame(&board.oki[1], samples);
}

static void mode(void) {
}

const struct ArcBoard musclemBoard = { "Inter Geo's board of 1997", load, unload, power, frame, mode };
