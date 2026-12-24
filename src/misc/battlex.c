/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's omori/battlex.cpp (BSD-3-Clause). */

// Omori's board of 1982: a Z80, a map that scrolls sideways, and 128 objects over it. A color goes to each half of a character's lines, two by two.

#include "battlex.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 7500000, TICKS_CYCLE = 3, TICKS_FRAME = BASE_HERTZ / 60, TICKS_ASK = BASE_HERTZ / 400,
	TICKS_STEP = 48, STEP_HERTZ = BASE_HERTZ / TICKS_STEP, STEPS_SAMPLE = 3,
	WIDTH = 256, HEIGHT = 224, TOP = 16, MAP = 0x1000, OBJECTS = 0x200, RAM = 0x400, SHADES = 0x40, COLORS = 64 + 128, CHIPS = 2, ASKED = 0x10,
};
enum Port { DSW1, SYSTEM, INPUTS, DSW2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg[CHIPS];
	uint32_t asks;                                 // ticks to the next interrupt
	uint8_t map[MAP], objects[OBJECTS], ram[RAM], shades[SHADES];
	uint8_t scroll[2], turned;
	uint8_t spare[1];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects;
	bool second;                                   // the board of 1983, with two PSGs and twice the characters
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes[CHIPS];
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };

static void notesTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint8_t readOther(uint16_t at) {
	return at >= 0xE000 && at < 0xE000 + SHADES ? board.shades[at - 0xE000] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xE000 + SHADES) {
		board.shades[at - 0xE000] = data;
	}
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	if (port >= PORTS) {
		return 0;
	}
	uint8_t const data = (uint8_t) *hw.port[port];
	if (port == DSW1) {
		// Reading it is what ends the interrupt.
		uint8_t const asked = board.cpu.irq ? ASKED : 0;
		board.cpu.irq = 0;
		return (uint8_t) ((data & ~ASKED) | asked);
	}
	return data;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	unsigned const n = port >> 2 & 1;
	switch (port) {
	case 0x10:                                     // (bit 4: the stars, that nobody has seen)
		board.turned = data >> 7;
		break;
	case 0x26: case 0x27:
		if (!hw.second) {
			break;
		}
		// fall through
	case 0x22: case 0x23:
		if (port & 1) {
			psgAddress(&board.psg[n], data);
		} else {
			notesTo(n, arcTicks(&board.clock, arcZ80Now()));
			psgWrite(&board.psg[n], &wiring, data);
		}
		break;
	case 0x32: case 0x33:
		board.scroll[port & 1] = data;
		break;
	default:
		break;
	}
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint8_t* const at = board.map + (row * 64 + column) * 2;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) (64 + (hw.second ? at[1] >> 2 & 3 : at[1] >> 1 & 7) * 16 + i);
	}
	return (struct ArcCell) { at[0] | (at[1] & (hw.second ? 3u : 1u)) << 8, pens, false, false };
}

// The first half of the colors is the objects'; characters have the same ones, and each again at a third of the light.
static void colorsOf(uint32_t colors[COLORS]) {
	for (unsigned i = 0; i < SHADES; i++) {
		unsigned const bits = board.shades[i], to = 64 + (i >> 3) * 16 + (i & 7);
		uint32_t const lit = (bits & 1) << 16 | (bits >> 2 & 1) << 8 | (bits >> 1 & 1);
		colors[i] = colors[to] = lit * 0xFF, colors[to + 8] = lit * 0x55;
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	bool const turned = board.turned;
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll[0] | (unsigned) board.scroll[1] << (turned ? 3 : 8), TOP, turned, turned, cell);
	for (unsigned i = 0; i < OBJECTS; i += 4) {
		const uint8_t* const o = board.objects + i;
		uint16_t pens[8] = { ARC_CLEAR };
		for (unsigned n = 1; n < 8; n++) {
			pens[n] = (uint16_t) ((o[1] & 7) * 8 + n);
		}
		int const x = (int8_t) o[0] * 2, y = o[3];
		arcDraw(&canvas, &hw.objects, o[2], pens, !(o[1] & 0x40) == turned, !(o[1] & 0x80) == turned, turned ? 240 - x : x,
			(turned ? 240 - y : y) - TOP);
	}
	colorsOf(colors);
	arcCanvasShow(&canvas, 0, 0, colors);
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
	board.asks = board.asks && board.asks <= TICKS_ASK ? board.asks : TICKS_ASK;
	board.turned &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// The characters: one ROM has their dots, the other the two colors of each quarter of two lines.
static bool charactersLoad(const struct ArcMemory* colors, const struct ArcMemory* dots) {
	uint32_t const count = dots->size / 8;
	uint8_t* const to = malloc(count * 64);
	if (!to) {
		return false;
	}
	for (uint32_t i = 0; i < count * 64; i++) {
		unsigned const line = i >> 3 & 7, x = i & 7, both = colors->data[(i >> 6) * 8 + (line & 6) + (x > 3)];
		to[i] = (uint8_t) (dots->data[i >> 3] >> x & 1 ? both & 15 : both >> 4);
	}
	hw.tiles = (struct ArcTiles) { to, count, 8, 8 };
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "SYSTEM", "INPUTS", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const colors = arcMemory("user1"), *const dots = arcMemory("user2"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	hw.second = !strcmp(arcGame.set->machine, "dodgeman");
	uint32_t const third = objects ? objects->size / 3 * 8 : 0;
	struct ArcLayout large = { 16, 16, 3, third / 256, 256, { 0, third, 2 * third }, { 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.y[i] = i * 16;
	}
	if (!program || program->size < 0x6000 || !colors || !dots || dots->size < 0x1000 || colors->size < dots->size || third < 0x8000
			|| !charactersLoad(colors, dots) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x5FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x8FFF, board.map, board.map);
	arcZ80Map(&bus, 0x9000, 0x91FF, board.objects, board.objects);
	arcZ80Map(&bus, 0xA000, 0xA3FF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xA000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.objects, OBJECTS, 0x9000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < 1u + hw.second; n++) {
		arcStreamPart(&notes[n]);
	}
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
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.4 * 0.5);
	}
	board.asks = TICKS_ASK;
}

// From one blank's start to the next. Nothing tells the program of the blank: it is asked 400 times a second instead.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const chips = 1u + hw.second;
	uint32_t at = 0;
	while (at + board.asks <= TICKS_FRAME) {
		at += board.asks, board.asks = TICKS_ASK;
		arcZ80Run(&board.cpu, &bus, arcCycleFrom(&board.clock, at));
		board.cpu.irq = 1;
	}
	board.asks -= TICKS_FRAME - at;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	for (unsigned i = 0; i < chips; i++) {
		notesTo(i, TICKS_FRAME);
	}
	unsigned const n = notes[0].count ? notes[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < chips; i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < chips; i++) {
		psgFrame(&board.psg[i], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard battlexBoard = { "Omori's board of 1982", load, unload, power, frame, mode };
