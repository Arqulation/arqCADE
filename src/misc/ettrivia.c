/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/ettrivia.cpp (BSD-3-Clause). */

// Enerdyne's board of 1985 for quiz games: a Z80 with its questions in ROMs that it reads as ports, two fixed maps of characters, and three AY-3-8912s
// that it only gets to through a latch and the lines that a second latch pulls.

#include "ettrivia.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 6000000, CPU_HERTZ = 2952000, STEP_HERTZ = 1500000 / PSG_CLOCKS, STEPS = 3, MIX_HERTZ = STEP_HERTZ / STEPS, TICKS_FRAME = BASE_HERTZ / 60,
	WIDTH = 256, HEIGHT = 224, RAM = 0x800, MAP = 0x800, CHIPS = 3, QUESTIONS = 0x40000, COLORS = 256,
};
enum Port { COIN, IN0, IN1, PORTS };
enum Layer { FRONT, BACK, LAYERS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t map[LAYERS][MAP];
	uint8_t control;                              // 01 the picture is turned, 06 its colors, 04 and its tiles too, 18 the questions' bank
	uint8_t given, taken, lines;                  // what is in the latch, what a chip said, and the lines between them
	uint8_t late;
	uint8_t coin;                                 // the slot's switch at the last blank
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* questions;
	struct ArcTiles tiles[LAYERS];
	uint32_t colors[COLORS];
} hw;
static uint8_t kept[RAM];                         // the work RAM has a battery
static struct ArcZ80Bus bus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static uint8_t secondPins(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[IN1];
}

static uint8_t thirdPins(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[IN0];
}

static struct PsgWiring const wiring[CHIPS] = { { .steps = STEPS }, { .steps = STEPS, .in = secondPins }, { .steps = STEPS, .in = thirdPins } };

static void notesTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

// The lines go to what a chip should do and back again; it is done as they do.
static void linesTo(uint8_t lines) {
	static const uint8_t reads[CHIPS] = { 0xC4, 0x94, 0x86 }, chooses[CHIPS] = { 0xE0, 0x98, 0x83 }, writes[CHIPS] = { 0xA0, 0x88, 0x81 };
	uint64_t const at = arcTicks(&board.clock, arcZ80Now());
	for (unsigned n = 0; n < CHIPS; n++) {
		if (lines == reads[n]) {
			notesTo(n, at);
			board.taken = psgRead(&board.psg[n], &wiring[n]);
		} else if (lines == 0x80 && board.lines == chooses[n]) {
			psgAddress(&board.psg[n], board.given);
		} else if (lines == 0x80 && board.lines == writes[n]) {
			notesTo(n, at);
			psgWrite(&board.psg[n], &wiring[n], board.given);
		}
	}
	board.lines = lines;
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	return at != 0xB000 ? 0 : board.lines ? board.taken : board.given;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x9000) {                           // (bit 7: the coin counter)
		board.control = data;
	} else if (at == 0xB000) {
		board.given = data;
	} else if (at == 0xB800) {
		linesTo(data);
	}
}

static uint8_t in(uint16_t port) {
	return hw.questions[(board.control >> 3 & 3) << 16 | port];
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const code = board.map[layer][row * 64 + column], color = (layer == FRONT ? 128 : 0) + ((code >> 5) + (board.control >> 1 & 3) * 8) * 4;
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = (uint16_t) (color + i);
	}
	pens[0] = layer == FRONT ? ARC_CLEAR : pens[0];
	return (struct ArcCell) { code + (board.control >> 2 & 1) * 0x100u, pens, false, false };
}

static struct ArcCell front(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell back(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.control & 1;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles[BACK], 64, 32, 0, 0, turned, turned, back);
	arcMap(&canvas, &hw.tiles[FRONT], 64, 32, 0, 0, turned, turned, front);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.clock.hertz = CPU_HERTZ, board.stepClock.hertz = STEP_HERTZ, board.clock.base = board.stepClock.base = BASE_HERTZ;
	board.clock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.late &= 1, board.coin &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles[FRONT]);
	arcTilesFree(&hw.tiles[BACK]);
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(const uint8_t* prom) {
	static const uint8_t place[8] = { 3, 4, 0, 1, 2, 6, 7, 5 };  // where bits 0 to 7 of a color's number have it in the PROMs
	static struct ArcWire const wires[3] = { { 2, { 270, 130 }, 0, 0 }, { 2, { 270, 130 }, 0, 0 }, { 2, { 270, 130 }, 0, 0 } };
	uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned at = 0;
		for (unsigned bit = 0; bit < 8; bit++) {
			at |= (i >> bit & 1) << place[bit];
		}
		unsigned const low = prom[at], high = prom[COLORS + at];
		hw.colors[i] = (uint32_t) levels[0][(low & 1) | (high & 1) << 1] << 16 | (uint32_t) levels[1][(low >> 2 & 1) | (high >> 1 & 2)] << 8
			| levels[2][(low >> 1 & 1) | (high & 2)];
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "COIN", "IN0", "IN1" };
	static struct ArcLayout const layout = { 8, 8, 2, 512, 64, { 0x8000, 0 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const questions = arcMemory("questions"), *const proms = arcMemory("proms");
	const struct ArcMemory *const first = arcMemory("fgchars"), *const second = arcMemory("bgchars");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !questions || questions->size < QUESTIONS || !proms || proms->size < 2 * COLORS || !first || first->size < 0x2000
			|| !second || second->size < 0x2000 || !arcTilesLoad(&hw.tiles[FRONT], first, &layout) || !arcTilesLoad(&hw.tiles[BACK], second, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.questions = questions->data;
	colorsLoad(proms->data);
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, kept, kept);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.map[FRONT], board.map[FRONT]);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.map[BACK], board.map[BACK]);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { kept, sizeof(kept), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.map[FRONT], MAP, 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.map[BACK], MAP, 0xE000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&notes[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], MIX_HERTZ, MIX_HERTZ, 0.25 * 0.5);
	}
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.stepClock, STEP_HERTZ, BASE_HERTZ);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. A coin makes the blank's interrupt one that can't be masked.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint8_t const coin = *hw.port[COIN] & 1;
	if (!board.late) {
		if (coin && !board.coin) {
			board.cpu.nmi = 1;
		} else {
			board.cpu.irq = 1;
		}
	}
	board.late = 0, board.coin = coin;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	for (unsigned i = 0; i < CHIPS; i++) {
		notesTo(i, TICKS_FRAME);
	}
	unsigned const n = notes[0].count ? notes[0].count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgFrame(&board.psg[i], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard ettriviaBoard = { "Enerdyne's quiz board", load, unload, power, frame, mode };
