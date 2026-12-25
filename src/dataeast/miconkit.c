/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/miconkit.cpp (BSD-3-Clause). */

// SNK's boards of 1978: an 8080 with a bitmap in black and white, whose lines are shown twice, an 8255 for the controls and a tone of 15 pitches.

#include "miconkit.h"

#include <stdio.h>
#include <string.h>

#include "../cpu8080.h"
#include "../ppi.h"
#include "../slices.h"

enum {
	TICKS = 18432000, REFRESH = 60, TICKS_FRAME = TICKS / REFRESH, BLANK = TICKS / 400,  // 2.5 ms, which is MAME's guess
	HERTZ = TICKS / 9, WIDTH = 240, TOP = 24, HEIGHT = 208, LINE_BYTES = 32, RATE = 48000,
};
enum Port { BUTTON, OTHER_BUTTON, PADDLE, OTHER_PADDLE, REST, PORTS };

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock, toneClock;
	struct ArcPpi ppi;
	int64_t toned;                       // how many samples of the tone are made
	int32_t phase;                       // where the tone is in its half wave
	uint8_t ram[0x400], bitmap[0x1000];
	uint8_t pitch, low, second;          // the tone's, which half of its wave it is in, and whose controls are read
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t portsAt;                    // where the 8255 is, and after it the last port
} hw;
static struct Arc8080Bus bus;
static struct ArcStream tone;

static void toneTo(uint64_t ticks) {
	enum { STEP = 248, LOUD = 32767 };   // a pitch is so many times this
	int64_t const until = arcCycles(&board.toneClock, ticks);
	for (; board.toned < until; board.toned++) {
		int32_t level = 0;
		if (board.pitch) {
			board.phase -= STEP * board.pitch;
			while (board.phase < 0) {
				board.phase += RATE / 2, board.low ^= 1;
			}
			level = board.low ? -LOUD : LOUD;
		}
		arcStreamAdd(&tone, level, level);
	}
}

// What drives the lines of the 8255's ports: a paddle, nothing, and the blank
static uint8_t outside(unsigned n) {
	enum { BLANK_BIT = 0x40 };
	int64_t const now = board.cpu.clock;
	return n == 0 ? (uint8_t) *hw.port[board.second ? OTHER_PADDLE : PADDLE] : n == 1 || isOver(&board.clock, now, BLANK, REFRESH) ? 0xFF : 0xFF ^ BLANK_BIT;
}

static uint8_t in(uint8_t port) {
	enum { IS_BUTTON = 1 };
	unsigned const at = port - hw.portsAt;
	return at < 4 ? arcPpiRead(&board.ppi, at, at < 3 ? outside(at) : 0xFF)
		: at == 4 ? (uint8_t) ((*hw.port[board.second ? OTHER_BUTTON : BUTTON] & IS_BUTTON) | (*hw.port[REST] & ~IS_BUTTON)) : 0xFF;
}

static void out(uint8_t port, uint8_t data) {
	enum { PITCHES = 15 };
	unsigned const at = port - hw.portsAt;
	if (at >= 4) {
		return;
	}
	arcPpiWrite(&board.ppi, at, data);
	uint8_t const pitch = arcPpiPins(&board.ppi, 1, 0) & PITCHES;
	board.second = arcPpiPins(&board.ppi, 2, 0) & 1;
	if (pitch != board.pitch) {
		toneTo(arcTicks(&board.clock, board.cpu.clock));
		board.pitch = pitch, board.phase = 0, board.low = 0;
	}
}

static uint8_t readOther(uint16_t a) {
	(void) a;
	return 0;
}

static void writeOther(uint16_t a, uint8_t data) {
	(void) a, (void) data;
}

static void clocksSet(void) {
	board.clock.hertz = HERTZ, board.toneClock.hertz = RATE;
	board.clock.base = board.toneClock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= TICKS, board.toneClock.rest %= TICKS;
	arc8080Loaded(&board.cpu);
	arcStreamLoaded(&tone);
	board.toned = 0, board.pitch &= 15, board.low &= 1, board.second &= 1;
	board.phase = board.phase < 0 || board.phase > RATE ? 0 : board.phase;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN.0", "IN.1", "IN.2", "IN.3", "IN.4" };
	bool const second = !strcmp(arcGame.set->machine, "smiconk");
	const struct ArcMemory* const program = arcMemory("maincpu");
	unsigned const rom = second ? 0x2000 : 0x1000, ram = second ? 0x400 : 0x100;
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < rom) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.portsAt = second ? 0x30 : 0x00;
	memset(&bus, 0, sizeof(bus));
	arc8080Map(&bus, 0, (uint16_t) (rom - 1), program->data, NULL);
	arc8080Map(&bus, 0x4000, (uint16_t) (0x4000 + ram - 1), board.ram, board.ram);
	arc8080Map(&bus, 0x7000, 0x7FFF, board.bitmap, board.bitmap);
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = REFRESH, arcOutput.soundRate = RATE;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tone);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.bitmap, sizeof(board.bitmap), 0x7000 };
	return true;
}

static void power(void) {
	double const gain = 0.25;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8080Power(&board.cpu);
	board.cpu.event = INT64_MAX;
	arcPpiReset(&board.ppi);
	arcStreamSet(&tone, RATE, RATE, gain);
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint8_t* const line = board.bitmap + (size_t) ((y + TOP) / 2) * LINE_BYTES;
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = line[x / 8] >> x % 8 & 1 ? 0xFFFFFF : 0;
		}
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	arc8080Run(&board.cpu, &bus, cyclesBefore(&board.clock, TICKS_FRAME, REFRESH));
	show();
	toneTo(TICKS_FRAME);
	unsigned const n = tone.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tone, sums, n);
	arcSoundFinish(sums, n);
	board.toned -= arcClockFrame(&board.toneClock, TICKS_FRAME);
	arc8080Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard miconkitBoard = { "SNK's boards of 1978", load, unload, power, frame, mode };
