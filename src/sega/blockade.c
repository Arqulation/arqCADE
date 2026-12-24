/* Copyright (c) Frank Palazzolo, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/blockade.cpp (BSD-3-Clause). */

// Gremlin's first board with a processor, of 1976: an 8080 and one plane of white characters, whose RAM it can only write to in the blank: it is kept
// waiting until then. A coin resets it. Its notes come from a divider that is never silent but at the highest one, and its noise from a recording.

#include "blockade.h"
#include "../cpu8080.h"
#include "../discrete/discrete.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 20790000, CPU_HERTZ = BASE_HERTZ / 10, TICKS_LINE = 330 * 4, LINES = 262, TICKS_FRAME = LINES * TICKS_LINE,
	WIDTH = 256, HEIGHT = 224, TICKS_BLANK = (LINES - HEIGHT) * TICKS_LINE, CODES = 0x400, RAM = 0x100, MIX_HERTZ = 48000,
};
enum Port { COIN, IN0, IN1, IN2, PORTS };
enum { COIN_READ = 0x80, COIN_ASKED = 0x80 };  // IN0's bit, 0 for a coin, and the bit written to port 1 that takes it over

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock, mixClock;
	struct ArcSamples samples;
	int64_t sampled;
	uint8_t codes[CODES], ram[RAM];
	uint8_t closed, coin, waits;          // the coin's switch, as it was; a coin as the program sees it, and one that it hasn't asked for yet
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles characters;
	struct ArcStream* notes;
} hw;
static struct Arc8080Bus bus;
static struct ArcStream booms;

#define PITCH NODE_01
DISCRETE_SOUND_START(circuit)
	DISCRETE_INPUT_DATA(PITCH)
	DISCRETE_NOTE(NODE_02, 1, 93681.5, PITCH, 255, 1, DISC_CLK_IS_FREQ | DISC_OUT_IS_ENERGY)  // (from a 555)
	DISCRETE_CRFILTER(NODE_10, NODE_02, RES_K(35), CAP_U(.01))
	DISCRETE_OUTPUT(NODE_10, 7500)
DISCRETE_SOUND_END

static void boomsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.mixClock, ticks);
	if (until > board.sampled) {
		arcSamplesTo(&board.samples, (unsigned) (until - board.sampled), MIX_HERTZ, &booms);
		board.sampled = until;
	}
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at & 0x8000 && !(at & 0x1000)) {
		board.codes[at & (CODES - 1)] = data;
		if (arcTicks(&board.clock, board.cpu.clock) >= TICKS_BLANK) {
			board.cpu.clock = arcCycles(&board.clock, TICKS_FRAME);
		}
	}
}

static uint8_t in(uint8_t port) {
	switch (port) {
	case 1: return (uint8_t) ((*hw.port[IN0] & ~COIN_READ) | (board.coin ? 0 : COIN_READ));
	case 2: return (uint8_t) *hw.port[IN1];
	case 4: return (uint8_t) *hw.port[IN2];
	default: return 0;
	}
}

static void out(uint8_t port, uint8_t data) {
	uint64_t const ticks = arcTicks(&board.clock, board.cpu.clock);
	switch (port) {
	case 1:
		if (data & COIN_ASKED) {
			board.coin = board.waits, board.waits = 0;
		}
		break;
	case 2:
		arcDiscreteWrite(ticks, PITCH, data);
		break;
	case 4:
		boomsTo(ticks);
		arcSampleStart(&board.samples, 0, 0, false);
		break;
	default:  // (8: where the noise is to fade, which the recording does by itself)
		break;
	}
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	static const uint16_t pens[2] = { 0, 1 };
	return (struct ArcCell) { .tile = board.codes[row * 32 + column], .pens = pens };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static const uint32_t colors[2] = { 0, 0xFFFFFF };
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.characters, 32, 32, 0, 0, false, false, character);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.mixClock.hertz = MIX_HERTZ;
	board.clock.base = board.mixClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc8080Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	board.clock.rest %= BASE_HERTZ, board.mixClock.rest %= BASE_HERTZ;
	clocksSet();
	arcStreamLoaded(&booms);
	board.sampled = 0, board.closed &= 1, board.coin &= 1, board.waits &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "coin", "IN0", "IN1", "IN2" };
	static const char* const sounds[] = { "boom", NULL };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const characters = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	struct ArcLayout const small = { 8, 8, 1, characters ? characters->size / 8 : 0, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	if (!program || program->size < 0x800 || !characters || !arcTilesLoad(&hw.characters, characters, &small)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcSamplesLoad("blockade", sounds, problem, size);
	if (!arcDiscreteLoad(circuit, BASE_HERTZ, NULL, problem, size)) {
		unload();
		return false;
	}
	hw.notes = arcDiscreteOutput(0, MIX_HERTZ, 1.0);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	for (unsigned at = 0; at < 0x8000; at += 0x2000) {
		arc8080Map(&bus, (uint16_t) at, (uint16_t) (at + 0x7FF), program->data, NULL);
	}
	for (unsigned at = 0x8000; at < 0x10000; at += RAM) {
		if (at & 0x1000) {
			arc8080Map(&bus, (uint16_t) at, (uint16_t) (at + RAM - 1), board.ram, board.ram);
		} else {
			arc8080Map(&bus, (uint16_t) at, (uint16_t) (at + RAM - 1), board.codes + at % CODES, NULL);
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x9000 };
	arcWatched[1] = (struct ArcWork) { board.codes, sizeof(board.codes), 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&booms);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8080Power(&board.cpu);
	board.cpu.event = INT64_MAX;
	arcSamplesPower(&board.samples);
	arcDiscretePower();
	arcStreamSet(&booms, MIX_HERTZ, MIX_HERTZ, 0.25);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	bool const closed = *hw.port[COIN] & 1;
	if (closed != board.closed) {
		board.closed = board.waits = closed;
		if (closed) {
			arc8080Reset(&board.cpu);
		}
	}
	arc8080Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	boomsTo(TICKS_FRAME);
	arcDiscreteFrame(TICKS_FRAME);
	unsigned const n = booms.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&booms, sums, n);
	arcStreamMix(hw.notes, sums, n);
	arcSoundFinish(sums, n);
	arc8080Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcClockFrame(&board.mixClock, TICKS_FRAME);
	board.sampled = 0;
}

static void mode(void) {
}

const struct ArcBoard blockadeBoard = { "Gremlin's board of 1976", load, unload, power, frame, mode };
