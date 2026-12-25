/* Copyright (c) Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/xorworld.cpp (BSD-3-Clause). */

// Gaelco's board of 1990: a 68000, a map of 32 by 32 tiles, 32 objects, colors out of three PROMs, and a SAA1099.

#include "xorworld.h"
#include "../eeprom.h"
#include "../saa1099.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 2000000, FRAMES = 60, CPU_HERTZ = 10000000, SOUND_HERTZ = 8000000,
	ASKS = 3,                                              // of the regular interrupt, to a frame
	WIDTH = 256, TOP = 16, HEIGHT = 224, COLORS = 256, PROGRAM = 0x20000,
	RAM = 0x2000, OBJECTS = 0x400, ANSWERED = 0x440,       // words: the map, the objects, and where the program answers the interrupts
	BLANK = 1, REGULAR = 2,
};
enum { P1, P2, DSW, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, soundClock;
	struct Saa1099 saa;
	uint16_t ram[RAM];
	uint8_t asked;                                         // which of its two interrupts wait
	uint8_t lines;                                         // a latch's eight: three of them go to the EEPROM
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t colors[COLORS];
	struct ArcTiles tiles, objects;
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus;
static struct ArcStream notes;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() / (TICKS_FRAME * FRAMES / 1000000));
}

static void soundTo(uint64_t ticks) {
	saa1099To(&board.saa, arcCycles(&board.soundClock, ticks), true, &notes);
}

// --- The 68000's bus ---

static void irqSet(void) {
	arc68kIrq(&board.cpu, board.asked & REGULAR ? 6 : board.asked & BLANK ? 2 : 0);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	switch (at & 0xFFFFFE) {
	case 0x200000: return (uint16_t) *hw.port[P1];
	case 0x400000: return (uint16_t) *hw.port[P2];
	case 0x600000: return (uint16_t) ((*hw.port[DSW] & ~0x10u) | (eepromOut(&eeprom, microseconds()) ? 0x10u : 0));
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= 0xFFC000) {
		unsigned const word = (at - 0xFFC000) / 2;
		if ((word & ~1u) == ANSWERED) {
			board.asked &= (uint8_t) ~(word & 1 ? REGULAR : BLANK);
			irqSet();
		} else {
			board.ram[word] = (uint16_t) ((board.ram[word] & ~mask) | (data & mask));
		}
	} else if ((at & ~2u) == 0x800000 && mask & 0xFF) {
		soundTo(now());
		saa1099Write(&board.saa, at >> 1 & 1, (uint8_t) data);
	} else if ((at & ~14u) == 0xA00000 && mask & 0xFF) {
		unsigned const n = at >> 1 & 7;
		board.lines = (uint8_t) ((board.lines & ~(1u << n)) | (data & 1u) << n);
		eepromSet(&eeprom, board.lines & 0x10, board.lines & 0x20, board.lines & 0x40, microseconds());
	}
}

// --- The picture ---

static const uint16_t* pensOf(unsigned color, bool clear) {
	static uint16_t pens[16];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i || !clear ? (uint16_t) (color << 4 | i) : ARC_CLEAR;
	}
	return pens;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const data = board.ram[row * 32 + column];
	return (struct ArcCell) { data & 0xFFF, pensOf(data >> 12, false), false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
	for (unsigned i = 0; i < 64; i += 2) {
		const uint16_t* const o = board.ram + OBJECTS + i;
		arcDraw(&canvas, &hw.objects, o[1] >> 2 & 0x3FF, pensOf(o[1] >> 12, true), false, false, o[0] & 0xFF, 240 - (o[0] >> 8) - TOP);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, CPU_HERTZ, TICKS_FRAME * FRAMES);
	arcClockRate(&board.soundClock, SOUND_HERTZ / SAA1099_SAMPLE, TICKS_FRAME * FRAMES);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	saa1099Loaded(&board.saa);
	arcStreamLoaded(&notes);
	board.asked &= BLANK | REGULAR, board.late &= 1;
	irqSet();
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// A guard spoils the game from the sixth level on, in a way that nobody has found out. MAME's way around it: a routine that clears what it leaves.
static void guardLeftOut(uint16_t* program) {
	static uint16_t const routine[] = {
		0x4239, 0x00FF, 0xE196, 0x4239, 0x00FF, 0xE197, 0x4239, 0x00FF, 0xE0BC, 0x41F9, 0x00FF, 0xCFCE, 0x3E3C, 0x000F, 0x4218, 0x51CF, 0xFFFC, 0x4E75, 0x31FF,
	};
	memcpy(program + 0x1390 / 2, routine, sizeof(routine));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	enum { HALF = 0x10000 * 8 };
	struct ArcLayout tiles = { 8, 8, 4, 0x1000, 128, { HALF, HALF + 4, 0, 4 }, { 0 }, { 0 } };
	struct ArcLayout objects = { 16, 16, 4, 0x400, 512, { HALF, HALF + 4, 0, 4 }, { 0 }, { 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const gfx = arcMemory("gfx"), *const proms = arcMemory("proms");
	for (unsigned i = 0; i < 16; i++) {
		tiles.x[i & 7] = (i & 3) + (i & 4) * 2, tiles.y[i & 7] = (i & 7) * 16;
		objects.x[i] = (i & 3) + (i & 4) * 2 + (i & 8) * 32, objects.y[i] = i * 16;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < PROGRAM || !gfx || gfx->size < 0x20000 || !proms || proms->size < 3 * COLORS || !arcTilesLoad(&hw.tiles, gfx, &tiles)
			|| !arcTilesLoad(&hw.objects, gfx, &objects)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 3 * COLORS; i++) {
		unsigned const raw = proms->data[i];
		hw.colors[i % COLORS] |= ((raw & 1) * 0x0E + (raw >> 1 & 1) * 0x1E + (raw >> 2 & 1) * 0x44 + (raw >> 3 & 1) * 0x8F) << (2 - i / COLORS) * 8;
	}
	arcWordsToHost(program->data, program->size);
	guardLeftOut((uint16_t*) program->data);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0, PROGRAM - 1, program->data, NULL);
	arc68kMap(&bus, 0xFFC000, 0xFFCFFF, board.ram, NULL);  // (its answers to the interrupts are among this)
	arc68kMap(&bus, 0xFFD000, 0xFFFFFF, board.ram + 0x800, board.ram + 0x800);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) SOUND_HERTZ / SAA1099_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) (board.ram + ANSWERED + 2), 2 * (RAM - ANSWERED - 2), 0xFFC884 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.ram, 2 * OBJECTS, 0xFFC000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (board.ram + OBJECTS), 0x80, 0xFFC800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, sizeof(eeprom), eepromStateLoaded);
	arcStreamPart(&notes);
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	saa1099Power(&board.saa);
	eepromPower(&eeprom, EEPROM_WORDS);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0 / SAA1099_CHANNELS);
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                              // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	for (unsigned part = 0; part < ASKS; part++) {
		if (!board.late) {
			board.asked |= part ? REGULAR : REGULAR | BLANK;
			irqSet();
		}
		board.late = 0;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) TICKS_FRAME * (part + 1) / ASKS));
	}
	show();
	soundTo(TICKS_FRAME);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	saa1099Frame(&board.saa, arcClockFrame(&board.soundClock, TICKS_FRAME));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	eepromFrame(&eeprom, 1000000 / FRAMES);
}

static void mode(void) {
}

const struct ArcBoard xorworldBoard = { "Gaelco's board of 1990", load, unload, power, frame, mode };
