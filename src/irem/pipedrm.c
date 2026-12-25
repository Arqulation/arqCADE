/* Copyright (c) Takahiro Nogi. Bryan McPhail, Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/pipedrm.cpp and vsystem/fromance_v.cpp (BSD-3-Clause). */

// Video System's boards of 1990 with a Z80 in front: two maps of 64 by 64 tiles of 8 by 4 dots, one at a time in the Z80's memory. pipedrm's only move
// up and down, and it has the VS8904 and VS8905 for sprites (vsspr.h), whose list is the end of the colors' RAM; hatris' move to the side too, and it
// has no sprites and an older sound chip. The sound's side is in vssound.c.

#include "pipedrm.h"
#include "vssound.h"
#include "vsspr.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 30000000, TICKS_FRAME = HERTZ / 60, MAIN_HERTZ = 6000000,  // (60 frames a second is MAME's guess)
	WIDTH = 352, HEIGHT = 240, COLORS = 0x800, BODY_COLORS = 0x400, BANK = 0x2000, BODIES = 0xC00, WORDS = 0x200, DOWN = 0xF9,
	ACROSS = 0x1F7, ACROSS_TURNED = 185,
};
enum Port { P1, P2, DSW1, DSW2, SYSTEM, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t bank;                    // the program's (bits 0 to 2), the map that the Z80 sees (3), and the picture the other way round (6)
	uint8_t down[2], late;           // how far the rear map is, and the front one
	uint16_t across[2];
	uint8_t high;                    // hatris': what it last wrote to where it chooses the map, with the top bits of the places to the side
	uint8_t spare[7];
	uint8_t work[0x2000], palette[0x1000], maps[2][0x3000];
} board;
static struct {
	bool hatris;
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	struct ArcTiles tiles[2], bodies;
	uint16_t pens[COLORS / 16][16], clear[COLORS / 16][16];
} hw;
static const uint8_t blank[0x10000];  // where hatris has no ROM
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH], numbers[COLORS];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell cellOf(unsigned l, unsigned at) {
	const uint8_t* const m = board.maps[l];
	return (struct ArcCell) { (m[at] & 0x80u) << 9 | (unsigned) m[0x1000 + at] << 8 | m[0x2000 + at], (l ? hw.clear : hw.pens)[m[at] & 0x7F], false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(0, row * 64 + column);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(1, row * 64 + column);
}

static void draw(void) {
	static uint32_t hues[COLORS];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.bank & 0x40;
	uint16_t words[WORDS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const w = board.palette[2 * i] | (unsigned) board.palette[2 * i + 1] << 8, red = w >> 10 & 31, green = w >> 5 & 31, blue = w & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (unsigned i = 0; i < WORDS; i++) {
		words[i] = (uint16_t) (board.palette[BODIES + 2 * i] | board.palette[BODIES + 2 * i + 1] << 8);
	}
	arcCanvasStart(&c, 0);
	arcMap(&c, &hw.tiles[0], 64, 64, board.across[0], board.down[0], turned, turned, backCell);
	arcMap(&c, &hw.tiles[1], 64, 64, board.across[1], board.down[1], turned, turned, frontCell);
	struct VsSprites const all = { .words = words, .tiles = &hw.bodies, .pens = numbers + BODY_COLORS, .x = -13, .y = -6 };
	if (!hw.hatris) {
		vsSpritesDraw(&c, NULL, &all, VS_LOW, false, turned);
		vsSpritesDraw(&c, NULL, &all, VS_HIGH, false, turned);
	}
	arcCanvasShow(&c, 0, 0, hues);
}

// --- The Z80's bus ---

static void bankSet(void) {
	unsigned const map = board.bank >> 3 & 1;
	arcZ80Map(&bus, 0xA000, 0xBFFF, hw.banks + (board.bank & 7) * BANK, NULL);
	arcZ80Map(&bus, 0xD000, 0xFFFF, board.maps[map], board.maps[map]);
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	return port >= 0x20 && port < 0x20 + PORTS ? (uint8_t) *hw.port[port - 0x20] : port == 0x25 ? vsSoundWaits(nowTicks()) : 0;
}

// hatris' maps to the side: 512 dots go round, and turned the counting begins elsewhere
static void sideSet(unsigned l, uint8_t data) {
	unsigned const at = data | (board.high >> (l ? 3 : 5) & 1u) << 8;
	if (hw.hatris) {
		board.across[l] = (uint16_t) ((at - (board.bank & 0x40 ? ACROSS_TURNED : ACROSS)) & 0x1FF);
	}
}

static void portOut(uint16_t port, uint8_t data) {
	uint8_t const down = (uint8_t) (board.bank & 0x40 ? data : data - DOWN);
	switch (port & 0xFF) {
	case 0x20: vsSoundSend(nowTicks(), data); break;
	case 0x21:
		board.high = data;
		board.bank = hw.hatris ? (uint8_t) ((data & 1) << 6 | (data & 2 ? 0 : 8)) : data;
		bankSet();
		break;
	case 0x22: sideSet(1, data); break;
	case 0x24: sideSet(0, data); break;
	case 0x23: board.down[hw.hatris] = down; break;          // (hatris has the two maps the other way round)
	case 0x25: board.down[!hw.hatris] = down; break;
	default: break;                  // (10 and 11 are the picture's timing)
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	arcZ80Loaded(&board.cpu);
	board.late &= 1, board.across[0] &= 0x1FF, board.across[1] &= 0x1FF;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]), arcTilesFree(&hw.tiles[1]), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	static const uint32_t across[16] = { 12, 8, 28, 24, 4, 0, 20, 16, 44, 40, 60, 56, 36, 32, 52, 48 };
	const struct ArcMemory* const from[3] = { arcMemory("gfx1"), arcMemory("gfx2"), arcMemory("gfx3") };
	struct ArcLayout t = { .width = 8, .height = 4, .planes = 4, .step = 128, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout b = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		t.x[i] = (i ^ 1) * 4, t.y[i] = i * 32, b.x[i] = across[i], b.y[i] = i * 64;
	}
	for (unsigned i = 0; i < (hw.hatris ? 2u : 3u); i++) {
		struct ArcLayout* const l = i == 2 ? &b : &t;
		l->count = from[i] ? (uint32_t) from[i]->size * 8 / l->step : 0;
		if (!l->count || !arcTilesLoad(i == 2 ? &hw.bodies : &hw.tiles[i], from[i], l)) {
			return false;
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2", "SYSTEM" };
	static const struct VsSoundWires sound = {
		.chip = 0x18, .bank = 0x04, .latch = 0x16, .heard = 0x17, .banks = 2, .one = true, .hertz = 14318181 / 4, .chipHertz = 8000000, .fm = 0.5, .psg = 0.75,
	};
	static const struct VsSoundWires olderSound = {  // (MAME has found that hatris misses sounds with the NMI connected)
		.chip = 0x00, .unseen = 0x08, .latch = 0x04, .heard = 0x05, .banks = 2, .one = true, .older = true, .deaf = true, .hertz = 14318181 / 4,
		.chipHertz = 8000000, .fm = 0.5, .psg = 0.75,
	};
	const struct ArcMemory *const program = arcMemory("maincpu"), *const talker = arcMemory("sub");
	memset(&hw, 0, sizeof(hw));
	hw.hatris = !strcmp(arcGame.set->machine, "hatris");
	if (!hw.hatris && strcmp(arcGame.set->machine, "pipedrm")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	size_t const least = hw.hatris ? 0x8000 : 0x20000;
	if (!program || program->size < least || !talker || talker->size < least || !tilesLoad()) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.banks = hw.hatris ? blank : program->data + 0x10000;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		numbers[i] = hw.pens[i >> 4][i & 15] = (uint16_t) i, hw.clear[i >> 4][i & 15] = (i & 15) == 15 ? ARC_CLEAR : (uint16_t) i;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x9FFF, board.work, board.work);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.palette, board.palette);
	bankSet();
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.palette, sizeof(board.palette), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	vsSoundLoad(hw.hatris ? &olderSound : &sound, talker->data, hw.hatris ? blank : talker->data + 0x10000, HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	vsSoundPower();
	bankSet();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	vsSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard pipedrmBoard = { "Video System's board of 1990 with a Z80", load, unload, power, frame, mode };
