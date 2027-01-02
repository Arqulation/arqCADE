/* Copyright (c) Tomasz Slanina, Roberto Fresca
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/4enraya.cpp (BSD-3-Clause). */

// IDSA's board of 1990 and others like it: a Z80, one map of characters in eight colors, and a PSG. A PROM says what is where on IDSA's own.

#include "fenraya.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x1000, MAP = 0x1000, KEPT = 0x800, FRAMES = 60, ASKS = 4 };  // interrupts a frame
enum Port { P0, P1, P2, P3, PORTS };
static struct Machine {
	const char* name;
	uint32_t base;                                 // ticks a second, a whole number of which are a cycle and a step of the PSG
	uint8_t cycle, step, steps;                    // ticks, ticks, and the steps to a sample
	double gain;
	bool prom, brg, mirrored;                      // memory by the PROM; the colors' bits; two bytes that read back to front
	uint16_t low, lowSize, high, highSize;         // the program's parts at 0000 and 8000: where from, and how long in 256 bytes
} const machines[] = {
	{ "_4enraya", 12000000, 3, 48, 5, 0.3, true, false, false, 0, 0, 0, 0 },
	{ "unkpacg", 12000000, 3, 48, 5, 1, false, false, false, 0, 0x20, 0x8000, 0x20 },
	{ "unkpacga", 12000000, 3, 48, 5, 1, false, false, false, 0x6000, 0x20, 0x8000, 0x80 },
	{ "tourpgum", 18000000, 4, 128, 3, 2, false, false, false, 0, 0x40, 0, 0 },
	{ "chicgum", 18000000, 4, 128, 3, 2, false, true, false, 0, 0x40, 0, 0 },
	{ "strker", 18000000, 4, 128, 3, 2, false, true, true, 0, 0x40, 0, 0 },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	uint8_t ram[RAM], map[MAP];                    // the map: two bytes a character
	uint8_t latch;                                 // for the PSG, on IDSA's board
	uint8_t late;
	uint8_t spare[6];
} board;
static uint8_t kept[KEPT];
static struct {
	const struct Machine* is;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles;
	const uint8_t *program, *routes;
	uint32_t colors[8];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes;

// --- The sound ---

static uint8_t dipsRead(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[P3];
}

static struct PsgWiring wiring = { .in = dipsRead };

static void notesTo(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &notes);
}

static void psgSend(bool data, uint8_t value) {
	if (data) {
		notesTo(arcTicks(&board.clock, arcZ80Now()));
		psgWrite(&board.psg, &wiring, value);
	} else {
		psgAddress(&board.psg, value);
	}
}

// --- The bus ---

static void mapWrite(uint16_t at, uint8_t data) {
	board.map[(at & 0x3FF) * 2] = data, board.map[(at & 0x3FF) * 2 + 1] = at >> 10 & 3;
}

