/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/jollyjgr.cpp (BSD-3-Clause). */

// Taito's boards of 1981: a Z80 and a PSG, characters whose columns move by themselves and 16 objects, as Namco's boards of the time had them, and
// a picture of dots in eight colors. The older of the two games has shots too, which are four dots each.

#include "jollyjgr.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18000000, LINE_TICKS = 384 * 3, LINES = 264, TICKS_FRAME = LINES * LINE_TICKS, CPU_HERTZ = BASE_HERTZ / 6,
	PSG_HERTZ = 3579545, STEPS = 4, PSG_DIVIDER = 2 * PSG_CLOCKS,  // (its crystal is halved)
	WIDTH = 256, TOP = 16, HEIGHT = 224, SETS = 8, COLORS = 32, HUES = COLORS + 8,
	RAM = 0x800, TEXT = 0x400, LISTS = 0x400, OBJECTS = 0x40, SHOTS = 0xA0, PLANE = 0x2000, PLANES = 3,
};
enum Port { DSW1, DSW2, INPUTS, SYSTEM, PORTS };
enum Look { TURN_X = 1, TURN_Y = 2, BEHIND = 4, OTHER_SET = 0x20, NO_DOTS = 0x40, ASKS = 0x80 };  // 8FFC; BEHIND: the dots are behind the characters

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	uint8_t ram[RAM], text[TEXT], lists[LISTS], planes[PLANES * PLANE];
	uint8_t look, asked, late, coins;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles characters[2], objects;
	uint16_t pens[SETS][4];
	uint32_t colors[HUES];
	bool shots;
} hw;
static struct ArcZ80Bus bus;
static struct PsgWiring wiring;
static struct ArcStream notes;

// --- The sound ---

static void psgTicks(uint64_t ticks) {
	psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, ticks), &notes);
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0x8FF8: return (uint8_t) *hw.port[DSW1];
	case 0x8FF9: return (uint8_t) *hw.port[INPUTS];
	case 0x8FFA: return (uint8_t) *hw.port[SYSTEM];
	case 0x8FFF: return (uint8_t) *hw.port[DSW2];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x8FF8:
		psgAddress(&board.psg, data);
		break;
	case 0x8FFA:
		psgTicks(arcTicks(&board.clock, arcZ80Now()));
		psgWrite(&board.psg, &wiring, data);
		break;
	case 0x8FFC:
		board.look = data;
		board.asked = board.asked && data & ASKS;
		break;
	case 0x8FFD:
		board.coins = data & 1;
		arcCoinLocks(3, board.coins ? 3 : 0);
		break;
	default:
		break;
	}
}

// --- The picture ---

