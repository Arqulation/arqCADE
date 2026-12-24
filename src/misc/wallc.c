/* Copyright (c) Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's midcoin/wallc.cpp (GPL-2.0-or-later). */

// Midcoin's board of 1984, and the poker games that were made on it: a Z80, one map and an AY-3-8912. A dial goes through a converter of analog levels.

#include "wallc.h"
#include "../adc0804.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 61440000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, TICKS_STEP = BASE_HERTZ / (1536000 / PSG_CLOCKS), STEPS_SAMPLE = 4, SAMPLES = 800,
	ADC_HERTZ = 640000, WIDTH = 256, HEIGHT = 256, RAM = 0x400, MAP = 0x400, COLORS = 32, TILES = 0x1000 / 8,
};
enum Port { DSW1, SECOND, THIRD, FOURTH, DSW2, PORTS };  // the first four at B000 to B300; the ball game's second is its dial
enum Picture { UPPER, CARDS, SIDEWAYS };               // which tiles are seen: always the upper half, or cards in the middle; or the map lies in rows
static struct Machine {
	const char* name;
	uint32_t hertz;
	enum Picture picture;
	bool dial;
	double gain;
} const machines[] = {
	{ "wallc", 3072000, UPPER, true, 0.30 },
	{ "wallca", 3000000, UPPER, true, 0.30 },
	{ "unkitpkr", 3072000, CARDS, false, 0.50 },
	{ "sidampkr", 3072000, SIDEWAYS, false, 0.50 },
	{ "sidampkra", 3072000, UPPER, false, 0.50 },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Psg psg;
	struct Adc0804 adc;
	uint8_t ram[RAM], map[MAP];
	uint8_t accounts;                              // the operator's pages are shown
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* is;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream notes;

static uint8_t switches(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[DSW2];
}

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE, .in = switches };

