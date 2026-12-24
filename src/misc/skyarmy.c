/* Copyright (c) Tomasz Slanina, Ryan Holtz
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/skyarmy.cpp (BSD-3-Clause). */

// Shoei's board of 1982: a Z80, a map of characters whose columns scroll each by itself, sixteen objects, and two PSGs

#include "skyarmy.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: dots of 6.144 MHz
	DOTS_LINE = 384, LINES = 264, TICKS_FRAME = DOTS_LINE * LINES, DOTS_CYCLE = 2, DOTS_STEP = 32, STEPS_SAMPLE = 4, SAMPLES = TICKS_FRAME / DOTS_STEP / STEPS_SAMPLE,
	WIDTH = 256, HEIGHT = 240, TOP = 8, ASKS = 16, RAM = 0x800, MAP = 0x800, SHADES = 0x400, OBJECTS = 0x40, COLUMNS = 0x20, COLORS = 32, CHIPS = 2,
};
enum Port { DSW, P1, P2, SYSTEM, PORTS };
enum Latch { NMIS = 0x10, TURN_X = 0x20, TURN_Y = 0x40 };

static struct {
	struct ArcZ80 cpu;
	struct Psg psg[CHIPS];
	uint8_t ram[RAM], map[MAP], shades[SHADES];
	uint8_t objects[0x100];                        // and from 40 on how far each column has scrolled
	uint8_t latch, nmi, late;                      // nmi: its line, which stays on until the latch takes it off
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects;
	uint32_t colors[COLORS];
} hw;
static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };
static struct ArcZ80Bus bus;
static struct ArcStream notes[CHIPS];

static void notesTo(unsigned n, int64_t ticks) {
	psgTo(&board.psg[n], &wiring, ticks / DOTS_STEP, &notes[n]);
}

static uint8_t readOther(uint16_t at) {
	return at >= 0xA000 && at < 0xA000 + PORTS ? (uint8_t) *hw.port[at & 3] : at >= 0x9800 && at < 0x9860 ? board.objects[at & 0xFF] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x9800 && at < 0x9860) {
		board.objects[at & 0xFF] = data;
	} else if (at >= 0xA000 && at < 0xA008) {
		unsigned const bit = 1u << (at & 7);
		board.latch = (uint8_t) ((board.latch & ~bit) | (data & 1 ? bit : 0));
		board.nmi &= board.latch / NMIS & 1;
	}
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	return port == 2 || port == 6 ? psgRead(&board.psg[port >> 2], &wiring) : 0;
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 6 && !(port & 2)) {
		notesTo(port >> 2, arcZ80Now() * DOTS_CYCLE);
		if (port & 1) {
			psgWrite(&board.psg[port >> 2], &wiring, data);
		} else {
			psgAddress(&board.psg[port >> 2], data);
		}
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// Its wires are the other way round.
static unsigned group(uint8_t data) {
	return (data & 1u) << 4 | (data & 2u) << 2 | (data & 4u);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turnX = board.latch & TURN_X, turnY = board.latch & TURN_Y;
	arcCanvasStart(&canvas, 0);
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = turnY ? WIDTH - 1 - (y + TOP) : y + TOP;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const across = turnX ? WIDTH - 1 - x : x, column = across >> 3, down = (line + board.objects[OBJECTS + column]) & 0xFF;
			unsigned const at = (down >> 3) << 5 | column;
			dots[y * WIDTH + x] = (uint16_t) (group(board.shades[at]) + hw.tiles.dots[(unsigned) board.map[at] << 6 | (down & 7) << 3 | (across & 7)]);
		}
	}
	for (unsigned i = 0; i < OBJECTS; i += 4) {
		const uint8_t* const o = board.objects + i;
		unsigned const color = group(o[2]);
		uint16_t const pens[4] = { ARC_CLEAR, (uint16_t) (color + 1), (uint16_t) (color + 2), (uint16_t) (color + 3) };
		int const y = 239 - o[0];
		arcDraw(&canvas, &hw.objects, o[1] & 0x3F, pens, !(o[1] & 0x40) == turnX, !(o[1] & 0x80) == turnY, turnX ? 240 - o[3] : o[3], (turnY ? 240 - y : y) - TOP);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.nmi &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "P1", "P2", "SYSTEM" };
	static struct ArcLayout const small = { 8, 8, 2, 0x100, 64, { 0, 0x4000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout large = { 16, 16, 2, 0x40, 256, { 0, 0x4000 }, { 0 }, { 0 } };
	static uint32_t const adds[8] = { 0x210000, 0x470000, 0x970000, 0x2100, 0x4700, 0x9700, 0x47, 0x97 };  // what each bit of a color does
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx1"), *const objects = arcMemory("gfx2"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i & 8) * 8 + (i & 7), large.y[i] = (i & 8) * 16 + (i & 7) * 8;
	}
	if (!program || program->size < 0x8000 || !tiles || tiles->size < 0x1000 || !objects || objects->size < 0x1000 || !proms || proms->size < COLORS
			|| !arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		for (unsigned bit = 0; bit < 8; bit++) {
			hw.colors[i] += proms->data[i] >> bit & 1 ? adds[bit] : 0;
		}
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x8800, 0x8FFF, board.map, board.map);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.shades, board.shades);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 6144000.0 / TICKS_FRAME;
	arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x8800 };
	arcWatched[2] = (struct ArcWork) { board.shades, SHADES, 0x9000 };
	arcWatched[3] = (struct ArcWork) { board.objects, 0x60, 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.5 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next: its interrupt, and sixteen that can't be masked where a row of characters begins
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	for (unsigned i = 1; i <= ASKS; i++) {
		arcZ80Run(&board.cpu, &bus, (int64_t) i * 16 * DOTS_LINE / DOTS_CYCLE);
		if (board.latch & NMIS) {
			board.cpu.nmi |= !board.nmi, board.nmi = 1;
		}
	}
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME / DOTS_CYCLE);
	show();
	memset(sums, 0, 2 * SAMPLES * sizeof(sums[0]));
	for (unsigned n = 0; n < CHIPS; n++) {
		notesTo(n, TICKS_FRAME);
		arcStreamMix(&notes[n], sums, SAMPLES);
		psgFrame(&board.psg[n], TICKS_FRAME / DOTS_STEP);
	}
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, TICKS_FRAME / DOTS_CYCLE);
}

static void mode(void) {
}

const struct ArcBoard skyarmyBoard = { "Shoei's board of 1982", load, unload, power, frame, mode };
