/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/mastboyo.cpp (BSD-3-Clause). */

// Gaelco's first own board, of 1987, for a quiz: a Z80, a map of 32 by 32 tiles, up to 512 KiB of questions, and an AY-3-8910.

#include "mastboyo.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	CLOCKS_CPU = 6, CLOCKS_STEP = 32, STEPS_SAMPLE = 8,    // of the 20 MHz: to a cycle of the Z80 and to a step of the PSG, whose clock is a quarter of it
	CLOCK_HERTZ = 20000000, FRAMES = 60,
	WIDTH = 256, TOP = 16, HEIGHT = 224, COLORS = 256,
	RAM = 0x800, MAP = 0x400, BANK = 0x8000, BANKS = 16,
	IRQ_MILLIHERTZ = 256244,                               // (measured on a board)
};
enum { IN0, DSW, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock, irqClock;
	struct Psg psg;
	int64_t asks;                                          // the next of its regular interrupts
	uint8_t codes[MAP], looks[MAP];
	uint8_t bank;
	uint8_t spare[7];
} board;
static uint8_t kept[RAM];
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* questions;
	uint32_t colors[COLORS];
	struct ArcTiles tiles;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes;

static uint8_t chipIn(unsigned port) {
	return (uint8_t) *hw.port[port ? IN0 : DSW];
}

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE, .in = chipIn };

static void soundTo(int64_t cycle) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, arcTicks(&board.clock, cycle)), &notes);
}

// --- The Z80's bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xFFFF, hw.questions + board.bank * BANK, NULL);
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x6000) {
		board.bank = data & (BANKS - 1);
		bankSet();
	}
}

static uint8_t in(uint16_t port) {
	if (port & 0xFF) {
		return 0;
	}
	soundTo(arcZ80Now());
	return psgRead(&board.psg, &wiring);
}

static void out(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0) {
		psgAddress(&board.psg, data);
	} else if ((port & 0xFF) == 1) {
		soundTo(arcZ80Now());
		psgWrite(&board.psg, &wiring, data);
	}
}

static void eventNext(void) {
	board.cpu.event = arcCycleFrom(&board.clock, (int64_t) arcTicks(&board.irqClock, board.asks));
}

static void event(int64_t now) {
	(void) now;
	board.cpu.irq = 1;
	board.asks++;
	eventNext();
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	unsigned const at = row * 32 + column;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) ((board.looks[at] & 15) << 4 | i);
	}
	return (struct ArcCell) { board.codes[at], pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

enum { TICKS_SECOND = 3 * CLOCK_HERTZ };

static void clocksSet(void) {
	arcClockRate(&board.clock, 1, TICKS_SECOND / CLOCK_HERTZ * CLOCKS_CPU);
	arcClockRate(&board.stepClock, CLOCK_HERTZ / CLOCKS_STEP, TICKS_SECOND);
	arcClockRate(&board.irqClock, IRQ_MILLIHERTZ, TICKS_SECOND * 1000ull);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.bank &= BANKS - 1;
	board.asks = board.asks < 0 || board.asks > 1 ? 0 : board.asks;
	bankSet();
	eventNext();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "DSW" };
	static struct ArcLayout const layout = { 8, 8, 4, 0, 256, { 0, 1, 2, 3 }, { 24, 28, 0, 4, 8, 12, 16, 20 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const questions = arcMemory("questions"), *const proms = arcMemory("palette");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !questions || questions->size < BANKS * BANK || !proms || proms->size < 2 * COLORS
			|| !arcTilesLoad(&hw.tiles, arcMemory("gfx1"), &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = proms->data[i], high = proms->data[COLORS + i], green = low & 7, red = (low >> 3 & 1) | (high & 3) << 1, blue = high >> 2 & 3;
		hw.colors[i] = (red << 5 | red << 2 | red >> 1) << 16 | (green << 5 | green << 2 | green >> 1) << 8 | blue * 0x55;
	}
	hw.questions = questions->data;
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.event = event, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x4000, 0x47FF, kept, kept);
	arcZ80Map(&bus, 0x5000, 0x53FF, board.codes, board.codes);
	arcZ80Map(&bus, 0x5400, 0x57FF, board.looks, board.looks);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) CLOCK_HERTZ / CLOCKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { kept, RAM, 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.codes, MAP, 0x5000 };
	arcWatched[2] = (struct ArcWork) { board.looks, MAP, 0x5400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	board.bank = 1, board.asks = 1;
	bankSet();
	eventNext();
}

// From one blank's start to the next (which the program isn't told of)
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint64_t const ticks = TICKS_SECOND / FRAMES;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	show();
	int64_t const steps = arcCycles(&board.stepClock, ticks);
	psgTo(&board.psg, &wiring, steps, &notes);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, ticks));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, ticks));
	board.asks -= arcClockFrame(&board.irqClock, ticks);
	eventNext();
}

static void mode(void) {
}

const struct ArcBoard mastboyoBoard = { "Gaelco's quiz board of 1987", load, unload, power, frame, mode };
