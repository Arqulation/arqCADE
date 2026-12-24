/* Copyright (c) Nicola Salmoria, Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/crbaloon.cpp, taito/crbaloon_a.cpp and taito/crbaloon_v.cpp (BSD-3-Clause). */

// Taito's balloon board of 1980: a Z80, characters of one color, and one object, for which the board itself finds out where it touches them; and no
// sound chip but an SN76477, for bursts and breaths, a counter that plays the music, and two 555s that laugh.

#include "crbaloon.h"
#include "../analog.h"
#include "../sn76477.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 9987000, LINE_TICKS = 640, LINES = 262, TICKS_FRAME = LINES * LINE_TICKS, CPU_HERTZ = BASE_HERTZ / 4,
	STEP_HERTZ = SN76477_HERTZ, STEPS = SN76477_STEPS, SOUND_RATE = STEP_HERTZ / STEPS, NOTE_DIVIDER = 128,  // of the crystal, for the music's counter
	WIDTH = 256, HEIGHT = 224, RAM = 0x400, SETS = 16, PENS = 32, LARGE = 32, PATIENCE = 256,                // blanks without a sign of the program
};
enum Port { DSW0, IN0, DSW1, IN1, STARTS, PORTS };
enum Noise { ASKS = 1, SOUND_ON = 2, MUSIC = 4, BURST = 8, BREATH = 0x10, APPEARS = 0x20, LAUGHS = 0x40 };  // port 6

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Sn76477 bursts;
	struct Arc555 slow, laugh;              // the slow one bends the other's pitch
	int32_t slowCap, laughCap, musicCap, mixCap;
	uint32_t noteRest;
	int64_t at, sum;                        // how far the board's own noises have got
	uint8_t ram[RAM], text[RAM], colors[RAM];
	uint8_t object, objectX, objectY, look; // look: bit 0 turns the picture, bit 1 lets the coins and starts through
	uint8_t noises, pitch, count, note, have, late;
	uint16_t touched, quiet;                // where the object touches something, or NOWHERE; blanks since the program last said that it runs
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles characters;
	const uint8_t* objects;
	uint16_t pens[SETS][2];
	uint32_t colors[PENS];
	struct Sn76477Rates bursts[2];          // the second while it breathes
	struct Arc555Parts slow, laugh;
	int32_t slowPart, laughPart, musicPart, mixPart, control;
	int32_t notes[8];
} hw;
enum { NOWHERE = 0xFFFF };
static struct ArcZ80Bus bus;
static struct ArcStream burst, others;

// --- The sound ---

static void noisesTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.stepClock, ticks);
	sn76477To(&board.bursts, &hw.bursts[board.noises & BREATH ? 1 : 0], until, &burst);
	for (; board.at < until; board.at++) {
		// Two chained counters: the first counts up from the pitch and starts the second's next step, which three resistors make a voltage of.
		board.noteRest += BASE_HERTZ / NOTE_DIVIDER;
		if (board.noteRest >= STEP_HERTZ) {
			board.noteRest -= STEP_HERTZ;
			if (board.pitch != 0xFF && !++board.count) {
				board.count = board.pitch, board.note = (board.note + 1) & 7;
			}
		}
		int32_t const music = arcThrough(&board.musicCap, board.noises & MUSIC ? hw.notes[board.note] : 0, 0, hw.musicPart);
		int32_t const bend = arcThrough(&board.slowCap, arc555Step(&board.slow, &hw.slow, hw.slow.supply / 3 * 2) ? ARC_VOLTS(3.8) : 0, hw.control, hw.slowPart);
		int32_t laugh = 0;
		if (!(board.noises & LAUGHS)) {
			board.laugh.cap = 0, board.laugh.high = 1;
		} else if (bend < ARC_VOLT / 4 ? board.laugh.high : arc555Step(&board.laugh, &hw.laugh, bend)) {
			laugh = ARC_VOLTS(3.8) / 4;     // (as its trimmer comes)
		}
		laugh = arcThrough(&board.laughCap, laugh, 0, hw.laughPart);
		board.sum += arcThrough(&board.mixCap, music + laugh, 0, hw.mixPart);
		if (++board.have == STEPS) {
			int32_t const level = (int32_t) (board.sum * (65000 / 12) / (STEPS * (int64_t) ARC_VOLT));
			arcStreamAdd(&others, level, level);
			board.sum = 0, board.have = 0;
		}
	}
}

