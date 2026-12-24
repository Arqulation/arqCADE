/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/pkscram.cpp (BSD-3-Clause). */

// Cosmo's medal game of 1993: a 68000 at 8 MHz, three maps of tiles over one another and a YM2203, whose timers ask the 68000 themselves

#include "pkscram.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, LINES = 256, TICKS_LINE = 5000, TICKS_FRAME = LINES * TICKS_LINE, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 8000000, FM_HERTZ = 3000000,
	WIDTH = 256, HEIGHT = 192, PLACES = 0x80000, KEPT = 0x100, RAM = 0x7000, MAP = 0x1000, COLORS = 0x800,
	FRONT = 0x3000, MIDDLE = 0x4000, BACK = 0x5000,  // the three maps in the RAM, which begins at 041000
};
enum Out { ASKS_FM = 0x10, ASKS_BLANK = 0x2000 };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, fmClock;
	struct Ym2203 opn;
	uint16_t ram[RAM / 2], shades[COLORS];
	uint16_t out;
	uint8_t blank;                                 // the blank asks: from its start, for a line at most
	uint8_t late;
	uint8_t fmAsked, fmLine;                       // what the chip asked for last, and what the processor is told of it
	uint8_t spare[2];
} board;
static uint16_t kept[KEPT / 2];
static struct {
	const uint32_t *switches, *buttons;
	struct ArcTiles tiles;
} hw;
static struct Arc68kBus bus;
static struct ArcStream fm, psg;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void chipTo(uint64_t ticks) {
	ym2203To(&board.opn, arcCycles(&board.fmClock, ticks), &fm, &psg);
}

// (MAME looks at the output port only when the chip's line changes, so what the chip asks for while it is masked is lost there)
static void levelsSet(void) {
	uint8_t const asks = ym2203Irq(&board.opn) != 0, masked = !(board.out & ASKS_FM);
	if (!arcMameLike) {
		board.fmLine = asks && !masked;
	} else if (asks != board.fmAsked && !masked) {
		board.fmLine = asks;
	}
	board.fmAsked = asks;
	arc68kIrq(&board.cpu, board.fmLine ? 2 : board.blank && board.out & ASKS_BLANK ? 1 : 0);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	at &= PLACES - 2;
	if (at - 0x40000 < KEPT) {
		return kept[(at - 0x40000) / 2];
	}
	switch (at) {
	case 0x49000: return (uint16_t) *hw.switches;
	case 0x49004: return (uint16_t) *hw.buttons;
	case 0x4900C: case 0x4900E:
		if (mask & 0xFF) {
			chipTo(now());
			return ym2203Read(&board.opn, at >> 1 & 1, arcCycles(&board.fmClock, now()));
		}
		return 0;
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= PLACES - 2, data &= mask;
	if (at - 0x40000 < KEPT) {
		uint16_t* const to = &kept[(at - 0x40000) / 2];
		*to = (uint16_t) ((*to & ~mask) | data);
	} else if (at == 0x49008) {                    // (the rest of it: the hopper, coins' counters and lamps)
		board.out = data;
		board.blank &= (data & ASKS_BLANK) != 0;
		levelsSet();
	} else if ((at | 2) == 0x4900E && mask & 0xFF) {
		chipTo(now());
		ym2203Write(&board.opn, at >> 1 & 1, (uint8_t) data, arcCycles(&board.fmClock, now()));
		levelsSet();
		arc68kStop();                              // (its timers may have changed)
	}
}

// --- The picture ---

static unsigned shown;                             // the map that is drawn: where it is in the RAM

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint16_t* const at = board.ram + shown / 2 + (row * 32 + column) * 2;
	unsigned const from = (at[1] & 0x7F) * 16;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i == 15 && shown != BACK ? ARC_CLEAR : (uint16_t) (from + i);
	}
	return (struct ArcCell) { at[0], pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	for (shown = BACK; shown >= FRONT; shown -= MAP) {
		arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, cell);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest, fmRest = board.fmClock.rest;
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.fmClock, FM_HERTZ, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ, board.fmClock.rest = fmRest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	board.blank &= 1, board.late &= 1, board.fmAsked &= 1, board.fmLine &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static struct ArcLayout const layout = {
		8, 8, 4, 0, 256, { 0, 1, 2, 3 }, { 12, 8, 4, 0, 28, 24, 20, 16 }, { 0, 32, 64, 96, 128, 160, 192, 224 },
	};
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x20000 || !arcTilesLoad(&hw.tiles, arcMemory("gfx1"), &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.switches = arcPort("DSW"), hw.buttons = arcPort("INPUTS");
	arcWordsToHost(program->data, program->size);
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { (uint8_t*) kept, sizeof(kept) };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	for (uint32_t at = 0; at < 0x1000000; at += PLACES) {
		arc68kMap(&bus, at, at + 0x1FFFF, program->data, NULL);
		arc68kMap(&bus, at + 0x41000, at + 0x41000 + RAM - 1, board.ram, board.ram);
		arc68kMap(&bus, at + 0x48000, at + 0x48FFF, board.shades, board.shades);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) FM_HERTZ / YM2203_PSG;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, FRONT, 0x41000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.ram + FRONT, 3 * MAP, 0x44000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x48000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	ym2203Power(&board.opn);
	arcStreamSet(&fm, (double) FM_HERTZ / YM2203_FM, arcOutput.soundRate, 0.60);
	arcStreamSet(&psg, arcOutput.soundRate, arcOutput.soundRate, 0.60);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void runTo(uint64_t end) {
	int64_t const until = arcCycles(&board.clock, end);
	while (board.cpu.clock < until) {
		int64_t const timer = ym2203Next(&board.opn);
		uint64_t const at = timer == INT64_MAX ? end : arcTicks(&board.fmClock, timer);
		int64_t const stop = at < end ? arcCycleFrom(&board.clock, at) : until;
		arc68kRun(&board.cpu, &bus, stop < until ? stop : until);
		chipTo(arcTicks(&board.clock, board.cpu.clock));
		levelsSet();
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.blank = !board.late, board.late = 0;
	levelsSet();
	runTo(TICKS_LINE);
	board.blank = 0;
	levelsSet();
	runTo(TICKS_FRAME);
	show();
	chipTo(TICKS_FRAME);
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	ym2203Frame(&board.opn, arcClockFrame(&board.fmClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard pkscramBoard = { "Cosmo's board of 1993", load, unload, power, frame, mode };
