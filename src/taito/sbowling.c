/* Copyright (c) Jarek Burczynski, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's taito/sbowling.cpp (GPL-2.0-or-later). */

// Taito's bowling board of 1982, the last of theirs with an 8080: two planes of dots, a shifter that helps to draw them, and behind them one of
// four maps that a ROM holds. A PROM makes a color of a map's dot, the two planes' and five bits of a latch, and thereby says which is in front.

#include "sbowling.h"
#include "../cpu8080.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 19968000, CPU_HERTZ = BASE_HERTZ / 10, LINES = 262,
	TICKS_FRAME = 320 * 4 * LINES, TICKS_GUESS = BASE_HERTZ / 60,  // (the first as on their other boards with this crystal and an 8080, the second MAME's)
	STEP_HERTZ = BASE_HERTZ / 16 / PSG_CLOCKS, STEPS = 4, SOUND_RATE = STEP_HERTZ / STEPS,
	LEFT = 8, TOP = 32, WIDTH = 240, HEIGHT = 224, LINE = 32, PLANE = 0x2000, RAM = 0x400, MAPS = 0x1000, COLORS = 0x400,
	BLANK = 256, MIDDLE = 128,               // the lines with an interrupt
	RST_BLANK = 0xCF, RST_MIDDLE = 0xD7,
};
enum Port { IN0, IN1, TRACK_X, TRACK_Y, SWITCHES_1, SWITCHES_2, PORTS };
enum System { TRACK_DOWN = 0x02, TURN = 0x08 };

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	uint8_t ram[RAM], dots[2 * PLANE];
	uint8_t system, look;                    // look: which map, and the PROM's other five address lines
	uint8_t shift, shifted[2];
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* maps;
	struct ArcTiles tiles;
	uint32_t ticks;
	uint16_t pens[8];
	uint32_t colors[COLORS];
} hw;
static struct Arc8080Bus bus;
static struct PsgWiring wiring;
static struct ArcStream notes;

static void psgTicks(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &notes);
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	return at == 0xF801 ? psgRead(&board.psg, &wiring) : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xF800) {
		psgAddress(&board.psg, data);
	} else if (at == 0xF801) {
		psgTicks(arcTicks(&board.clock, board.cpu.clock));
		psgWrite(&board.psg, &wiring, data);
	}
}

static uint8_t in(uint8_t port) {
	switch (port) {
	case 0: return (uint8_t) *hw.port[IN0];
	case 1: return (uint8_t) *hw.port[board.system & TRACK_DOWN ? TRACK_Y : TRACK_X];
	case 2: return (uint8_t) ((board.shifted[1] << 8 | board.shifted[0]) << (board.shift & 7) >> 8);
	case 3: return (uint8_t) *hw.port[IN1];
	case 4: return (uint8_t) *hw.port[SWITCHES_1];
	case 5: return (uint8_t) *hw.port[SWITCHES_2];
	default: return 0;
	}
}

static void out(uint8_t port, uint8_t data) {
	switch (port) {
	case 1:
		board.shifted[0] = board.shifted[1], board.shifted[1] = data;
		break;
	case 2:
		board.shift = data;
		break;
	case 4:
		board.system = data;
		break;
	case 5:
		board.look = data;
		break;
	default:  // (0: the watchdog, whose time isn't known)
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	return (struct ArcCell) { hw.maps[(~board.look >> 4 & 3) * 0x400 + row * 32 + column], hw.pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.system & TURN;
	unsigned const lines = (board.look & 7u) << 7 | (board.look & 0xC0u) >> 3;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, LEFT, TOP, turned, turned, cell);
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const across = turned ? 255 - (x + LEFT) : x + LEFT, down = turned ? 255 - (y + TOP) : y + TOP;
			const uint8_t* const at = board.dots + down * LINE + across / 8;
			unsigned const planes = (at[0] >> (across & 7) & 1) | (at[PLANE] >> (across & 7) & 1) << 1;
			uint16_t* const dot = &dots[y * WIDTH + x];
			*dot = (uint16_t) (*dot | planes << 5 | lines);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc8080Loaded(&board.cpu);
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

// Its resistors of 470, 270 and 100 ohms and the PROMs' own, whose outputs only pull down
static void colorsLoad(const uint8_t* proms) {
	static const uint8_t levels[8] = { 0, 14, 27, 47, 102, 143, 182, 255 }, blues[4] = { 14, 47, 143, 255 };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = proms[i], high = proms[COLORS + i];
		hw.colors[i] = (uint32_t) levels[high >> 1 & 7] << 16 | (uint32_t) levels[(low >> 2 & 3) | (high & 1) << 2] << 8 | blues[low & 3];
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "TRACKX", "TRACKY", "DSW0", "DSW1" };
	struct ArcLayout const layout = { 8, 8, 3, 0x100, 64, { 0, 0x800 * 8, 0x1000 * 8 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx1"), *const maps = arcMemory("user1"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x3000 || !maps || maps->size < MAPS || !proms || proms->size < 2 * COLORS || !tiles || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 8; i++) {
		hw.pens[i] = (uint16_t) i;
	}
	hw.maps = maps->data, hw.ticks = arcMameLike ? TICKS_GUESS : TICKS_FRAME;
	colorsLoad(proms->data);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arc8080Map(&bus, 0x0000, 0x2FFF, program->data, NULL);
	arc8080Map(&bus, 0x8000, 0xBFFF, board.dots, board.dots);
	arc8080Map(&bus, 0xFC00, 0xFFFF, board.ram, board.ram);
	wiring = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.ticks;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xFC00 };
	arcWatched[1] = (struct ArcWork) { board.dots, sizeof(board.dots), 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8080Power(&board.cpu);
	psgPower(&board.psg);
	arcStreamSet(&notes, SOUND_RATE, SOUND_RATE, 0.33 * 0.5);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void interrupt(uint8_t vector) {
	board.cpu.irq = 1, board.cpu.vector = vector;
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		interrupt(RST_BLANK);
	}
	board.late = 0;
	arc8080Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) hw.ticks * (LINES - BLANK + MIDDLE) / LINES));
	interrupt(RST_MIDDLE);
	arc8080Run(&board.cpu, &bus, arcCycles(&board.clock, hw.ticks));
	psgTicks(hw.ticks);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arc8080Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, hw.ticks));
}

static void mode(void) {
}

const struct ArcBoard sbowlingBoard = { "Taito's bowling board of 1982", load, unload, power, frame, mode };