// --- The bus ---

static uint8_t in(uint16_t port) {
	uint8_t bits;
	switch (port & 3) {
	case 0: return (uint8_t) *hw.port[DSW0];
	case 1: return (uint8_t) *hw.port[IN0];
	case 3: return (uint8_t) ((*hw.port[IN1] & 0x0F) | (board.look & 2 ? (*hw.port[STARTS] & 15) << 4 : 0));
	default: break;
	}
	// Taito's PC3259, whose four registers are the place of a touch and whether there was one
	unsigned const place = board.noises & ASKS ? board.touched : NOWHERE, n = port >> 2 & 3;
	if (place == NOWHERE) {
		bits = n == 3 ? 7 : 0;
	} else {
		bits = n == 3 ? 8 : place >> 4 * n & 15;
	}
	return (uint8_t) ((*hw.port[DSW1] & 0xF0) | bits);
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 15) {
	case 1:
		board.quiet = 0;
		break;
	case 2:
		board.object = data;
		break;
	case 3:
		board.objectX = data;
		break;
	case 4:
		board.objectY = data;
		break;
	case 5:
		noisesTo(arcTicks(&board.clock, arcZ80Now()));
		board.pitch = data;
		break;
	case 6:
		noisesTo(arcTicks(&board.clock, arcZ80Now()));
		sn76477Off(&board.bursts, data & BURST);
		board.bursts.mixer = data & APPEARS ? 6 : 4;  // (its two oscillators, or the slow one and the noise)
		board.noises = data;
		board.cpu.irq = board.cpu.irq && data & ASKS;
		break;
	case 8:
		board.look = data & 3;
		break;
	default:
		break;
	}
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {  // the last one is at the top left
	unsigned const i = (31 - row) * 32 + 31 - column;
	return (struct ArcCell) { .tile = board.text[i], .pens = hw.pens[board.colors[i] & (SETS - 1)] };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.look & 1;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.characters, 32, 32, 0, 0, turned, turned, character);
	const uint8_t* const from = hw.objects + (board.object & 15u) * (LARGE * LARGE / 8);
	uint8_t y = (uint8_t) (board.objectY - 32 + turned);
	board.touched = NOWHERE;
	for (int row = LARGE - 1; row >= 0; row--, y++) {
		uint8_t x = (uint8_t) (board.objectX + turned);
		for (int column = LARGE - 1; column >= 0 && y < HEIGHT; column--, x++) {
			if (from[(column >> 3) << 5 | row] >> (column & 7) & 1) {
				uint16_t* const dot = dots + y * WIDTH + x;
				if (*dot & 1) {
					board.touched = (uint16_t) ((((y ^ 0xFFu) >> 3) << 5 | (x ^ 0xFFu) >> 3) + 1);
				}
				*dot = (uint16_t) (board.object >> 4 << 1 | 1);
			}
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
	arcZ80Loaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	sn76477Loaded(&board.bursts);
	arc555Loaded(&board.slow);
	arc555Loaded(&board.laugh);
	arcStreamLoaded(&burst);
	arcStreamLoaded(&others);
	board.noteRest %= STEP_HERTZ, board.note &= 7, board.have %= STEPS, board.look &= 3, board.late &= 1;
}

static void partsSet(void) {
	struct Sn76477Parts parts = { .noise = 47e3, .filter = 330e3, .filterCap = 470e-12, .decay = 220e3, .envelopeCap = 1e-6, .attack = 4700, .amplitude = 1e6,
		.feedback = 200e3, .vcoVolts = 5, .vcoCap = 470e-12, .vco = 330e3, .pitchVolts = 5, .slfCap = 420e-12, .slf = 20e3, .oneShotCap = 1e-6, .oneShot = 47e3 };
	sn76477Rates(&hw.bursts[0], &parts);
	parts.slf = 10e3;
	sn76477Rates(&hw.bursts[1], &parts);
	arc555Set(&hw.slow, 10e3, 100e3, 1e-6, 5, STEP_HERTZ);
	arc555Set(&hw.laugh, 1e3, 22e3, 0.1e-6, 5, STEP_HERTZ);
	double const down = 1 / (1 / 10e3 + 1 / 100e3);  // at the 555's pin 5: 5 kilohms to the supply, and 10 within and 100 outside to ground
	hw.control = ARC_VOLTS(5 * down / (5e3 + down));
	hw.slowPart = arcRcPart(1 / (1 / 5e3 + 1 / down), 10e-6, STEP_HERTZ), hw.laughPart = arcRcPart(20e3, 1e-6, STEP_HERTZ);
	hw.musicPart = arcRcPart(50e3, 1e-6, STEP_HERTZ), hw.mixPart = arcRcPart(100e3, 1e-6, STEP_HERTZ);
	double const all = 1 / (2 / 470e3 + 1 / 120e3);
	for (unsigned i = 0; i < 8; i++) {               // (halved, as the trimmer comes)
		hw.notes[i] = ARC_VOLTS(0.5 * all * (5 / 470e3 + (i >> 1 & 1) * 3.4 / 470e3 + (i >> 2) * 3.4 / 120e3));
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW0", "IN0", "DSW1", "IN1", "PC3092" };
	struct ArcLayout const small = { 8, 8, 1, 0x100, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 56, 48, 40, 32, 24, 16, 8, 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const characters = arcMemory("gfx1"), *const objects = arcMemory("gfx2");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !characters || !objects || objects->size < 0x800 || !arcTilesLoad(&hw.characters, characters, &small)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.objects = objects->data;
	for (unsigned i = 0; i < PENS; i++) {  // a color's bits are red, green, blue and half as bright, each when it is 0
		unsigned const pen = i & 1 ? i >> 1 : 15, level = pen & 8 ? 0x55 : 0xFF;
		hw.colors[i] = (pen & 1 ? 0 : level) << 16 | (pen & 2 ? 0 : level) << 8 | (pen & 4 ? 0 : level);
		hw.pens[i >> 1][i & 1] = (uint16_t) i;
	}
	partsSet();

	memset(&bus, 0, sizeof(bus));
	bus.in = in, bus.out = out;
	for (unsigned from = 0; from < 0x10000; from += 0x8000) {
		arcZ80Map(&bus, (uint16_t) from, (uint16_t) (from + 0x3FFF), program->data, NULL);
		for (unsigned at = 0; at < 0x800; at += 0x400) {
			arcZ80Map(&bus, (uint16_t) (from + 0x4000 + at), (uint16_t) (from + 0x43FF + at), board.ram, board.ram);
			arcZ80Map(&bus, (uint16_t) (from + 0x4800 + at), (uint16_t) (from + 0x4BFF + at), board.text, board.text);
			arcZ80Map(&bus, (uint16_t) (from + 0x5000 + at), (uint16_t) (from + 0x53FF + at), board.colors, board.colors);
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0x4800 };
	arcWatched[2] = (struct ArcWork) { board.colors, sizeof(board.colors), 0x5000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&burst);
	arcStreamPart(&others);
	return true;
}

// --- Running ---

static void portsReset(void) {
	board.noises = board.pitch = 0, board.bursts.mixer = 4, board.cpu.irq = 0;
	sn76477Off(&board.bursts, false);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	sn76477Power(&board.bursts);
	board.bursts.shape = 1;    // (its envelope follows its one-shot)
	arc555Power(&board.slow);
	arc555Power(&board.laugh);
	board.touched = NOWHERE;
	portsReset();
	arcStreamSet(&burst, SOUND_RATE, SOUND_RATE, 2.0);
	arcStreamSet(&others, SOUND_RATE, SOUND_RATE, 1.0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.cpu.irq |= !board.late && board.noises & ASKS;
	if (++board.quiet > PATIENCE) {
		arcZ80Reset(&board.cpu);
		board.quiet = 0;
		portsReset();
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	noisesTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = burst.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&burst, sums, n);
	arcStreamMix(&others, sums, n);
	if (!(board.noises & SOUND_ON)) {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	sn76477Frame(&board.bursts, steps);
	board.at -= steps;
}

static void mode(void) {
}

const struct ArcBoard crbaloonBoard = { "Taito's balloon board of 1980", load, unload, power, frame, mode };