static void picture(uint16_t* dots) {
	// (Its first byte is the dots at the right end of the lowest line.)
	bool const turnX = board.look & TURN_X, turnY = board.look & TURN_Y;
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint8_t* const from = board.planes + (turnY ? y + TOP : 255 - TOP - y) * 32;
		for (unsigned column = 0; column < 32; column++) {
			unsigned const reds = from[column], greens = from[PLANE + column], blues = from[2 * PLANE + column];
			uint16_t* const to = dots + y * WIDTH + (turnX ? column : 31 - column) * 8;
			for (unsigned i = 0; reds | greens | blues && i < 8; i++) {
				unsigned const hue = (reds >> i & 1) | (greens >> i & 1) << 1 | (blues >> i & 1) << 2;
				if (hue) {
					to[turnX ? i : 7 - i] = (uint16_t) (COLORS + hue);
				}
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turnX = board.look & TURN_X, turnY = board.look & TURN_Y;
	arcCanvasStart(&canvas, COLORS);
	if (board.look & BEHIND && !(board.look & NO_DOTS)) {
		picture(dots);
	}
	const struct ArcTiles* const set = &hw.characters[board.look & OTHER_SET ? 1 : 0];
	for (unsigned column = 0; column < 32; column++) {
		unsigned const from = TOP + board.lists[column * 2];
		const uint16_t* const pens = hw.pens[board.lists[column * 2 + 1] & (SETS - 1)];
		for (int at = -(int) (from & 7), row = (int) (from >> 3); at < HEIGHT; at += 8, row++) {
			arcDraw(&canvas, set, board.text[((unsigned) row & 31) * 32 + column], pens, turnX, turnY, (int) (turnX ? 31 - column : column) * 8,
				turnY ? HEIGHT - 8 - at : at);
		}
	}
	if (!(board.look & (BEHIND | NO_DOTS))) {
		picture(dots);
	}
	for (unsigned i = 0; i < 0x40; i += 4) {
		const uint8_t* const o = board.lists + OBJECTS + i;
		int const x = turnX ? 239 - o[3] : o[3] + 1, y = (turnY ? o[0] : 240 - o[0]) + (i < 12);  // (the first three are a line lower)
		arcDraw(&canvas, &hw.objects, o[1] & 0x3F, hw.pens[o[2] & (SETS - 1)], !(o[1] & 0x40) == turnX, !(o[1] & 0x80) == turnY, x, y - TOP);
	}
	for (unsigned i = 0; hw.shots && i < 0x10; i += 2) {  // (what they look like is a guess: as on Namco's boards; two are the player's)
		const uint8_t* const shot = board.lists + SHOTS + i;
		unsigned const y = turnY ? shot[0] : shot[0] ^ 0xFFu, right = (uint8_t) (~shot[1] + (turnX ? 8 : 0));
		for (unsigned n = 4; n && y >= TOP && y < TOP + HEIGHT; n--) {
			if (right >= n) {
				dots[(y - TOP) * WIDTH + right - n] = COLORS + (i < 4 ? 7 : 3);
			}
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.stepClock.hertz = PSG_HERTZ;
	board.clock.base = BASE_HERTZ, board.stepClock.base = (uint64_t) BASE_HERTZ * PSG_DIVIDER;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base;
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.asked &= 1, board.late &= 1, board.coins &= 1;
	arcCoinLocks(3, board.coins ? 3 : 0);
}

static bool colorsSet(const struct ArcMemory* prom) {
	if (!prom || prom->size < COLORS) {
		return false;
	}
	static const uint8_t threes[8] = { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, twos[4] = { 0, 0x52, 0xAD, 0xFF };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const color = prom->data[i];
		hw.colors[i] = (uint32_t) threes[color & 7] << 16 | (uint32_t) threes[color >> 3 & 7] << 8 | twos[color >> 6];
		hw.pens[i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 8; i++) {
		hw.colors[COLORS + i] = (i & 1) * 0xFF0000u | (i >> 1 & 1) * 0xFF00u | (i >> 2 & 1) * 0xFFu;
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const first = arcMemory("gfx1"), *const objects = arcMemory("gfx2"), *const other = arcMemory("gfx3");
	uint32_t const half = 0x800 * 8;
	struct ArcLayout const small = { 8, 8, 2, 0x100, 64, { 0, half }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout large = { 16, 16, 2, 0x40, 256, { 0, half }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i >> 3) * 64 + (i & 7), large.y[i] = (i >> 3) * 128 + (i & 7) * 8;
	}
	return first && objects && other && arcTilesLoad(&hw.characters[0], first, &small) && arcTilesLoad(&hw.characters[1], other, &small) &&
		arcTilesLoad(&hw.objects, objects, &large);
}

static void unload(void) {
	arcTilesFree(&hw.characters[0]);
	arcTilesFree(&hw.characters[1]);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "INPUTS", "SYSTEM" };
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !colorsSet(arcMemory("proms")) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.shots = !strcmp(arcGame.set->machine, "fspider");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.text, board.text);
	arcZ80Map(&bus, 0x9800, 0x9BFF, board.lists, board.lists);
	arcZ80Map(&bus, 0xA000, 0xFFFF, board.planes, board.planes);
	wiring = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) PSG_HERTZ / PSG_DIVIDER / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.planes, sizeof(board.planes), 0xA000 };
	arcWatched[3] = (struct ArcWork) { board.lists, 0x100, 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5 * 0.5);
	arcCoinLocks(3, 0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late && board.look & ASKS) {
		board.cpu.nmi |= !board.asked, board.asked = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	psgTicks(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard jollyjgrBoard = { "Taito's boards of 1981 with a picture of dots", load, unload, power, frame, mode };
