/* Copyright (c) Takahiro Nogi, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/dotrikun.cpp (BSD-3-Clause). */

// Sega's board of 1990 to try cabinets with: a Z80, 2 KiB of RAM and some logic that makes a picture of 128 by 96 dots, each two lines high, out of most
// of it. The program changes the two colors as the beam goes, and the picture's fetches hold it up. There is no sound.

#include "dotrikun.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 4000000, LINE = 256, LINES = 256, TICKS_FRAME = LINES * LINE, WIDTH = 128, HEIGHT = 192, DOTS = WIDTH * HEIGHT,
	SHOWN_CYCLES = 96,                     // that it gets of the 128 while a line is shown: two are lost to each fetch
	IRQ_DOT = 192, IRQ_TICKS = 128,        // where in the last line the interrupt comes, and for how long
	RAM = 0x800, SCREEN = 0x600, MIX_HERTZ = 48000, MEMORY = 3, PORT = 4,
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock mixClock;
	uint8_t ram[RAM];
	uint8_t colors, latch;                 // the dots' color in the lowest three bits, what is behind in the next; the eight dots on their way
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* inputs;
	uint16_t dots[DOTS];
	unsigned drawn;
	int64_t cycles, length, given;         // the stretch that it runs in: from which cycle, how many ticks it is long, and how many cycles it has for them
	unsigned ticks;
} hw;
static struct ArcZ80Bus bus;

// The beam has been where it has been. (The Z80 may end its last instruction behind the picture's end.)
static void drawTo(unsigned until) {
	for (until = until < DOTS ? until : DOTS; hw.drawn < until; hw.drawn++) {
		unsigned const x = hw.drawn % WIDTH, y = hw.drawn / WIDTH;
		if (!(x & 7)) {
			board.latch = board.ram[y >> 1 << 4 | x >> 3];
		}
		hw.dots[hw.drawn] = board.latch >> (~x & 7) & 1 ? board.colors & 7 : board.colors >> 3;
	}
}

static void drawNow(int64_t into) {
	int64_t const past = arcZ80Now() - (arcMameLike ? into : 0) - hw.cycles;
	int64_t const ticks = hw.ticks + (past > 0 ? past * hw.length / hw.given : 0) - (LINES - HEIGHT) * LINE;
	if (ticks > 0) {
		unsigned const across = (unsigned) (ticks % LINE);
		drawTo((unsigned) (ticks / LINE) * WIDTH + (across < WIDTH ? across : WIDTH));
	}
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8000 + SCREEN) {
		drawNow(MEMORY);
		board.ram[at & (RAM - 1)] = data;
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return (uint8_t) *hw.inputs;
}

static void out(uint16_t port, uint8_t data) {
	(void) port;
	drawNow(PORT);
	board.colors = data & 0x3F;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.mixClock.hertz = MIX_HERTZ, board.mixClock.base = BASE_HERTZ, board.mixClock.rest %= BASE_HERTZ;
	board.colors &= 0x3F;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.inputs = arcPort("INPUTS");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x8000 + SCREEN - 1, board.ram, NULL);
	arcZ80Map(&bus, 0x8000 + SCREEN, 0x87FF, board.ram + SCREEN, board.ram + SCREEN);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 1;                  // (it leaves a wide border)
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram + SCREEN, RAM - SCREEN, 0x8000 + SCREEN };
	arcWatched[1] = (struct ArcWork) { board.ram, SCREEN, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcClockSet(&board.mixClock, MIX_HERTZ, BASE_HERTZ);
}

// It runs for some ticks, in which it gets this many cycles.
static void run(unsigned ticks, unsigned cycles) {
	hw.length = ticks, hw.given = cycles * arcCpuPercent / 100;
	arcZ80Run(&board.cpu, &bus, hw.cycles + hw.given);
	hw.cycles += hw.given, hw.ticks += ticks;
}

// From one blank's start to the next
static void frame(void) {
	static const uint32_t colors[8] = { 0, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF };
	static const int32_t silence[2 * ARC_SOUND_MAX];
	struct ArcCanvas canvas = { .dots = hw.dots, .width = WIDTH, .height = HEIGHT };
	hw.drawn = 0, hw.cycles = 0, hw.ticks = 0;
	run(IRQ_TICKS - (LINE - IRQ_DOT), IRQ_TICKS - (LINE - IRQ_DOT));
	board.cpu.irq = 0;
	run((LINES - HEIGHT) * LINE - hw.ticks, (LINES - HEIGHT) * LINE - hw.ticks);
	for (unsigned y = 0; y < HEIGHT; y++) {
		run(WIDTH, SHOWN_CYCLES);
		if (y < HEIGHT - 1) {
			run(LINE - WIDTH, LINE - WIDTH);
		}
	}
	run(IRQ_DOT - WIDTH, IRQ_DOT - WIDTH);
	board.cpu.irq = 1;
	run(LINE - IRQ_DOT, LINE - IRQ_DOT);
	drawTo(DOTS);
	arcCanvasShow(&canvas, 0, 0, colors);
	arcSoundFinish(silence, (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, hw.cycles);
}

static void mode(void) {
}

const struct ArcBoard dotrikunBoard = { "Sega's board to try cabinets with", load, unload, power, frame, mode };
