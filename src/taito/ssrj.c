/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/ssrj.cpp (BSD-3-Clause). */

// Taito's small race board of 1985: a Z80 and a PSG, and four maps of characters, of which one holds the cars: each is five columns of it, put
// anywhere. Nobody has read its color PROMs out yet, so the colors are a guess.

#include "ssrj.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 8000000 * 3, TICKS_FRAME = BASE_HERTZ / 60, CPU_HERTZ = 4000000,  // (60 frames a second is a guess, and so is how wide its picture is)
	STEP_HERTZ = 1600000 / PSG_CLOCKS, STEPS = 4, SOUND_RATE = STEP_HERTZ / STEPS,
	WIDTH = 272, TOP = 8, HEIGHT = 240, SETS = 16, COLORS = SETS * 8, MAP = 0x800, MAPS = 4, RAM = 0x800, LISTS = 0x800,
	CARS = 6, CAR = 0x80, CAR_SIZE = 20, CARS_MAP = 2, LAST_MAP = 0x101,
};
enum Port { IN0, IN1, IN2, IN3, PORTS };

// MAME's guesses
static const uint32_t guesses[SETS][8] = {
	{ 0x000000, 0x2A578C, 0x000000, 0x214BA0, 0xFFFFFF, 0x253851, 0x1F1F2F, 0x377BBE },
	{ 0x000000, 0x006329, 0x0000FF, 0x00FF00, 0xFFFFFF, 0xFF0000, 0x002D69, 0xFFFF00 },
	{ 0x000000, 0x002000, 0x004000, 0x006000, 0x008000, 0x00A000, 0x00C000, 0x00F000 },
	{ 0x000000, 0x200020, 0x400040, 0x600060, 0x800080, 0xA000A0, 0xC000C0, 0xF000F0 },
	{ 0x000000, 0xFF0000, 0x7F0000, 0x000000, 0x000000, 0xAF0000, 0xFFFFFF, 0xFF7F7F },
	{ 0x000000, 0x202020, 0x404040, 0x606060, 0x808080, 0xA0A0A0, 0xC0C0C0, 0xF0F0F0 },
	{ 0x000000, 0x202020, 0x404040, 0x606060, 0x808080, 0xA0A0A0, 0xC0C0C0, 0xF0F0F0 },
	{ 0x000000, 0xFF0000, 0x00009F, 0x606060, 0x000000, 0xFFFF00, 0x00FF00, 0xFFFFFF },
	{ 0x000000, 0x0000FF, 0x00007F, 0x000000, 0x000000, 0x0000AF, 0xFFFFFF, 0x7F7FFF },
	{ 0x000000, 0xFFFF00, 0x7F7F00, 0x000000, 0x000000, 0xAFAF00, 0xFFFFFF, 0xFFFF7F },
	{ 0x000000, 0x00FF00, 0x007F00, 0x000000, 0x000000, 0x00AF00, 0xFFFFFF, 0x7FFF7F },
	{ 0x000000, 0x202020, 0x404040, 0x606060, 0x808080, 0xA0A0A0, 0xC0C0C0, 0xF0F0F0 },
	{ 0x000000, 0x202020, 0x404040, 0x606060, 0x808080, 0xA0A0A0, 0xC0C0C0, 0xF0F0F0 },
	{ 0x000000, 0x202020, 0x404040, 0x606060, 0x808080, 0xA0A0A0, 0xC0C0C0, 0xF0F0F0 },
	{ 0x000000, 0x202020, 0x404040, 0x606060, 0x808080, 0xA0A0A0, 0xC0C0C0, 0xF0F0F0 },
	{ 0x000000, 0xFFAFAF, 0x0000FF, 0xFFFFFF, 0x000000, 0xFF5050, 0xFFFF00, 0x00FF00 },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	uint8_t maps[MAPS][MAP], ram[RAM], lists[LISTS], shown[LISTS];  // shown: the lists as they were at the last blank
	uint8_t wheel, late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles;
	uint16_t pens[2][SETS][8];              // the second with holes
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct PsgWiring wiring;
static struct ArcStream notes;

// --- The sound ---

static uint8_t switches(unsigned port) {
	return port ? (uint8_t) *hw.port[IN3] : 0xFF;
}

static void psgTicks(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &notes);
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xF000:
		return (uint8_t) *hw.port[IN0];
	case 0xF001: {  // how far the wheel has turned since the last time
		uint8_t const now = (uint8_t) (*hw.port[IN1] - 0x80), moved = (uint8_t) (now - board.wheel);
		board.wheel = now;
		return moved;
	}
	case 0xF002:
		return (uint8_t) *hw.port[IN2];
	case 0xF401:
		return psgRead(&board.psg, &wiring);
	default:
		return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xF400) {
		psgAddress(&board.psg, data);
	} else if (at == 0xF401) {
		psgTicks(arcTicks(&board.clock, arcZ80Now()));
		psgWrite(&board.psg, &wiring, data);
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static unsigned map;  // the one that is being drawn

static struct ArcCell cellOf(unsigned n, unsigned at, bool holes) {
	unsigned const bits = board.maps[n][at * 2] | (unsigned) board.maps[n][at * 2 + 1] << 8;
	return (struct ArcCell) { .tile = bits & 0x3FF, .pens = hw.pens[holes][n * 4 + (bits >> 12 & 3)], .flipX = bits & 0x4000, .flipY = bits & 0x8000 };
}

static struct ArcCell cell(unsigned column, unsigned row) {
	return cellOf(map, column * 32 + row, map != 0);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	map = 0;
	arcMap(&canvas, &hw.tiles, 32, 32, 0xFFu - board.lists[2], (board.lists[0] + TOP) & 0xFFu, false, false, cell);
	for (unsigned i = 0; i < CARS; i++) {
		const uint8_t* const car = board.shown + CAR + CAR_SIZE * i;
		for (unsigned k = 0; !car[3] && k < 5; k++) {
			for (unsigned j = 0; j < 32; j++) {
				struct ArcCell const c = cellOf(CARS_MAP, (i * 5 + k) * 32 + 31 - j, true);
				arcDraw(&canvas, &hw.tiles, c.tile, c.pens, c.flipX, c.flipY, (int) (car[2] + k * 8), (int) ((247u - car[0] - j * 8) & 0xFF) - TOP);
			}
		}
	}
	map = 1;
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
	if (board.lists[LAST_MAP] == 0x0B) {  // (what puts the fourth map up is a guess of MAME's)
		map = 3;
		arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3" };
	uint32_t const plane = 0x2000 * 8;
	struct ArcLayout const layout = { 8, 8, 3, 0x400, 64, { 0, 2 * plane, plane }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !tiles || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = guesses[i >> 3][i & 7];
		hw.pens[0][i >> 3][i & 7] = (uint16_t) i, hw.pens[1][i >> 3][i & 7] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.maps[0], board.maps[0]);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE800, 0xEFFF, board.lists, board.lists);
	wiring = (struct PsgWiring) { .steps = STEPS, .in = switches };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.maps[0], sizeof(board.maps), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.lists, sizeof(board.lists), 0xE800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	arcStreamSet(&notes, SOUND_RATE, SOUND_RATE, 0.3 * 0.5);
	board.wheel = 0x80;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu.irq = 1;
		memcpy(board.shown, board.lists, sizeof(board.shown));
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	psgTicks(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard ssrjBoard = { "Taito's small race board of 1985", load, unload, power, frame, mode };
