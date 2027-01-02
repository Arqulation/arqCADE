/* Copyright (c) Stefan Jokisch
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/dragrace.cpp (BSD-3-Clause). */

// The board of dragrace: a 6800 and one map, of which every four lines of the picture show another place, so that two halves of it can roll at speeds of
// their own.

#include "blank.h"
#include "dragracecircuits.h"
#include "../cpu6801.h"

#include <stdio.h>
#include <string.h>

// Time is in dots of the picture. A frame begins with the blank.
enum { WIDTH = 256, HEIGHT = 240, LINE = 384, LINES = 262, FRAME = LINE * LINES, DOG = 8, SAMPLES = 798, DOTS = 6048000, CYCLE = 6, PLAYERS = 2 };
enum { IN0, IN1, IN2, DIAL1, DIAL2, GEARS1, GEARS2, PORTS };
enum { LATCH_F5, LATCH_A5, LATCH_H5, LATCH_E5, LATCHES };  // eight lines each; the first and the third say how fast the two motors run

static struct {
	struct Arc6801 cpu;
	struct ArcClock clock;
	uint8_t ram[0x80];
	uint8_t map[0x100], places[0x100];
	uint8_t latch[LATCHES];
	uint8_t gear[PLAYERS];
	uint8_t dog, isTested, late;
	uint8_t spare[7];
} board;

static struct {
	uint8_t rom[0x1000];
	const uint8_t *two, *four;               // tiles of two colors, and of four
	const uint32_t* in[PORTS];
	struct ArcStream* sound[2];
} hw;
static struct Arc6801Bus bus;

static int64_t now(void) {                   // of the instruction under way
	return arcTicks(&board.clock, board.cpu.clock);
}
static uint8_t port(unsigned n) {
	return (uint8_t) *hw.in[n];
}

// --- The map of the memory ---

static uint8_t inputRead(unsigned at) {
	uint8_t data = port(IN2);
	for (unsigned n = 0; n < PLAYERS; n++) {
		uint8_t const in = board.gear[n] ? port(IN0 + n) & (uint8_t) ~(1 << board.gear[n]) : port(IN0 + n);
		data |= (uint8_t) ((in >> (at & 7) & 1) << n);
	}
	return data >> (at >> 3) & 1 ? 0xFF : 0x7F;
}

static uint8_t wheelsRead(void) {            // two lines for each, a quarter of a turn apart
	uint8_t data = 0;
	for (unsigned n = 0; n < PLAYERS; n++) {
		unsigned const at = port(DIAL1 + n);
		data |= (uint8_t) (((at + 1) / 2 & 1) << 2 * n | (at / 2 & 1) << (2 * n + 1));
	}
	return data;
}

static uint8_t read(uint16_t at) {
	if (at >= 0x0080 && at < 0x0100) {
		return board.ram[at & 0x7F];
	} else if (at >= 0x0800 && at < 0x0840) {
		return inputRead(at & 0x3F);
	} else if (at == 0x0C00) {
		return wheelsRead();
	} else if (at == 0x0D00) {
		return (uint8_t) (((unsigned) (now() / LINE + HEIGHT) % LINES ^ 0xF0) | 0x0F);
	}
	return 0;
}

static void latchWrite(unsigned which, unsigned line, unsigned on) {
	static const int nodes[LATCHES][8] = {
		{ 0, 0, 0, 0, 0, DRAGRACE_EXPLODE1_EN, DRAGRACE_SCREECH1_EN, 0 },
		{ 0, DRAGRACE_KLEXPL1_EN, 0, DRAGRACE_MOTOR1_EN, DRAGRACE_ATTRACT_EN, DRAGRACE_LOTONE_EN, 0, 0 },
		{ 0, 0, 0, 0, 0, DRAGRACE_EXPLODE2_EN, DRAGRACE_SCREECH2_EN, 0 },
		{ 0, DRAGRACE_KLEXPL2_EN, 0, DRAGRACE_MOTOR2_EN, 0, DRAGRACE_HITONE_EN, 0, 0 },
	};
	int64_t const at = now() > 0 ? now() : 0;
	board.latch[which] = (uint8_t) ((board.latch[which] & ~(1u << line)) | on << line);
	if (nodes[which][line]) {
		arcDiscreteWrite((uint64_t) at, nodes[which][line], on);
	}
	if ((which == LATCH_F5 || which == LATCH_H5) && line < 5) {
		arcDiscreteWrite((uint64_t) at, which == LATCH_F5 ? DRAGRACE_MOTOR1_DATA : DRAGRACE_MOTOR2_DATA, ~board.latch[which] & 0x1F);
	}
}

static void latchClear(unsigned which) {
	for (unsigned line = 0; line < 8; line++) {
		if (board.latch[which] >> line & 1) {
			latchWrite(which, line, 0);
		}
	}
}

static void write(uint16_t at, uint8_t data) {
	if (at >= 0x0080 && at < 0x0100) {
		board.ram[at & 0x7F] = data;
	} else if (at >= 0x0900 && at < 0x0920) {
		latchWrite(at >> 3 & 3, at & 7, data & 1);
	} else if (at >= 0x0920 && at < 0x0940) {
		latchClear(at >> 3 & 3);
	} else if (at >= 0x0A00 && at < 0x0B00) {
		board.map[at & 0xFF] = data;
	} else if (at >= 0x0B00 && at < 0x0C00) {
		board.places[at & 0xFF] = data;
	} else if (at >= 0x0E00 && at < 0x0F00) {
		board.dog = DOG;
	}
}

// --- The picture ---

