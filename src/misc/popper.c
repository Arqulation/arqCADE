/* Copyright (c) Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's omori/popper.cpp (BSD-3-Clause). */

// Omori's other board of 1983: two Z80s that share memory, two maps out of the same characters, objects in sixteen bands, and two PSGs

#include "popper.h"
#include "../classic/resnet.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: cycles of either Z80
	LINES = 264, TICKS_LINE = 192, TICKS_FRAME = LINES * TICKS_LINE, HERTZ = 3072000, TICKS_STEP = 16, STEPS_SAMPLE = 4,
	SAMPLES = TICKS_FRAME / TICKS_STEP / STEPS_SAMPLE, LEFT = 48, WIDTH = 280, TOP = 16, HEIGHT = 224, BLANK = TOP + HEIGHT,
	RAM = 0x1000, MAP = 0x100, SHADES = 0x900, OBJECTS = 0x800, SHARED = 0x800, COLORS = 64, CHIPS = 2,
};
enum Port { IN0, IN1, DSW1, DSW2, PORTS };
enum Latch { ASKS = 1, TURNED = 2, BRIGHT = 4, PAGE = 8 };

static struct {
	struct ArcZ80 cpu, sub;
	struct Psg psg[CHIPS];
	uint8_t ram[RAM], objects[OBJECTS], shared[SHARED];
	uint8_t latch, late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles back, front, objects;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, subBus;
static struct ArcStream notes[CHIPS];

// --- The second Z80, with the sound ---

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };

static void psgSend(unsigned n, unsigned port, uint8_t data) {
	if (port == 2) {
		psgTo(&board.psg[n], &wiring, arcZ80Now() / TICKS_STEP, &notes[n]);
		psgWrite(&board.psg[n], &wiring, data);
	} else if (port != 1) {
		psgAddress(&board.psg[n], data);
	}
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0xC000) {
		for (unsigned n = 0; n < CHIPS && at < 0xA000 && (at & 3) == 3; n++) {
			for (unsigned i = 0; i < 14; i++) {     // both are reset
				psgSend(n, 0, (uint8_t) i);
				psgSend(n, 2, 0);
			}
			psgSend(n, 0, 0);
		}
		psgSend(at >> 13 & 1, at & 3, data);
	}
}

static void subTo(int64_t ticks) {
	arcZ80Run(&board.sub, &subBus, ticks);
}