static uint8_t readOther(uint16_t at) {
	if (!hw.is->prom) {
		if (at >> 8 != 0x60) {
			return 0;
		}
		uint8_t data = kept[at & (KEPT - 1)];
		if ((at & 0xFE) == 0xF0) {
			data = (uint8_t) ((data & 0x0F) << 4 | data >> 4), data = (uint8_t) ((data & 0x33) << 2 | (data >> 2 & 0x33));
			data = (uint8_t) ((data & 0x55) << 1 | (data >> 1 & 0x55));
		}
		return data;
	}
	unsigned const route = hw.routes[at >> 12];    // 0: it is chosen
	return (uint8_t) ((route & 1 ? 0 : hw.program[at & 0x7FFF]) | (route & 2 ? 0 : hw.program[(at & 0x7FFF) | 0x8000]) | (route & 4 ? 0 : board.ram[at & (RAM - 1)])
		| (route & 8 ? 0 : board.map[at & (MAP - 1)]));
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const route = hw.is->prom ? hw.routes[at >> 12] : at >> 12 == 7 ? 7 : 15;
	if (!(route & 4)) {
		board.ram[at & (RAM - 1)] = data;
	}
	if (!(route & 8)) {
		mapWrite(at, data);
	}
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	return port <= P2 ? (uint8_t) *hw.port[port] : port == 0x27 && !hw.is->prom ? psgRead(&board.psg, &wiring) : 0;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (!hw.is->prom) {
		if (port == 0x17 || port == 0x37) {
			psgSend(port == 0x17, data);
		}
	} else if (port == 0x23) {
		board.latch = data;
	} else if (port == 0x33 && data & 4 && (data & 3) != 1) {
		psgSend((data & 3) == 2, board.latch);
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t const pens[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
	const uint8_t* const at = board.map + (row * 32 + column) * 2;
	return (struct ArcCell) { at[0] | (uint32_t) at[1] << 8, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t stepRest) {
	arcClockSet(&board.clock, hw.is->base / hw.is->cycle, hw.is->base);
	arcClockSet(&board.stepClock, hw.is->base / hw.is->step, hw.is->base);
	board.clock.rest = rest % hw.is->base, board.stepClock.rest = stepRest % hw.is->base;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.stepClock.rest);
	arcZ80Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

// Whether two data lines of the program are the other way round. Nothing but the sets' names tells.
static bool scrambled(void) {
	static const char* const sets[] = { "unkpacg", "unkpacgb", "unkpacga", "unksig", "unksiga" };
	for (unsigned i = 0; i < sizeof(sets) / sizeof(sets[0]); i++) {
		if (!strcmp(arcGame.wiredAs->name, sets[i])) {
			return true;
		}
	}
	return false;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "DSW1", "IN1", "IN2", "DSW2" }, { "DSW", "INPUTS", "SYSTEM", NULL } };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const tiles = arcMemory("chars"), *const routes = arcMemory("pal_prom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = strcmp(arcGame.set->machine, machines[i].name) ? hw.is : &machines[i];
	}
	uint32_t const third = tiles ? tiles->size / 3 * 8 : 0;
	struct ArcLayout const layout = { 8, 8, 3, third / 64, 64, { third, 2 * third, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	if (!hw.is || !program || program->size < 0x10000 || third < 0x10000 || (hw.is->prom && (!routes || routes->size < 0x10)) || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		const char* const tag = tags[hw.is->prom][i];
		hw.port[i] = tag ? arcPort(tag) : NULL;
	}
	if (scrambled()) {
		for (uint32_t i = 0x8000; i < 0x10000; i++) {
			uint8_t* const byte = program->data + i;
			*byte = (uint8_t) ((*byte & ~3) | (*byte & 1) << 1 | (*byte >> 1 & 1));
		}
	}
	memset(kept, 0, sizeof(kept));
	hw.program = program->data, hw.routes = routes ? routes->data : NULL;
	for (unsigned i = 0; i < 8; i++) {
		unsigned const red = hw.is->brg ? i >> 1 & 1 : i & 1, green = hw.is->brg ? i >> 2 : i >> 1 & 1, blue = hw.is->brg ? i & 1 : i >> 2;
		hw.colors[i] = red * 0xFF0000 | green * 0xFF00 | blue * 0xFF;
	}
	wiring.steps = hw.is->steps;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	if (hw.is->prom) {
		for (unsigned page = 0; page < 16; page++) {
			unsigned const at = page << 12, route = ~routes->data[page] & 15;
			const uint8_t* const from = route == 1 ? program->data + (at & 0x7000) : route == 2 ? program->data + 0x8000 + (at & 0x7000) : route == 4 ? board.ram : NULL;
			if (from) {
				arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + 0xFFF), from, route == 4 ? board.ram : NULL);
			}
		}
	} else {
		arcKept = (struct ArcKept) { kept, KEPT };
		arcZ80Map(&bus, 0x0000, (uint16_t) (hw.is->lowSize * 0x100 - 1), program->data + hw.is->low, NULL);
		if (hw.is->highSize) {
			arcZ80Map(&bus, 0x8000, (uint16_t) (0x8000 + hw.is->highSize * 0x100 - 1), program->data + hw.is->high, NULL);
		}
		arcZ80Map(&bus, 0x6000, 0x67FF, kept, kept);
		if (hw.is->mirrored) {
			arcZ80Map(&bus, 0x6000, 0x60FF, NULL, kept);
		}
	}
	arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0 };
	arcWatched[1] = (struct ArcWork) { kept, KEPT, 0x6000 };
	arcWatched[2] = (struct ArcWork) { board.map, MAP, 0 };
	arcWork = arcWatched[!hw.is->prom];

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) hw.is->base / (hw.is->step * hw.is->steps);
	arcOutput.aspect = 4.0 / 3.0;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	clocksSet(0, 0);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, hw.is->gain * 0.5);
	board.late = 1;                                // the first interrupt comes a quarter of a frame after it is turned on
}

// From one blank's start to the next, with four interrupts
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint32_t const ticks = hw.is->base / FRAMES;
	for (unsigned i = 0; i < ASKS; i++) {
		arcZ80Run(&board.cpu, &bus, arcCycleFrom(&board.clock, ticks / ASKS * i));
		board.cpu.irq |= i || !board.late;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	show();
	notesTo(ticks);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, ticks));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, ticks));
}

static void mode(void) {
}

const struct ArcBoard fenrayaBoard = { "IDSA's board of 1990", load, unload, power, frame, mode };
