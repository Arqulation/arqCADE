/* Copyright (c) David Haywood, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dgrm/onetwo.cpp (BSD-3-Clause). */

// Barko's board of 1997: a Z80 with one map in 64 colors and nothing else, and a second Z80 with a YM3812 and an MSM6295

#include "onetwo.h"
#include "../oki6295.h"
#include "../tiles.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: of 12 MHz, three to a cycle of either Z80 and to a clock of the YM3812
	BASE_HERTZ = 12000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, HERTZ = 4000000, OKI_HERTZ = 2000000,
	WIDTH = 512, HEIGHT = 256, RAM = 0x2000, MAP = 0x1000, SHADES = 0x80, SOUND_RAM = 0x800, BANK = 0x4000, BANKS = 8, COLORS = 128,
};
enum Port { DSW1, DSW2, P1, P2, SYSTEM, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, okiClock;               // the first is that of both Z80s and of the YM3812
	struct Ym3812 opl;
	struct Oki6295 oki;
	uint8_t ram[RAM], map[MAP], shades[2][SHADES], soundRam[SOUND_RAM];
	uint8_t bank, command, waiting, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	struct ArcTiles tiles;
	struct Oki6295Rom voices;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream fm, said;

// --- The sound ---

static void chipTo(int64_t clock) {
	ym3812To(&board.opl, clock, &fm);
}

static void chipPins(void) {
	board.sound.irq = ym3812Irq(&board.opl);
	board.sound.event = ym3812Next(&board.opl);
}

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voices, arcCycles(&board.okiClock, ticks), &said);
}

static uint64_t soundNow(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void soundEvent(int64_t clock) {
	chipTo(clock);
	chipPins();
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundRead(uint16_t at) {
	return at == 0xF800 ? board.command : 0;
}

static uint8_t soundIn(uint16_t port) {
	uint8_t data = 0;
	switch (port & 0xFF) {
	case 0x00:
		chipTo(arcZ80Now());
		data = ym3812Read(&board.opl, 0);
		chipPins();
		return data;
	case 0x40:
		saidTo(soundNow());
		return oki6295Read(&board.oki);
	default:
		return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x00: case 0x20:
		chipTo(arcZ80Now());
		ym3812Write(&board.opl, port >> 5 & 1, data);
		chipPins();
		break;
	case 0x40:
		saidTo(soundNow());
		oki6295Write(&board.oki, &hw.voices, data);
		break;
	case 0xC0:
		board.waiting = 0;
		break;
	default:
		break;
	}
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	return (at & 0xFE80) == 0xC800 ? board.shades[at >> 8 & 1][at & (SHADES - 1)] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xFE80) == 0xC800) {
		board.shades[at >> 8 & 1][at & (SHADES - 1)] = data;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + board.bank * BANK, NULL);
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	return port < PORTS ? (uint8_t) *hw.port[port] : 0;
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 1:
		arcZ80Run(&board.sound, &soundBus, arcZ80Now());
		board.command = data;
		board.sound.nmi |= !board.waiting;
		board.waiting = 1;
		break;
	case 2:
		board.bank = data & (BANKS - 1);
		bankSet();
		break;
	default:                                       // (0: the watchdog and the coin counters)
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[64];
	const uint8_t* const at = board.map + (row * 64 + column) * 2;
	for (unsigned i = 0; i < 64; i++) {
		pens[i] = (uint16_t) ((at[1] & 0x80u) / 2 + i);
	}
	return (struct ArcCell) { at[0] | (at[1] & 0x7Fu) << 8, pens, false, false };
}

static uint32_t five(unsigned level) {
	return level << 3 | level >> 2;
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, 0, 0, false, false, cell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = board.shades[0][i], high = board.shades[1][i];
		colors[i] = five(low & 31) << 16 | five(high & 31) << 8 | five((low >> 2 & 0x18) | high >> 5);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t okiRest) {
	uint64_t const okiBase = (uint64_t) BASE_HERTZ * oki6295Clocks(false);
	arcClockSet(&board.clock, HERTZ, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, okiBase);
	board.clock.rest = rest % BASE_HERTZ, board.okiClock.rest = okiRest % okiBase;
}

static void stateLoaded(void) {
	clocksSet(board.clock.rest, board.okiClock.rest);
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym3812Loaded(&board.opl);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&said);
	board.bank &= BANKS - 1, board.waiting &= 1, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "P1", "P2", "SYSTEM" };
	enum { THIRD = 0x80000 * 8 };
	static struct ArcLayout const layout = { 8, 8, 6, 0x8000, 128, { 2 * THIRD, 2 * THIRD + 4, 0, 4, THIRD, THIRD + 4 }, { 0, 1, 2, 3, 64, 65, 66, 67 },
		{ 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory("gfx1"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < BANKS * BANK || !sound || sound->size < 0x6000 || !tiles || tiles->size < 0x180000 || !voices || voices->size < 0x40000
			|| !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data;
	hw.voices = (struct Oki6295Rom) { voices->data, 0x40000, 0 };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xD000, 0xDFFF, board.map, board.map);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x5FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xF000, 0xF7FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.shades[0], SHADES, 0xC800 };
	arcWatched[3] = (struct ArcWork) { board.shades[1], SHADES, 0xC900 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	ym3812Power(&board.opl);
	oki6295Power(&board.oki, false);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 1);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(false), arcOutput.soundRate, 16);
	bankSet();
	chipPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const cycles = arcCycles(&board.clock, TICKS_FRAME);
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, cycles);
	arcZ80Run(&board.sound, &soundBus, cycles);
	show();
	chipTo(cycles);
	saidTo(TICKS_FRAME);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	arcClockFrame(&board.clock, TICKS_FRAME);
	arcZ80Frame(&board.cpu, cycles);
	arcZ80Frame(&board.sound, cycles);
	ym3812Frame(&board.opl, cycles);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard onetwoBoard = { "Barko's board of 1997", load, unload, power, frame, mode };
