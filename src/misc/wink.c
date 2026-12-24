/* Copyright (c) Nicola Salmoria, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's midcoin/wink.cpp (BSD-3-Clause). */

// Midcoin's board of 1985: a Z80, one map in eight colors, and a second Z80 with a PSG. A chip that adds numbers up guards the program.

#include "wink.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {                                                  // ticks: cycles of the first Z80, two of the second's
	FRAMES = 60, TICKS_FRAME = 3000000 / FRAMES, TICKS_STEP = 16, STEP_HERTZ = 3000000 / TICKS_STEP, STEPS_SAMPLE = 4, HALF_WAVE = 96,
	WIDTH = 256, HEIGHT = 256, RAM = 0x800, MAP = 0x400, SHADES = 0x20, SOUND_RAM = 0x400, PROGRAM = 0x8000, COLORS = 16,
};
enum Port { DIAL1, INPUTS1, DIPS1, DIPS2, DIPS3, DIPS4, PORTS };
enum Latch { ASKS = 1, BANKED = 4 };

static struct {
	struct ArcZ80 cpu, sound;
	struct Psg psg;
	uint8_t ram[RAM], map[MAP], shades[SHADES], soundRam[SOUND_RAM];
	uint8_t latch, asked;                          // the second: its interrupt's line is still up
	uint8_t command, late;
	uint8_t wave;                                  // where the 15,625 Hz that the PSG's port reads are, in the second Z80's cycles
	uint8_t spare[3];
} board;
static uint8_t kept[RAM];
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles;
	uint8_t* program;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes;

// --- The sound ---

static uint8_t waveRead(unsigned port) {
	return !port && (board.wave + arcZ80Now()) % (2 * HALF_WAVE) >= HALF_WAVE ? 0x80 : 0;
}

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE, .in = waveRead };

static void soundTo(int64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, ticks / 2);
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x8000 ? board.command : 0;
}

static uint8_t soundIn(uint16_t port) {
	return port & 0xFF ? 0 : psgRead(&board.psg, &wiring);
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 0x80) {
		psgAddress(&board.psg, data);
	} else if (!port) {
		psgTo(&board.psg, &wiring, arcZ80Now() * 2 / TICKS_STEP, &notes);
		psgWrite(&board.psg, &wiring, data);
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

// --- The main bus ---

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	switch (port) {
	case 0x80: return (uint8_t) *hw.port[DIAL1];
	case 0xA0: return (uint8_t) *hw.port[INPUTS1];
	case 0xA4: return (uint8_t) *hw.port[DIPS1];
	case 0xA8: return (uint8_t) *hw.port[DIPS2];
	case 0xB0: return (uint8_t) *hw.port[DIPS3];
	case 0xB4: return (uint8_t) *hw.port[DIPS4];
	default: return port < SHADES ? board.shades[port] : port >= 0xE0 ? 0x20 : 0;  // the last: the sum that lets the program go on
	}
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < SHADES) {
		board.shades[port] = data;
	} else if (port < 0x28) {
		board.latch = (uint8_t) ((board.latch & ~(1u << (port & 7))) | (data & 1u) << (port & 7));
		board.asked &= board.latch & ASKS;
	} else if (port == 0x40) {
		soundTo(arcZ80Now());
		board.command = data;
	} else if (port == 0x60) {
		soundTo(arcZ80Now());
		board.sound.irq = 1;
	}
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t const pens[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
	unsigned const at = row * 32 + column;
	return (struct ArcCell) { board.map[at] | (board.latch & BANKED ? 0x200u : 0) | (at < 0x360 ? 0x100u : 0), pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, cell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[2 * i] | (unsigned) board.shades[2 * i + 1] << 8;
		colors[i] = ((raw >> 4 & 15) << 16 | (raw & 15) << 8 | (raw >> 8 & 15)) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.asked &= 1, board.late &= 1, board.wave %= 2 * HALF_WAVE;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	free(hw.program);
	memset(&hw, 0, sizeof(hw));
}

// The program's address lines are crossed, in each quarter in one of three ways, and a number from its address is to be added to each byte.
static bool programLoad(const struct ArcMemory* from) {
	static uint8_t const ways[4][12] = {              // the line that each of bits 1 to 12 comes from
		{ 3, 2, 1, 5, 4, 6, 10, 8, 9, 7, 12, 11 }, { 4, 2, 5, 1, 3, 6, 11, 8, 9, 12, 7, 10 },
		{ 5, 2, 4, 3, 1, 6, 12, 8, 9, 11, 10, 7 }, { 3, 2, 1, 5, 4, 6, 10, 8, 9, 7, 12, 11 },
	};
	static uint8_t const sums[8] = { 0, 2, 4, 6, 1, 3, 5, 7 };  // the bits of the number, the lowest first
	hw.program = malloc(PROGRAM);
	if (!hw.program) {
		return false;
	}
	for (unsigned i = 0; i < PROGRAM; i++) {
		unsigned at = i & 0x6001, sum = 0;
		for (unsigned n = 0; n < 12; n++) {
			at |= (i >> ways[i >> 13][n] & 1) << (n + 1);
		}
		for (unsigned n = 0; n < 8; n++) {
			sum |= (i >> sums[n] & 1) << n;
		}
		hw.program[i] = (uint8_t) (from->data[at] + sum);
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DIAL1", "INPUTS1", "DSW1", "DSW2", "DSW3", "DSW4" };
	static struct ArcLayout const layout = { 8, 8, 3, 0x400, 64, { 0, 0x10000, 0x20000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < PROGRAM || !sound || sound->size < 0x2000 || !tiles || tiles->size < 0x6000 || !programLoad(program) || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(kept, 0xFF, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nowhereRead, bus.writeOther = nowhere, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x9000, 0x97FF, kept, kept);
	arcZ80Map(&bus, 0xA000, 0xA3FF, board.map, board.map);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { kept, RAM, 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.map, MAP, 0xA000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	psgPower(&board.psg);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late && board.latch & ASKS && !board.asked) {
		board.asked = 1, board.cpu.nmi = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	soundTo(TICKS_FRAME);
	show();
	psgTo(&board.psg, &wiring, TICKS_FRAME / TICKS_STEP, &notes);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
	arcZ80Frame(&board.sound, TICKS_FRAME / 2);
	psgFrame(&board.psg, TICKS_FRAME / TICKS_STEP);
	board.wave = (uint8_t) ((board.wave + TICKS_FRAME / 2) % (2 * HALF_WAVE));
}

static void mode(void) {
}

const struct ArcBoard winkBoard = { "Midcoin's board of 1985", load, unload, power, frame, mode };
