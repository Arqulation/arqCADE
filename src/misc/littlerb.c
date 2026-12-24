/* Copyright (c) Pierpaolo Prazzoli, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tch/littlerb.cpp (BSD-3-Clause). */

// TCH's board of 1994: a 68000 with the TMS34010 board of indervid.h for its picture, and two DACs that go through a kilobyte of samples again and
// again: which one, the 68000 says

#include "littlerb.h"
#include "indervid.h"
#include "../dac.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 120000000, CPU_HERTZ = 8000000, SAMPLE_HERTZ = 7500, TICKS_SAMPLE = BASE_HERTZ / SAMPLE_HERTZ, SAMPLES_COUNT = 150,  // (guessed)
	SLICE = BASE_HERTZ / 1000000, LONG_SLICE = 8 * SLICE,
	RAM = 0x4000, PIECE = 0x400, SAMPLES = 0x40000,
	STEPS_HERTZ = 480000, TICKS_STEP = BASE_HERTZ / STEPS_HERTZ, STEPS_SAMPLE = 10,   // the sound's sample: 48 kHz
	PERCENT = 120,                                 // MAME lets the TMS34010 run faster than its crystal, for some scenes flicker otherwise
};
enum Port { P1, P2, DSW, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, stepClock;
	struct ArcDac dac;
	int64_t due;                                   // the next sample, in ticks
	uint32_t count;                                // of the counter that the 68000 reads and which half of its word counts depends on
	uint16_t ram[RAM / 2];
	uint16_t place[2];                             // in the piece of a kilobyte
	uint8_t piece[2];                              // left, right
	uint8_t samples;                               // until the counter's next step
	uint8_t spare;
	struct InderVideo video;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* samples;
} hw;
static struct Arc68kBus bus;
static struct ArcStream heard;
static int64_t reached;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void soundTo(int64_t ticks) {
	for (; board.due <= ticks; board.due += TICKS_SAMPLE) {
		int16_t levels[2];
		arcDacTo(&board.dac, STEPS_SAMPLE, arcCycles(&board.stepClock, (uint64_t) board.due), &heard);
		for (unsigned i = 0; i < 2; i++) {
			levels[i] = (int16_t) ((hw.samples[(i ? 0 : SAMPLES) + board.piece[i] * PIECE + board.place[i]] - 128) * 256);
			board.place[i] = (board.place[i] + 1) & (PIECE - 1);
		}
		arcDacLevels(&board.dac, levels[0], levels[1]);
		if (++board.samples == SAMPLES_COUNT) {
			board.samples = 0, board.count++;
		}
	}
}

// --- The 68000's bus ---

static void asked(bool high) {
	arc68kIrq(&board.cpu, high ? 4 : 0);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0x700000: case 0x700002: case 0x700004: case 0x700006: return inderVideoRead((int64_t) now(), at >> 1 & 3);
	case 0x7C0000: return (uint16_t) *hw.port[DSW];
	case 0x7E0000:
		soundTo((int64_t) now());
		return (uint16_t) ((*hw.port[P1] & 0x1FFF) | (board.count & 7) << 13);
	case 0x7E0002: return (uint16_t) *hw.port[P2];
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	switch (at) {
	case 0x700000: case 0x700002: case 0x700004: case 0x700006: inderVideoWrite((int64_t) now(), at >> 1 & 3, data, mask); break;
	case 0x740000: case 0x760000:
		soundTo((int64_t) now());
		board.piece[at >> 17 & 1] = (uint8_t) (board.count % 16 ? data : data >> 8), board.place[at >> 17 & 1] = 0;
		break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest, steps = board.stepClock.rest;
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
	board.clock.rest = rest % board.clock.base, board.stepClock.rest = steps % TICKS_STEP;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcDacLoaded(&board.dac, STEPS_SAMPLE);
	arcStreamLoaded(&heard);
	inderVideoLoaded();
	board.due = board.due < 0 || board.due > TICKS_SAMPLE ? 0 : board.due;
	board.place[0] &= PIECE - 1, board.place[1] &= PIECE - 1, board.samples = (uint8_t) (board.samples % SAMPLES_COUNT);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const samples = arcMemory("samples");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x100000 || !samples || samples->size < 2 * SAMPLES) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);
	hw.samples = samples->data;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x200000, 0x200000 + RAM - 1, board.ram, board.ram);
	inderVideoWire(&board.video, BASE_HERTZ, PERCENT, 8, asked);

	arcOutput.width = INDER_WIDTH, arcOutput.height = INDER_HEIGHT;
	arcOutput.frameRate = INDER_HERTZ / 12.0 / (212 * 262);
	arcOutput.soundRate = STEPS_HERTZ / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.vram, 2 * INDER_VRAM, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&heard);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.due = TICKS_SAMPLE;
	inderVideoPower();
	arc68kPower(&board.cpu, &bus);
	arcDacPower(&board.dac);
	arcStreamSet(&heard, arcOutput.soundRate, arcOutput.soundRate, 0.5);
}

static void runTo(int64_t ticks) {
	int64_t const slice = arcMameLike ? SLICE : LONG_SLICE;
	while (reached < ticks) {
		reached = ticks - reached > slice ? reached + slice : ticks;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) reached));
		inderVideoTo(reached);
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	reached = 0;
	int64_t const length = inderVideoFrame(runTo);
	soundTo(length);
	int64_t const steps = arcClockFrame(&board.stepClock, (uint64_t) length);
	arcDacTo(&board.dac, STEPS_SAMPLE, steps, &heard);
	unsigned const n = heard.count ? heard.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&heard, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, (uint64_t) length));
	arcDacFrame(&board.dac, steps);
	board.due -= length;
}

static void mode(void) {
}

const struct ArcBoard littlerbBoard = { "TCH's board of 1994", load, unload, power, frame, mode };
