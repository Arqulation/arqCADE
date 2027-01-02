/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/kontest.cpp (BSD-3-Clause). */

// Konami's test board for cabinets, GX800: a Z80 whose one RAM holds the letters' shapes as well, and two SN76489As, one to each side

#include "kontest.h"
#include "../sn.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6000000, LINE = 384, LINES = 264, TICKS_FRAME = LINE * LINES,  // ticks: dots
	TICKS_CYCLE = 2, TICKS_STEP = 64, STEPS_SAMPLE = 2,
	WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x2000, HUES = 32, SHAPES = 0x1000, CODES = 0x820, LOOKS = 0x20, ALLOWED = 0x08,
};
enum Port { IN0, IN1, IN2, IN3, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Sn sn[2];
	uint8_t ram[RAM];
	uint8_t control, late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t hues[HUES];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes[2];

static void snToTicks(unsigned n, uint64_t ticks) {
	snTo(&board.sn[n], STEPS_SAMPLE, arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t in(uint16_t port) {
	return (port & 0xFC) == 0x0C ? (uint8_t) *hw.port[port & 3] : 0;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 0x00 || port == 0x04) {
		snToTicks(port >> 2, arcTicks(&board.clock, arcZ80Now()));
		snWrite(&board.sn[port >> 2], data);
	} else if (port == 0x08) {
		board.control = data;
		board.cpu.irq = data & ALLOWED ? board.cpu.irq : 0;
	}
}

static void show(void) {
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const column = x / 8, row = y / 8, dot = ~x & 3;
			unsigned const tile = board.ram[CODES | row << 6 | column], look = board.ram[LOOKS | (row >> 1) << 6 | column] & 7;
			unsigned const bits = board.ram[SHAPES | tile << 4 | (y & 7) << 1 | (x >> 2 & 1)];
			*to++ = hw.hues[look << 2 | (bits >> (dot + 4) & 1) << 1 | (bits >> dot & 1)];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) arcCpuPercent, TICKS_CYCLE * 100);
	arcClockRate(&board.stepClock, 1, TICKS_STEP);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	for (unsigned i = 0; i < 2; i++) {
		snLoaded(&board.sn[i]);
		arcStreamLoaded(&notes[i]);
	}
	board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !proms || proms->size < HUES) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < HUES; i++) {
		unsigned const bits = proms->data[i];
		unsigned const r = (bits & 1) * 0x21 + (bits >> 1 & 1) * 0x47 + (bits >> 2 & 1) * 0x97, g = (bits >> 3 & 1) * 0x21 + (bits >> 4 & 1) * 0x47 + (bits >> 5 & 1) * 0x97;
		hw.hues[i] = r << 16 | g << 8 | ((bits >> 6 & 1) * 0x52 + (bits >> 7) * 0xAD);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) HERTZ / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	for (unsigned i = 0; i < 2; i++) {
		snPower(&board.sn[i]);
		arcStreamSet(&notes[i], arcOutput.soundRate, arcOutput.soundRate, 0.50);
	}
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX], sides[2][2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late && board.control & ALLOWED) {
		board.cpu.irq = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	snToTicks(0, TICKS_FRAME);
	snToTicks(1, TICKS_FRAME);
	unsigned const n = notes[0].count - 1;
	memset(sides, 0, sizeof(sides));
	for (unsigned i = 0; i < 2; i++) {
		arcStreamMix(&notes[i], sides[i], n);
	}
	for (unsigned i = 0; i < n; i++) {   // (the first chip is heard on the right, the second on the left)
		sums[2 * i] = sides[1][2 * i], sums[2 * i + 1] = sides[0][2 * i];
	}
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	snFrame(&board.sn[0], steps);
	snFrame(&board.sn[1], steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard kontestBoard = { "Konami's GX800", load, unload, power, frame, mode };
