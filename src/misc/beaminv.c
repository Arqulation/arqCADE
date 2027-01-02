/* Copyright (c) Zsolt Vasvari, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/beaminv.cpp and misc/dorachan.cpp (BSD-3-Clause). */

// Two boards of 1979 and 1980 with a Z80 and a picture of one bit a dot: white behind sheets of colored plastic, or with a color for each eight by eight
// dots from a ROM. Nobody has recorded what their sound circuits play.

#include "beaminv.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, CPU_HERTZ = 2433000, SIDE = 256, LINES = 256,
	LINE = CPU_HERTZ / FRAMES,                     // ticks: a cycle has 256
	TICKS_FRAME = LINES * LINE, DOT = LINE / SIDE, ASK_EVERY = 128, RAM = 0x800, BITS = 0x2000, BANDS = 5, SAMPLES = 800,
};
enum Port { FIRST, SECOND, THIRD, FOURTH, PORTS };

struct Sheet {
	uint16_t to;                                   // seen upright, how far down it reaches
	uint32_t color;
};
static const struct Sheet beam[] = { { 64, 0x3399FF }, { 192, 0xFFFF33 }, { 256, 0xFF3333 } };
static const struct Sheet pacom[] = { { 32, 0xFF3333 }, { 64, 0x33FF33 }, { 192, 0xFFFF33 }, { 224, 0x33FF33 }, { 256, 0xFF3333 } };
static const struct Sheet green[] = { { 256, 0x1AFF4D } };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t ram[RAM], bits[BITS];
	uint8_t chosen;                                // whose dial is read
	uint8_t turned;                                // the other half of the colors
	uint16_t question;                             // what the guard has been told
	uint8_t spare[4];
} board;
static struct {
	bool guarded;                                  // the later board
	bool nearer;                                   // the copy that has its dials at 2C00
	unsigned top, bottom;                          // the lines that are seen
	const uint32_t* port[PORTS];
	const uint8_t* colors;
	const struct Sheet* sheets;
} hw;
static struct ArcZ80Bus bus;

// The line that the beam is on. It counts from the middle of a line's last dot on.
static unsigned line(void) {
	int64_t const cycle = arcZ80Now() - (arcMameLike ? 3 : 0);  // (MAME looks when the read begins)
	uint64_t const ticks = arcTicks(&board.clock, cycle < 0 ? 0 : cycle);
	return (unsigned) (hw.bottom + (ticks + DOT / 2) / LINE) % LINES;
}

static uint8_t guard(void) {
	return board.question == 0xFBF7 ? 0xF2 : board.question == 0xF9F7 ? 0xD5 : board.question == 0xF7F4 ? 0xCB : 0;
}

static uint8_t dials(void) {
	return (uint8_t) ((board.chosen & 1 ? *hw.port[THIRD] : 0) | (board.chosen & 2 ? *hw.port[FOURTH] : 0));
}

static uint8_t readOther(uint16_t at) {
	switch (at >> 10) {
	case 0x24 >> 2: return hw.guarded ? guard() : (uint8_t) *hw.port[FIRST];
	case 0x28 >> 2: return (uint8_t) *hw.port[SECOND];
	case 0x2C >> 2: return hw.guarded ? (uint8_t) *hw.port[THIRD] : hw.nearer ? dials() : 0;
	case 0x34 >> 2: return hw.guarded || hw.nearer ? 0 : dials();
	case 0x38 >> 2: return (uint8_t) ((hw.guarded ? 0xFE : 0) | line() >> 7);
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (!hw.guarded) {
		board.chosen = port ? board.chosen : data;
	} else if (port == 2 && data != 0xF3) {
		board.question = (uint16_t) (board.question << 8 | data);
	} else if (port == 3) {
		board.turned = data >> 6 & 1;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static void draw(unsigned y) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t* const to = arcPicture + (y - hw.top) * SIDE;
	const struct Sheet* sheet = hw.sheets;
	for (unsigned across = SIDE; across--;) {
		unsigned const column = across >> 3;
		uint32_t color = 0xFFFFFF;
		if (hw.guarded) {
			// (each line has the color of the place one further on)
			unsigned const bits = hw.colors[(((y << 2 & 0x3E0) | column) + 1) & 0x3FF] >> (board.turned ? 3 : 0);
			color = (bits & 4 ? 0xFF0000 : 0) | (bits & 2 ? 0xFF00 : 0) | (bits & 1 ? 0xFF : 0);
		} else if (!arcMameLike) {
			sheet += SIDE - 1 - across >= sheet->to;
			color = sheet->color;
		}
		to[across] = board.bits[column << 8 | y] >> (across & 7) & 1 ? color : 0;
	}
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rest = board.clock.rest;
	arcZ80Loaded(&board.cpu);
	arcClockSet(&board.clock, 1, SIDE);
	board.clock.rest = rest % SIDE;
	board.turned &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "DSW", "IN0", "IN1", "IN2" }, { "", "IN0", "IN1", "" } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const colors = arcMemory("colors");
	memset(&hw, 0, sizeof(hw));
	hw.guarded = !strcmp(arcGame.set->machine, "dorachan"), hw.nearer = !strcmp(arcGame.set->machine, "ctainv");
	if (!program || program->size < 0x7800 || (hw.guarded && (!colors || colors->size < 0x400))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[hw.guarded][i]);
	}
	hw.colors = colors ? colors->data : NULL;
	hw.top = hw.guarded ? 8 : 16, hw.bottom = hw.guarded ? 248 : 232;
	hw.sheets = hw.nearer ? green : !strncmp(arcGame.wiredAs->name, "pacom", 5) ? pacom : beam;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x17FF, program->data, NULL);
	arcZ80Map(&bus, 0x1800, 0x1FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0x2000, 0x23FF, program->data + 0x2000, NULL);
	arcZ80Map(&bus, 0x4000, 0x5FFF, board.bits, board.bits);
	if (hw.guarded) {
		arcZ80Map(&bus, 0x6000, 0x77FF, program->data + 0x6000, NULL);
	}

	arcOutput.width = SIDE, arcOutput.height = hw.bottom - hw.top;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x1800 };
	arcWatched[1] = (struct ArcWork) { board.bits, BITS, 0x4000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcClockSet(&board.clock, 1, SIDE);
}

// From the line behind the last that is seen, round to the same again
static void frame(void) {
	static int32_t const silence[2 * SAMPLES];
	for (unsigned n = 0; n < LINES; n++) {
		unsigned const y = (hw.bottom + n) % LINES;
		board.cpu.irq |= y % ASK_EVERY == 0;
		arcZ80Run(&board.cpu, &bus, arcCycleFrom(&board.clock, (int64_t) (n + 1) * LINE));
		if (y >= hw.top && y < hw.bottom && !arcMameLike) {
			draw(y);
		}
	}
	for (unsigned y = hw.top; y < hw.bottom && arcMameLike; y++) {
		draw(y);
	}
	arcSoundFinish(silence, SAMPLES);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard beaminvBoard = { "Teknon Kogyo's and Alpha's first boards", load, unload, power, frame, mode };