static void show(void) {
	static const uint32_t twos[4][2] = { { 0xFFFFFF, 0x000000 }, { 0x000000, 0xFFFFFF }, { 0x000000, 0x000000 }, { 0xFFFFFF, 0xFFFFFF } };
	static const uint32_t fours[2][4] = { { 0xFFFFFF, 0xB0B0B0, 0x5F5F5F, 0x000000 }, { 0xFFFFFF, 0x5F5F5F, 0xB0B0B0, 0x000000 } };
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint8_t* const place = board.places + (y & ~3u);
		unsigned const down = (y + 16u * (place[3] & 15) + (place[2] & 15)) & 0xFF;
		unsigned const from = 16u * (place[1] & 15) + (place[0] & 15) - 8;
		uint32_t* const line = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH; ) {
			unsigned const across = (x + from) & 0xFF;
			uint8_t const code = board.map[down / 16 * 16 + across / 16];
			unsigned const at = (down & 15) | (across & 8) << 1;
			unsigned const count = 8 - (across & 7), shown = count < WIDTH - x ? count : WIDTH - x;
			if ((code & 0xA0) == 0x80) {
				unsigned const high = hw.four[(code & 0x1F) * 32u + at], low = hw.four[0x400 + (code & 0x1F) * 32u + at];
				const uint32_t* const colors = fours[code >> 6 & 1];
				for (unsigned i = 0; i < shown; i++) {
					unsigned const bit = 7 - ((across + i) & 7);
					line[x + i] = colors[(high >> bit & 1) << 1 | (low >> bit & 1)];
				}
			} else {
				unsigned const dots = hw.two[((code & 0x1F) | ((code & 0xC0) == 0x40 ? 0x20u : 0)) * 32u + at];
				const uint32_t* const colors = twos[(code & 0xA0) == 0xA0 ? code & 0x40 ? 3 : 2 : code >> 5 & 1];
				for (unsigned i = 0; i < shown; i++) {
					line[x + i] = colors[dots >> (7 - ((across + i) & 7)) & 1];
				}
			}
			x += shown;
		}
	}
}

// --- The board ---

static void reset(void) {
	arc6801Reset(&board.cpu, &bus);
	arcDiscreteReset();
	for (unsigned n = 0; n < LATCHES; n++) {
		latchClear(n);
	}
	board.gear[0] = board.gear[1] = 0;
	board.dog = DOG;
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) DOTS / CYCLE * arcCpuPercent / 100;
	board.clock.base = DOTS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6801Loaded(&board.cpu);
	board.gear[0] = board.gear[0] > 4 ? 0 : board.gear[0], board.gear[1] = board.gear[1] > 4 ? 0 : board.gear[1];
	board.isTested &= 1, board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const two = arcMemory("tiles_2c");
	const struct ArcMemory* const four = arcMemory("tiles_4c");
	if (!rom || rom->size < 0x2000 || !two || two->size < 0x800 || !four || four->size < 0x800) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data + 0x1000, 0x1000);
	hw.two = two->data, hw.four = four->data;
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DIAL1", "DIAL2", "P1", "P2" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6802, bus.bare = true, bus.read = read, bus.write = write;
	for (unsigned page = 0; page < 0x10; page++) {
		bus.pages[0x10 + page] = hw.rom + page * 0x100;
	}
	for (unsigned page = 0xF8; page < 0x100 && rom->size >= 0x10000; page++) {
		bus.pages[page] = rom->data + page * 0x100;
	}
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0x0080 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0x0A00 };
	arcWatched[2] = (struct ArcWork) { board.places, sizeof(board.places), 0x0B00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!arcDiscreteLoad(dragraceCircuit(), DOTS, NULL, problem, size)) {
		unload();
		return false;
	}
	for (unsigned n = 0; n < 2; n++) {
		hw.sound[n] = arcDiscreteOutput(n, arcOutput.soundRate, 1.0);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arc6801Power(&board.cpu, &bus);
	arcDiscretePower();
	reset();
	board.late = arcMameLike;
}

static void gearsSeen(void) {
	for (unsigned n = 0; n < PLAYERS; n++) {
		switch (port(GEARS1 + n)) {
		case 0x01: board.gear[n] = 1; break;
		case 0x02: board.gear[n] = 2; break;
		case 0x04: board.gear[n] = 3; break;
		case 0x08: board.gear[n] = 4; break;
		case 0x10: board.gear[n] = 0; break;
		default: break;
		}
	}
	bool const isTested = !(port(IN0) & 0x20);
	board.dog = isTested != board.isTested ? DOG : board.dog;
	board.isTested = isTested;
}

static void runTo(int64_t ticks) {
	arc6801Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) ticks));
}

static void frame(void) {
	static const uint8_t lines[4] = { 0, LINES - HEIGHT + 64, LINES - HEIGHT + 128, LINES - HEIGHT + 192 };  // of the interrupts: 240, 64, 128 and 192
	if (!board.late && board.dog && !board.isTested && !--board.dog) {
		reset();
	}
	gearsSeen();
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	for (unsigned i = board.late; i < 4; i++) {
		runTo((int64_t) lines[i] * LINE);
		arc6801Line(&board.cpu, true);
		runTo((int64_t) (lines[i] + 3) * LINE);
		arc6801Line(&board.cpu, false);
	}
	arc6801Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, DOTS));
	if (!arcPictureSkipped) {
		show();
	}

	static int32_t sums[2 * SAMPLES], both[2 * SAMPLES];
	arcDiscreteFrame(FRAME);
	for (unsigned n = 0; n < 2; n++) {
		memset(both, 0, sizeof(both));
		arcStreamMix(hw.sound[n], both, SAMPLES);
		for (unsigned i = n; i < 2 * SAMPLES; i += 2) {
			sums[i] = both[i];
		}
	}
	arcSoundFinish(sums, SAMPLES);

	arc6801Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard dragraceBoard = { "Atari's board with two roads", load, unload, power, frame, mode };
