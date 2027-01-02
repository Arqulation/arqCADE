/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/efg8080.cpp (BSD-3-Clause). */

// An Italian board of 1979 with an 8080 and characters from ROMs, in white or (with two more ROMs on a small board of their own) in eight colors. What makes
// its sounds isn't known, so it is silent.

#include "efg8080.h"

#include "../cpu8080.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 2000000, RATE = 48000, SAMPLES = RATE / FRAMES,
	WIDE = 256, HIGH = 224, VIDEO = 0x400, WORK = 0x400, PROGRAM = 0x4000, CHARACTERS = 0x100,
};
enum Port { IN0, IN1, DSW, PORTS };

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock;
	uint8_t video[VIDEO], ram[WORK];
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* dots;
	unsigned plane;                      // from one of the three ROMs to the next, or 0 for one in white
} hw;
static struct Arc8080Bus bus;

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t in(uint8_t port) {
	return port == 1 ? (uint8_t) *hw.port[IN0] : port == 2 && hw.plane ? (uint8_t) *hw.port[IN1] : port == 4 ? (uint8_t) *hw.port[DSW] : 0;
}

static void out(uint8_t port, uint8_t data) {  // (the sounds', and some that aren't known)
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

static void show(void) {
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < HIGH; y++) {
		for (unsigned column = 0; column < WIDE / 8; column++) {
			const uint8_t* const dots = hw.dots + board.video[y / 8 * (WIDE / 8) + column] * 8 + (y & 7);
			unsigned const red = dots[0], green = dots[hw.plane], blue = dots[2 * hw.plane];
			for (unsigned bit = 8; bit--;) {
				*to++ = (red >> bit & 1 ? 0xFF0000 : 0) | (green >> bit & 1 ? 0x00FF00 : 0) | (blue >> bit & 1 ? 0x0000FF : 0);
			}
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc8080Loaded(&board.cpu);
	board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const dots = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < PROGRAM || !dots || dots->size < CHARACTERS * 8) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.dots = dots->data, hw.plane = dots->size >= 3 * CHARACTERS * 8 ? CHARACTERS * 8 : 0;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.acknowledge = taken;
	arc8080Map(&bus, 0x0000, PROGRAM - 1, program->data, NULL);
	arc8080Map(&bus, PROGRAM, 2 * PROGRAM - 1, program->data, NULL);
	arc8080Map(&bus, 0xE000, 0xE000 + VIDEO - 1, board.video, board.video);
	if (hw.plane) {
		arc8080Map(&bus, 0xFC00, 0xFFFF, board.ram, board.ram);
	} else {
		arc8080Map(&bus, 0xFF00, 0xFFFF, board.ram + 0x300, board.ram + 0x300);
	}

	arcOutput.width = WIDE, arcOutput.height = HIGH;
	arcOutput.frameRate = FRAMES, arcOutput.soundRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram + 0x300, 0x100, 0xFF00 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8080Power(&board.cpu);
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t silence[2 * SAMPLES];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arc8080Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcSoundFinish(silence, SAMPLES);
	arc8080Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard efg8080Board = { "EFG Sanremo's board with an 8080", load, unload, power, frame, mode };
