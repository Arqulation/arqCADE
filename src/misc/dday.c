/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's olympia/dday.cpp (BSD-3-Clause). */

// Olympia's board of 1982: a Z80, two maps and the characters, two PSGs, and a searchlight that leaves the rest of the picture in the dark. A counter on
// the board goes down from 99 once a second.

#include "dday.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, BASE_HERTZ = 6000000, TICKS_CYCLE = 3, TICKS_FRAME = BASE_HERTZ / FRAMES, TICKS_STEP = 48, STEP_HERTZ = BASE_HERTZ / TICKS_STEP, STEPS_SAMPLE = 2,
	WIDTH = 256, HEIGHT = 224, RAM = 0x400, MAP = 0x400, ROWS = 32, COLORS = 256, CHIPS = 2, DARK = COLORS,
};
enum Port { BUTTONS, DSW0, DSW1, PADDLE, PORTS };
enum Control { SOUND = 0x10, LIGHT = 0x40 };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t ram[RAM], text[MAP], front[MAP], back[MAP], turns[ROWS];  // the last: which rows of the front map are mirrored
	uint8_t control, light;
	uint8_t count, frames;                         // the counter, and the frames until it goes on
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles back, front, text, light;
	const uint8_t* lights;
	uint32_t colors[COLORS * 2];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes[CHIPS];
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };

// The colors that each eight of the back map's come to: nobody knows how the board gets there from its PROMs, and MAME has them from a picture of it.
static uint8_t const pensOfBack[8][4] = { { 0x00, 0x01, 0x15, 0x02 }, { 0x04, 0x05, 0x03, 0x07 }, { 0x08, 0x15, 0x0A, 0x03 }, { 0x08, 0x15, 0x0A, 0x03 },
	{ 0x10, 0x11, 0x12, 0x07 }, { 0x1D, 0x15, 0x16, 0x1B }, { 0x1D, 0x15, 0x1A, 0x1B }, { 0x1D, 0x02, 0x04, 0x1B } };

static void notesTo(uint64_t ticks) {
	for (unsigned n = 0; n < CHIPS; n++) {
		uint32_t const from = notes[n].count;
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, ticks), &notes[n]);
		for (uint32_t i = from; i < notes[n].count && !(board.control & SOUND); i++) {
			notes[n].left[i] = notes[n].right[i] = 0;
		}
	}
}

static void psgSend(unsigned n, unsigned port, uint8_t data) {
	if (port) {
		psgWrite(&board.psg[n], &wiring, data);
	} else {
		psgAddress(&board.psg[n], data);
	}
}

