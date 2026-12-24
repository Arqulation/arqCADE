/* Copyright (c) Aaron Giles, Enzo Lombardi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's modelracing/dribling.cpp (BSD-3-Clause). */

// Model Racing's football board of 1983 (MEF00284): a Z80 that draws a picture of single dots, over a field in ROM, with a shifter to help it move them. A
// PROM makes the dot's color of both, of the colors kept for each eight dots of four lines, and of where on the screen it is.
// Its sounds are circuits of loose parts (driblesound.c).

#include "dribling.h"
#include "driblesound.h"
#include "../ppi.h"

#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 5000000, DOTS_LINE = 320, LINES = 262, TICKS_FRAME = DOTS_LINE * LINES,  // a dot to a cycle
	WIDTH = 256, TOP = 40, HEIGHT = 216, BLANK = LINES - HEIGHT, SCREEN = 0x2000, COLORS = 256,
};
enum Lines { CALLS = 0x80, FIELD = 0x20 };        // of the first 8255's port C, which picks the rows of controls too
enum Port { MUX0, MUX1, MUX2, IN0, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcPpi ppi[2];
	uint8_t dots[SCREEN], colors[SCREEN];
	uint8_t shifted[2];                           // what the shifter was given: last, and before that
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *field, *areas;
	uint32_t pens[COLORS];
	unsigned drawn;
} hw;
static struct ArcZ80Bus bus;

// --- The bus ---

static uint8_t picked(void) {
	uint8_t const rows = arcPpiPins(&board.ppi[0], 2, 0xFF);
	uint8_t keys = 0xFF;
	for (unsigned i = 0; i < 3; i++) {
		keys &= rows >> i & 1 ? 0xFF : (uint8_t) *hw.port[MUX0 + i];
	}
	return keys;
}

static uint8_t in(uint16_t port) {
	unsigned const n = port & 3;
	if (port & 0x08) {
		unsigned const by = arcPpiPins(&board.ppi[1], 2, 0xFF) & 7;
		return arcPpiRead(&board.ppi[0], n, n == 0 ? (uint8_t) (board.shifted[0] << by | board.shifted[1] >> (8 - by)) : n == 1 ? picked() : 0);
	}
	return port & 0x10 ? arcPpiRead(&board.ppi[1], n, n == 2 ? (uint8_t) *hw.port[IN0] : 0) : 0xFF;
}

static void out(uint16_t port, uint8_t data) {
	if (port & 0x18) {
		dribleSoundTo(arcZ80Now());
		arcPpiWrite(&board.ppi[port & 0x08 ? 0 : 1], port & 3, data);
		uint8_t const lines = arcPpiPins(&board.ppi[0], 2, 0xFF);
		dribleSoundPins(arcPpiPins(&board.ppi[1], 0, 0xFF), arcPpiPins(&board.ppi[1], 1, 0xFF), lines);
		board.cpu.irq = lines & CALLS ? board.cpu.irq : 0;
	} else if (port & 0x40) {
		board.shifted[1] = board.shifted[0], board.shifted[0] = data;
	}
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

// Two of the colors' address lines aren't connected when they are written.
static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < 0xE000) {
		board.colors[at & 0x1F9F] = data;
	}
}

// --- The picture ---

static void drawTo(unsigned lines) {
	unsigned const field = arcPpiPins(&board.ppi[0], 2, 0xFF) & FIELD ? 0x40 : 0;
	for (; hw.drawn < lines; hw.drawn++) {
		uint32_t* const to = arcPicture + hw.drawn * WIDTH;
		unsigned const y = TOP + hw.drawn;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = x >> 3 | y << 5;
			to[x] = hw.pens[(hw.areas[x >> 3 | (y >> 3) << 5] & 1u) << 7 | field | (x >> 3 & 1) << 5 | (hw.field[at] >> (x & 7) & 1u) << 4
				| (board.dots[at] >> (x & 7) & 1u) << 3 | (board.colors[x >> 3 | (y >> 2) << 7] & 7u)];
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "MUX0", "MUX1", "MUX2", "IN0" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const field = arcMemory("gfx"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !field || field->size < 0x2000 || !proms || proms->size < 0x500) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.field = field->data, hw.areas = proms->data;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = ~proms->data[0x400 + i];
		hw.pens[i] = (bits & 1 ? 0xFF0000 : 0) | (bits >> 1 & 3) * 0x5500 | (bits >> 3 & 1 ? 0xFF : 0);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x1FFF, program->data, NULL);
	arcZ80Map(&bus, 0x2000, 0x3FFF, board.dots, board.dots);
	arcZ80Map(&bus, 0x4000, 0x7FFF, program->data + 0x4000, NULL);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.colors, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CPU_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = DRIBLE_SAMPLES * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.dots, sizeof(board.dots), 0x2000 };
	arcWatched[1] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return dribleSoundLoad(TICKS_FRAME);
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcPpiReset(&board.ppi[0]);
	arcPpiReset(&board.ppi[1]);
	board.late = 1;            // (nothing calls the Z80 before its program has set up the 8255s)
	dribleSoundPower();
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * DRIBLE_SAMPLES];
	if (!board.late && arcPpiPins(&board.ppi[0], 2, 0xFF) & CALLS) {
		board.cpu.irq = 1;
	}
	board.late = 0;
	hw.drawn = 0;
	for (unsigned line = 1; line <= HEIGHT && !arcMameLike; line++) {
		arcZ80Run(&board.cpu, &bus, (BLANK + line) * DOTS_LINE);
		drawTo(line);
	}
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	drawTo(HEIGHT);
	dribleSoundFrame(sums);
	arcSoundFinish(sums, DRIBLE_SAMPLES);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
}

static void mode(void) {
	dribleSoundMode();
}

const struct ArcBoard driblingBoard = { "Model Racing's MEF00284", load, unload, power, frame, mode };
