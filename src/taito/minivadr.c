/* Copyright (c) Takahiro Nogi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/minivadr.cpp (BSD-3-Clause). */

// The little board that Taito put into its cabinets of 1990 so that they could be sold with something to test them by: a Z80, one RAM that is
// both its work RAM and the picture, a bit a dot, and no sound at all.

#include "minivadr.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 4000000, BASE_HERTZ = CPU_HERTZ * 3, TICKS_FRAME = BASE_HERTZ / 60,  // (60 frames a second is MAME's guess)
	SOUND_RATE = 48000, WIDTH = 256, TOP = 16, HEIGHT = 224, LINE = WIDTH / 8, RAM = 0x2000,
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t ram[RAM];
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* inputs;
} hw;
static struct ArcZ80Bus bus;

static uint8_t readOther(uint16_t at) {
	return at == 0xE008 ? (uint8_t) *hw.inputs : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static void show(void) {
	static const uint32_t colors[2] = { 0x000000, 0xFFFFFF };
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		dots[i] = board.ram[TOP * LINE + i / 8] >> (~i & 7) & 1;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ;
	clocksSet();
	board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory* const program = arcMemory("maincpu");
	if (!program || program->size < 0x2000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.inputs = arcPort("INPUTS");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = writeOther, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x1FFF, program->data, NULL);
	arcZ80Map(&bus, 0xA000, 0xBFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xA000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SOUND_RATE / 60];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	memset(sums, 0, sizeof(sums));
	arcSoundFinish(sums, SOUND_RATE / 60);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard minivadrBoard = { "Taito's test board of 1990", load, unload, power, frame, mode };