static void notesTo(uint64_t ticks) {
	psgTo(&board.psg, &wiring, (int64_t) (ticks / TICKS_STEP), &notes);
}

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xB000 && at < 0xB400 && !(at & 0xFF)) {
		unsigned const n = at >> 8 & 3;
		return hw.is->dial && n & 1 ? 0 : (uint8_t) *hw.port[n];
	} else if (at == 0xB400 && hw.is->dial) {
		int64_t const ticks = (int64_t) now();
		adc0804To(&board.adc, ticks, (uint8_t) *hw.port[SECOND]);
		uint8_t const data = adc0804Read(&board.adc);
		adc0804Start(&board.adc, ticks, BASE_HERTZ / ADC_HERTZ * ADC0804_CLOCKS);
		return data;
	}
	return at == 0xB600 ? psgRead(&board.psg, &wiring) : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xB200 && hw.is->picture == CARDS) {
		board.accounts = data & 1;
	} else if (at == 0xB500) {
		psgAddress(&board.psg, data);
	} else if (at == 0xB600) {
		notesTo(now());
		psgWrite(&board.psg, &wiring, data);
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[8];
	unsigned const at = hw.is->picture == SIDEWAYS ? row * 32 + column : column * 32 + 31 - row;
	bool const cards = hw.is->picture == CARDS && !board.accounts && (at & 0x18) == 8;
	for (unsigned i = 0; i < 8; i++) {
		pens[i] = (uint16_t) (i + (hw.is->picture == SIDEWAYS ? 0 : 8));
	}
	return (struct ArcCell) { board.map[at] | (cards ? 0 : 0x100u), pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, cell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clockSet(uint64_t rest) {
	arcClockSet(&board.clock, hw.is->hertz, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet(board.clock.rest);
	arcZ80Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.accounts &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t mixed(uint8_t value, const uint8_t from[8]) {  // its bits in another order: the first of `from` becomes the highest
	unsigned made = 0;
	for (unsigned i = 0; i < 8; i++) {
		made = made << 1 | (value >> from[i] & 1);
	}
	return (uint8_t) made;
}

// Each maker had a way of its own to keep others from reading the program.
static void unscramble(uint8_t* rom) {
	static uint8_t const first[8] = { 4, 2, 6, 0, 7, 1, 3, 5 }, second[2][8] = { { 0, 2, 3, 6, 1, 5, 7, 4 }, { 4, 7, 1, 3, 2, 0, 5, 6 } };
	static uint8_t const poker[8][8] = { { 7, 3, 5, 2, 6, 4, 1, 0 }, { 4, 6, 2, 5, 3, 7, 1, 0 }, { 2, 4, 6, 3, 7, 5, 1, 0 }, { 6, 2, 4, 7, 5, 3, 1, 0 },
		{ 7, 3, 5, 2, 6, 4, 1, 0 }, { 5, 7, 3, 6, 4, 2, 1, 0 }, { 3, 5, 7, 4, 2, 6, 1, 0 }, { 6, 2, 4, 7, 5, 3, 1, 0 } };
	static uint8_t const turns[8][2] = { { 0x03, 0xAF }, { 0x77, 0x77 }, { 0x5F, 0x5F }, { 0xD7, 0xD7 }, { 0x03, 0xAF }, { 0xEB, 0xEB }, { 0x03, 0xBB }, { 0xD7, 0xD7 } };
	const char* const init = arcGame.set->init;
	if (!strcmp(init, "sidam")) {
		for (unsigned i = 0; i < 0x2000; i++) {
			unsigned const way = (i >> 1 & 1) | (i >> 2 & 2) | (i >> 4 & 4);
			rom[i] = mixed(rom[i] ^ turns[way][rom[i] >> 6 & 1], poker[way]);
		}
	} else if (!strcmp(init, "wallc") || !strcmp(init, "wallca")) {
		for (unsigned i = 0; i < 0x4000; i++) {
			unsigned const way = i >> 8 & 1;
			rom[i] = init[5] ? mixed(rom[i] ^ (way ? 0x4A : 0xA5), second[way]) : mixed(rom[i] ^ 0xAA, first);
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "DSW1", "IN1", "IN2", "IN3", "DSW2" }, { "DSW1", "DIAL", "SYSTEM", NULL, "DSW2" } };
	static struct ArcLayout const layout = { 8, 8, 3, 0x200, 64, { 0, 0x8000, 0x10000 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx1");
	const struct ArcMemory* const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = strcmp(machines[i].name, arcGame.set->machine) ? hw.is : &machines[i];
	}
	bool fine = hw.is && program && program->size >= 0x8000 && tiles && tiles->size >= 3 * 8 * TILES && proms && proms->size >= COLORS;
	if (fine && hw.is->picture == CARDS) {         // two pairs of its address lines are crossed
		for (uint8_t* part = tiles->data; part < tiles->data + 3 * 8 * TILES; part += 0x400) {
			uint8_t was[0x400];
			memcpy(was, part, sizeof(was));
			for (unsigned i = 0; i < sizeof(was); i++) {
				part[i] = was[(i & 0x3F) | (i & 0x280) >> 1 | (i & 0x140) << 1];
			}
		}
	}
	if (!fine || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	unscramble(program->data);
	for (unsigned i = 0; i < PORTS; i++) {
		const char* const tag = tags[hw.is->dial][i];
		hw.port[i] = tag ? arcPort(tag) : NULL;
	}
	uint32_t const other = hw.is->dial ? 330 : 470;
	struct ArcWire const wires[3] = { { 2, { other, 220 }, other, 0 }, { 2, { other, 220 }, other, 0 }, { 3, { 655, other, 220 }, other, 875 } };
	uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		unsigned const red = (bits >> 6 & 1) | (bits >> 4 & 2), green = (bits >> 3 & 1) | (bits >> 1 & 2), blue = bits >> 7 | (bits & 2) | (bits & 1) << 2;
		hw.colors[i] = (uint32_t) levels[0][red] << 16 | (uint32_t) levels[1][green] << 8 | levels[2][blue];
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	for (unsigned at = 0x8000; at < 0x9000; at += MAP) {
		arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + MAP - 1), board.map, board.map);
	}
	arcZ80Map(&bus, 0xA000, 0xA3FF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xA000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet(0);
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	psgPower(&board.psg);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, hw.is->gain * 0.5);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	if (hw.is->dial) {
		adc0804To(&board.adc, TICKS_FRAME, (uint8_t) *hw.port[SECOND]);
		board.adc.done -= board.adc.busy ? TICKS_FRAME : board.adc.done;
	}
	show();
	notesTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	psgFrame(&board.psg, TICKS_FRAME / TICKS_STEP);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard wallcBoard = { "Midcoin's board of 1984", load, unload, power, frame, mode };
