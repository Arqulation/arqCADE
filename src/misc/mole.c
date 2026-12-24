/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's yachiyo/mole.cpp (BSD-3-Clause). */

// Yachiyo's board of 1982, with nine large buttons for each player: a 6502, one map of characters in 8 colors, and a PSG. A chip in the program's space
// guards it.

#include "mole.h"
#include "../cpu6502.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 100000, TICKS_CYCLE = 3, TICKS_STEP = 24, STEPS_SAMPLE = 5,  // a tick is a sixth of a microsecond
	WIDTH = 320, HEIGHT = 200, COLUMNS = 40, ROWS = 25, RAM = 0x400, MAP = 0x400, PROGRAM = 0x3000,
};
enum Port { DSW, INPUTS0, INPUTS1, INPUTS2, PORTS };

static struct {
	struct Arc6502 cpu;
	struct Psg psg;
	struct ArcClock clock, stepClock;
	uint8_t ram[RAM];
	uint16_t map[MAP];
	uint8_t bank;                                      // of the characters that are written next
	uint8_t turned, late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles;
} hw;
static struct Arc6502Bus bus;
static struct ArcStream notes;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };

// What the guard answers is known for the places that the game can't do without.
static uint8_t guard(uint8_t at) {
	switch (at) {
	case 0x08: return 0xB0;                            // where moles come up
	case 0x26: return board.cpu.cpu.pc == 0x53D7 ? 0x06 : 0xC6;  // (the round for a bonus; a game's start)
	case 0x86: return 0x91;                            // its end
	case 0xAE: return 0x32;                            // coins
	default: return 0;
	}
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0x8D00: return (uint8_t) *hw.port[DSW];
	case 0x8D40: return (uint8_t) *hw.port[INPUTS0];
	case 0x8D80: return (uint8_t) *hw.port[INPUTS1];
	case 0x8DC0: return (uint8_t) *hw.port[INPUTS2];
	default: return at >> 8 == 0x08 ? guard((uint8_t) at) : 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8000 + MAP) {
		board.map[at & (MAP - 1)] = (uint16_t) (data | board.bank << 8);
	} else if (at == 0x8400) {
		board.bank = data;
	} else if (at == 0x8C00 || at == 0x8C01) {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, arcTicks(&board.clock, board.cpu.clock)), &notes);
		if (at & 1) {
			psgAddress(&board.psg, data);
		} else {
			psgWrite(&board.psg, &wiring, data);
		}
	} else if (at == 0x8D00) {
		board.cpu.cpu.irq = 0;
	} else if (at == 0x8DC0) {
		board.turned = data & 1;
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t const pens[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
	return (struct ArcCell) { board.map[row * COLUMNS + column] & 0x3FF, pens, false, false };
}

static void show(void) {
	static uint32_t const colors[8] = { 0x000000, 0xFF0000, 0x0000FF, 0xFF00FF, 0x00FF00, 0xFFFF00, 0x00FFFF, 0xFFFFFF };
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = arcMameLike && board.turned;   // (for the player across the table)
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, COLUMNS, ROWS, 0, 0, turned, turned, cell);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.stepClock.rest };
	arc6502Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.clock.rest = rests[0] % TICKS_CYCLE, board.stepClock.rest = rests[1] % TICKS_STEP;
	board.turned &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "IN0", "IN1", "IN2" };
	static struct ArcLayout const layout = { 8, 8, 3, 0x400, 64, { 0x20000, 0x10000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x5000 + PROGRAM || !tiles || tiles->size < 0x6000 || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6502Map(&bus, 0x0000, 0x03FF, board.ram, board.ram);
	arc6502Map(&bus, 0x5000, 0x7FFF, program->data + 0x5000, NULL);
	arc6502Map(&bus, 0xD000, 0xFFFF, program->data + 0x5000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60;
	arcOutput.soundRate = 60.0 * TICKS_FRAME / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arc6502Power(&board.cpu, &bus);
	psgPower(&board.psg);
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.cpu.irq |= !board.late;
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, TICKS_FRAME);
	arc6502Run(&board.cpu, &bus, cycles);
	show();
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, TICKS_FRAME), &notes);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
	arc6502Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard moleBoard = { "Yachiyo's board of 1982", load, unload, power, frame, mode };