static uint8_t readOther(uint16_t at) {
	switch (at >> 10) {
	case 0x5C00 >> 10: return board.turns[at >> 5 & 31];
	case 0x6C00 >> 10: return at == 0x6C00 ? (uint8_t) *hw.port[BUTTONS] : 0;
	case 0x7000 >> 10: return at == 0x7000 ? (uint8_t) *hw.port[DSW0] : 0;
	case 0x7400 >> 10: return at == 0x7400 ? (uint8_t) *hw.port[DSW1] : 0;
	case 0x7800 >> 10: return at == 0x7800 ? (uint8_t) (board.count / 10 << 4 | board.count % 10) : 0;
	case 0x7C00 >> 10: return at == 0x7C00 ? (uint8_t) *hw.port[PADDLE] : 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >> 10 == 0x5C00 >> 10) {
		board.turns[at >> 5 & 31] = data;
	} else if (at == 0x4000) {
		board.light = data;
	} else if ((at & 0xFFF0) == 0x6400 || (at & 0xFFFE) == 0x6800) {
		notesTo(arcTicks(&board.clock, arcZ80Now()));
		psgSend(at >> 11 & 1, at & 1, data);
	} else if (at == 0x7800) {
		uint8_t const was = board.control;
		notesTo(arcTicks(&board.clock, arcZ80Now()));
		board.control = data;                      // (bits 0 and 1: the coin counters)
		for (unsigned i = 0; i < 14 && was & ~data & SOUND; i++) {  // the first PSG is reset
			psgSend(0, 0, (uint8_t) i);
			psgSend(0, 1, 0);
		}
		if (was & ~data & SOUND) {
			psgSend(0, 0, 0);
		}
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	static uint16_t pens[8];
	uint8_t const tile = board.back[row * 32 + column];
	for (unsigned i = 0; i < 8; i++) {
		pens[i] = (uint16_t) ((tile >> 5) * 8 + i);
	}
	return (struct ArcCell) { tile, pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	static uint16_t pens[4];
	bool const flip = board.turns[row] & 1;
	uint8_t const tile = board.front[row * 32 + (flip ? 31 - column : column)];
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = i ? (uint16_t) (64 + (tile >> 5) * 4 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { tile, pens, flip, false };
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	static uint16_t pens[4];
	uint8_t const tile = board.text[row * 32 + column];
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = i ? (uint16_t) (32 + (tile >> 5) * 4 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { tile, pens, false, false };
}

// The light's halves are the same picture, mirrored; places that say so are lit in one of them only.
static struct ArcCell lightCell(unsigned column, unsigned row) {
	static uint16_t const pens[2] = { 0, 1 };
	bool const flip = column & 16;
	uint8_t const what = hw.lights[(board.light & 7) * 0x200 + row * 16 + (flip ? 15 - (column & 15) : column & 15)];
	return (struct ArcCell) { what & 0x80 && flip != !!(board.light & 8) ? 1 : what & 0x3F, pens, flip, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT], over[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT }, second = { .dots = over, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.back, 32, 32, 0, 0, false, false, backCell);
	arcCanvasStart(&second, ARC_CLEAR);
	arcMap(&second, &hw.front, 32, 32, 0, 0, false, false, frontCell);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		dots[i] = over[i] != ARC_CLEAR && dots[i] & 4 ? over[i] : dots[i];  // the first four colors of each eight are in front of it
	}
	arcMap(&canvas, &hw.text, 32, 32, 0, 0, false, false, textCell);
	if (board.control & LIGHT) {
		arcCanvasStart(&second, 0);
		arcMap(&second, &hw.light, 32, 32, 0, 0, false, false, lightCell);
		for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
			dots[i] = (uint16_t) (dots[i] + (over[i] ? DARK : 0));
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rest = board.clock.rest, stepRest = board.stepClock.rest;
	arcClockSet(&board.clock, BASE_HERTZ / TICKS_CYCLE, BASE_HERTZ);
	arcClockSet(&board.stepClock, STEP_HERTZ, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ, board.stepClock.rest = stepRest % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.count %= 100, board.frames %= FRAMES;
}

static void unload(void) {
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.light);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "BUTTONS", "DSW0", "DSW1", "PADDLE" };
	static struct ArcLayout const three = { 8, 8, 3, 0x100, 64, { 0, 0x4000, 0x8000 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static struct ArcLayout const two = { 8, 8, 2, 0x100, 64, { 0, 0x4000 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static struct ArcLayout const one = { 8, 8, 1, 0x80, 64, { 0 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const back = arcMemory("bgtiles"), *const front = arcMemory("chars"), *const text = arcMemory("fgtiles");
	const struct ArcMemory *const light = arcMemory("searchlight"), *const lights = arcMemory("sl_map"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !back || back->size < 0x1800 || !front || front->size < 0x1000 || !text || text->size < 0x1000 || !light
			|| light->size < 0x400 || !lights || lights->size < 0x1000 || !proms || proms->size < 3 * COLORS || !arcTilesLoad(&hw.back, back, &three)
			|| !arcTilesLoad(&hw.front, front, &two) || !arcTilesLoad(&hw.text, text, &two) || !arcTilesLoad(&hw.light, light, &one)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.lights = lights->data;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const at = i < 64 ? pensOfBack[i >> 3][i & 3] : i;
		uint32_t const levels = (uint32_t) (proms->data[at] & 15) << 16 | (uint32_t) (proms->data[at + 0x100] & 15) << 8 | (proms->data[at + 0x200] & 15);
		hw.colors[i] = levels * 0x11, hw.colors[DARK + i] = hw.colors[i] >> 3 & 0x1F1F1F;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x5000, 0x53FF, board.text, board.text);
	arcZ80Map(&bus, 0x5400, 0x57FF, board.front, board.front);
	arcZ80Map(&bus, 0x5800, 0x5BFF, board.back, board.back);
	arcZ80Map(&bus, 0x6000, 0x63FF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x6000 };
	arcWatched[1] = (struct ArcWork) { board.text, MAP, 0x5000 };
	arcWatched[2] = (struct ArcWork) { board.front, MAP, 0x5400 };
	arcWatched[3] = (struct ArcWork) { board.back, MAP, 0x5800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcClockSet(&board.clock, BASE_HERTZ / TICKS_CYCLE, BASE_HERTZ);
	arcClockSet(&board.stepClock, STEP_HERTZ, BASE_HERTZ);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
}

// From one blank's start to the next, of which the program is told nothing
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	notesTo(TICKS_FRAME);
	unsigned const n = notes[0].count ? notes[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	if (++board.frames == FRAMES) {
		board.frames = 0, board.count = board.count ? board.count - 1 : 99;
	}
}

static void mode(void) {
}

const struct ArcBoard ddayBoard = { "Olympia's board of 1982", load, unload, power, frame, mode };
