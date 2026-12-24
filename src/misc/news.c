/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/news.cpp (BSD-3-Clause). */

// Poby's board of 1993: a Z80, two maps that stay where they are, and an MSM6295

#include "news.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, CPU_HERTZ = 8000000, OKI_HERTZ = 1056000, MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES,
	WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x2000, MAP = 0x800, SHADES = 0x200, COLORS = 256,
};
enum Port { DSW, INPUTS, PORTS };
enum Layer { FRONT, BACK, LAYERS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, okiClock;
	struct Oki6295 oki;
	uint8_t ram[RAM], map[LAYERS][MAP], shades[SHADES];
	uint8_t picture;                               // what the back map's last 512 characters are
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles;
	struct Oki6295Rom voices;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream said;

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voices, arcCycles(&board.okiClock, ticks), &said);
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xC000: return (uint8_t) *hw.port[DSW];
	case 0xC001: return (uint8_t) *hw.port[INPUTS];
	case 0xC002:
		saidTo(arcTicks(&board.clock, arcZ80Now()));
		return oki6295Read(&board.oki);
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xC002) {
		saidTo(arcTicks(&board.clock, arcZ80Now()));
		oki6295Write(&board.oki, &hw.voices, data);
	} else if (at == 0xC003) {
		board.picture = data;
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

static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint8_t* const at = board.map[layer] + (row * 32 + column) * 2;
	unsigned tile = (at[0] & 15u) << 8 | at[1];
	if (layer == BACK && (tile & 0xE00) == 0xE00) {
		tile = (tile & 0x1FF) | (unsigned) board.picture << 9;
	}
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = layer == FRONT && !i ? ARC_CLEAR : (uint16_t) ((at[0] & 0xF0) + i);
	}
	return (struct ArcCell) { tile, pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, backCell);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, frontCell);
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const high = board.shades[2 * i], low = board.shades[2 * i + 1];
		colors[i] = ((high & 15u) << 16 | (low & 0xF0u) << 4 | (low & 15u)) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t okiRest) {
	uint64_t const okiBase = (uint64_t) BASE_HERTZ * oki6295Clocks(true);
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, okiBase);
	board.clock.rest = rest % BASE_HERTZ, board.okiClock.rest = okiRest % okiBase;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.okiClock.rest);
	arcZ80Loaded(&board.cpu);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&said);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "INPUTS" };
	static struct ArcLayout const layout = { 8, 8, 4, 0x4000, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("tiles"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !tiles || tiles->size < 0x80000 || !voices || voices->size < 0x40000 || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.voices = (struct Oki6295Rom) { voices->data, 0x40000, 0 };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.map[FRONT], board.map[FRONT]);
	arcZ80Map(&bus, 0x8800, 0x8FFF, board.map[BACK], board.map[BACK]);
	arcZ80Map(&bus, 0x9000, 0x91FF, board.shades, board.shades);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map[FRONT], MAP, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.map[BACK], MAP, 0x8800 };
	arcWatched[3] = (struct ArcWork) { board.shades, SHADES, 0x9000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	arcZ80Power(&board.cpu);
	oki6295Power(&board.oki, true);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(true), MIX_HERTZ, 16);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	saidTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&said, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard newsBoard = { "Poby's board of 1993", load, unload, power, frame, mode };