static void meet(void) {                           // the first processor is about to touch what they share
	if (!arcMameLike) {                            // (MAME has them run in turn, four cycles each)
		subTo(arcZ80Now());
	}
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	unsigned data = 0;
	switch (at >> 10) {
	case 0xD800 >> 10: case 0xDC00 >> 10:
		meet();
		return board.shared[at & (SHARED - 1)];
	case 0xE000 >> 10:
		for (unsigned i = 0; i < PORTS; i++) {
			unsigned const pins = *hw.port[i] >> (at & 3);
			data |= (pins & 1) << (2 * i) | (pins >> 4 & 1) << (2 * i + 1);
		}
		return (uint8_t) data;
	case 0xE400 >> 10:
		meet();
		board.sub.nmi = 1;
		return 0;
	case 0xF800 >> 10:
		meet();
		arcZ80Reset(&board.sub);
		return 0;
	default:                                       // (FC00: the watchdog)
		return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xE000) {
		board.latch = (uint8_t) ((board.latch & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
	} else if (at >= 0xD800) {
		meet();
		board.shared[at & (SHARED - 1)] = data;
	}
}

// --- The picture ---

static bool ahead;                                      // the cells in front of the objects are asked for, or the others

static struct ArcCell cellOf(unsigned column, unsigned row, bool front) {
	static uint16_t pens[4];
	unsigned const at = column * 32 + row, shades = board.ram[SHADES + at], back = shades >> 4 & 7;
	bool const high = shades & 0x80 && (front || back);
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = high != ahead ? ARC_CLEAR : front ? (i ? (uint16_t) ((shades & 15) * 4 + i) : ARC_CLEAR)
			: !i ? (uint16_t) ((board.latch & BRIGHT ? back : 8 + back) * 4) : ARC_CLEAR;
	}
	return (struct ArcCell) { board.ram[MAP + at] | (board.latch & PAGE) * 32u, pens, false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(column, row, false);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(column, row, true);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.latch & TURNED;
	arcCanvasStart(&canvas, 0);
	ahead = false;
	arcMap(&canvas, &hw.back, 48, 32, LEFT, TOP, turned, turned, backCell);
	arcMap(&canvas, &hw.front, 48, 32, LEFT, TOP, turned, turned, frontCell);
	for (unsigned i = 0; i < OBJECTS; i += 4) {
		// Each 32 of them are only looked at in 16 lines of their own.
		const uint8_t* const o = board.objects + i;
		uint16_t pens[4] = { ARC_CLEAR };
		if ((o[0] + (turned ? 2 : 0)) >> 4 != (int) (~i >> 7 & 15)) {
			continue;
		}
		for (unsigned n = 1; n < 4; n++) {
			pens[n] = (uint16_t) ((o[2] & 15) * 4 + n);
		}
		int const x = turned ? 296 - o[3] : 64 + o[3], y = turned ? 2 + o[0] : 240 - o[0];
		arcDraw(&canvas, &hw.objects, o[1], pens, !(o[2] & 0x40) == turned, !(o[2] & 0x80) == turned, x - LEFT, y - TOP);
	}
	ahead = true;
	arcMap(&canvas, &hw.back, 48, 32, LEFT, TOP, turned, turned, backCell);
	arcMap(&canvas, &hw.front, 48, 32, LEFT, TOP, turned, turned, frontCell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sub);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "in1", "in0", "dsw2", "dsw1" };  // (as they lie on the bus)
	static struct ArcLayout const one = { 8, 8, 1, 0x200, 128, { 0 }, { 8, 9, 10, 11, 0, 1, 2, 3 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	static struct ArcLayout const two = { 8, 8, 2, 0x200, 128, { 0, 4 }, { 8, 9, 10, 11, 0, 1, 2, 3 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	static struct ArcLayout const large = { 16, 16, 2, 0x100, 256, { 0, 0x10000 }, { 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7 },
		{ 0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("subcpu"), *const proms = arcMemory("colors");
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !sub || sub->size < 0x2000 || !proms || proms->size < COLORS || !tiles || tiles->size < 0x2000 || !objects
			|| objects->size < 0x4000 || !arcTilesLoad(&hw.back, tiles, &one) || !arcTilesLoad(&hw.front, tiles, &two)
			|| !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static struct Net const net = { NET_TTL, NET_PLAIN, 5000, { { NET_NONE, 3, 0, 0, { 1000, 470, 220 } }, { NET_NONE, 3, 0, 0, { 1000, 470, 220 } },
		{ NET_NONE, 2, 0, 0, { 470, 220 } } } };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = (uint32_t) netLevel(&net, 0, bits & 7) << 16 | (uint32_t) netLevel(&net, 1, bits >> 3 & 7) << 8 | netLevel(&net, 2, bits >> 6);
	}
	netSpread(hw.colors, COLORS);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nowhereRead, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.objects, board.objects);
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = nowhereRead, subBus.writeOther = subWrite, subBus.in = nowhereRead, subBus.out = nowhere;
	arcZ80Map(&subBus, 0x0000, 0x1FFF, sub->data, NULL);
	for (unsigned at = 0xC000; at < 0xE000; at += SHARED) {
		arcZ80Map(&subBus, (uint16_t) at, (uint16_t) (at + SHARED - 1), board.shared, board.shared);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) HERTZ / (TICKS_STEP * STEPS_SAMPLE);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.objects, OBJECTS, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.shared, SHARED, 0xD800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sub);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The second Z80 is asked during every 32nd line.
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	int64_t const slice = arcMameLike ? 4 : TICKS_LINE;
	for (unsigned i = 0; i < LINES; i++) {
		unsigned const line = (BLANK + i) % LINES;
		board.cpu.nmi |= !i && !board.late && board.latch & ASKS;
		board.sub.irq = !(line & 31);
		for (int64_t at = i * TICKS_LINE + slice; at <= (int64_t) (i + 1) * TICKS_LINE; at += slice) {
			arcZ80Run(&board.cpu, &bus, at);
			subTo(at);
		}
	}
	board.late = 0;
	show();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		psgTo(&board.psg[n], &wiring, TICKS_FRAME / TICKS_STEP, &notes[n]);
		arcStreamMix(&notes[n], sums, SAMPLES);
		psgFrame(&board.psg[n], TICKS_FRAME / TICKS_STEP);
	}
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
	arcZ80Frame(&board.sub, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard popperBoard = { "Omori's board with two Z80s", load, unload, power, frame, mode };
