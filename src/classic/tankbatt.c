/* Copyright (c) Brad Oliver
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/tankbatt.cpp (BSD-3-Clause). */

// Namco's board of 1980 with a 6502: one map of characters, whose number is their color as well, and eight shots. Its sounds are circuits, which are
// played from recordings here.

#include "blank.h"
#include "tankbatt.h"
#include "../cpu6502.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, MAIN_HERTZ = 768000,           // ticks: dots. The picture's blank comes first
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK_LINES = 40, CALL_LINES = 32,                        // and lasts so long; every 32 lines the processor is called
	RAM = 0x800, MAP = 0x400, SHOTS = 16, COLORS = 256, SOUNDS = 792, SOUND_RATE = 48000, PATIENCE = 16,
};
enum { LOW_TONE, HIGH_TONE, SILENT, FAST, SHOOT, HIT, NMI_ON = 7, LATCHES = 8 };                     // the second latch's outputs, for the sounds and the NMI
enum { BOOP, BEEP, ENGINE_LOW, ENGINE_HIGH, SHOT, EXPLOSION };                                       // the recordings
enum { ENGINE = 2 };                                                                                 // its channel; the others' are their latches' numbers

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	struct ArcSamples recorded;
	uint8_t ram[RAM], map[MAP];
	uint8_t latch[LATCHES];
	uint8_t inBlank, called, late, quiet;       // called: the NMI's line is on
	uint8_t spare[4];
} board;
static struct {
	const uint8_t* rom;
	const uint32_t *in[2], *switches;
	struct ArcTiles tiles;
	uint16_t pens[COLORS][2];
	uint16_t shot;                              // the color of a shot's dots
	uint32_t colors[COLORS];
} hw;
static struct Arc6502Bus bus;
static struct ArcStream recordings;

// --- The processor's bus ---

static void nmiSet(void) {                      // both the blank and the program's bit
	uint8_t const now = board.inBlank && board.latch[NMI_ON];
	board.cpu.cpu.nmi |= now && !board.called;
	board.called = now;
}

static void engineSet(void) {
	if (board.latch[SILENT]) {
		arcSampleStop(&board.recorded, ENGINE);
	} else {
		arcSampleStart(&board.recorded, ENGINE, board.latch[FAST] ? ENGINE_HIGH : ENGINE_LOW, true);
	}
}

static void latchSet(unsigned n, uint8_t data) {
	static const uint8_t sounds[LATCHES] = { [LOW_TONE] = BOOP, [HIGH_TONE] = BEEP, [SHOOT] = SHOT, [HIT] = EXPLOSION };
	if (board.latch[n] == data) {
		return;
	}
	board.latch[n] = data;
	switch (n) {
	case LOW_TONE: case HIGH_TONE:
		if (data) {
			arcSampleStart(&board.recorded, n, sounds[n], true);
		} else {
			arcSampleStop(&board.recorded, n);
		}
		break;
	case SILENT: case FAST: engineSet(); break;
	case SHOOT: case HIT:
		if (data) {
			arcSampleStart(&board.recorded, n, sounds[n], false);
		}
		break;
	case NMI_ON: nmiSet(); break;
	default: break;
	}
}

static uint8_t readOther(uint16_t at) {
	unsigned const row = (at & 0x2C00) == 0x0C00 ? at >> 3 & 3 : 2;
	return row == 2 ? 0 : (uint8_t) ((*(row == 3 ? hw.switches : hw.in[row]) >> (at & 7) & 1) << 7);
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0x2C00) != 0x0C00) {
		return;
	}
	switch (at >> 3 & 3) {
	case 0:
		if ((at & 7) == 3) {
			arcCoinLocks(3, data & 1 ? 3 : 0);
		}
		break;
	case 1: latchSet(at & 7, data & 1); break;
	case 2: board.cpu.cpu.irq = 0; break;
	default: board.quiet = 0; break;
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static struct ArcCell cell(unsigned column, unsigned row) {
	uint8_t const tile = board.map[row << 5 | column];
	return (struct ArcCell) { tile, hw.pens[tile | 1], false, false };
}

static void show(void) {
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, false, false, cell);
	for (unsigned i = 0; i < SHOTS; i += 2) {
		for (unsigned dot = 0; dot < 9; dot++) {
			int const x = board.ram[i + 1] + (int) (dot % 3), y = 253 - board.ram[i] + (int) (dot / 3) - TOP;
			if (x < WIDTH && y >= 0 && y < HEIGHT) {
				dots[y * WIDTH + x] = hw.shot;
			}
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- The board ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = TICKS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	arcStreamLoaded(&recordings);
	for (unsigned i = 0; i < LATCHES; i++) {
		board.latch[i] &= 1;
	}
	board.inBlank &= 1, board.called &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const chars = arcMemory("chars"), *const proms = arcMemory("proms");
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 1, .count = 256, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i, layout.y[i] = 8 * i;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x2000 || !chars || chars->size < RAM || !proms || proms->size < COLORS || !arcTilesLoad(&hw.tiles, chars, &layout)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = program->data;
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.switches = arcPort("DSW");
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const p = proms->data[i];
		uint32_t const level = p & 1 ? 0xFF : 0xC0;
		hw.colors[i] = (p >> 1 & 1 ? level << 16 : 0) | (p >> 2 & 1 ? level << 8 : 0) | (p >> 3 & 1 ? level : 0);
		hw.pens[i][1] = (uint16_t) i;
	}
	hw.shot = chars->data[8] & 0x08 ? COLORS - 1 : 0;       // (the board takes this dot of the ROM for all of them)
	static const char* const names[] = { "boop", "beep", "engine_lo", "engine_hi", "shoot", "explode", NULL };
	arcSamplesLoad("tankbatt", names, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502, bus.readOther = readOther, bus.writeOther = writeOther;
	for (unsigned at = 0; at < 0x10000; at += 0x1000) {     // the two highest lines aren't wired
		if (at & 0x2000) {
			arc6502Map(&bus, at, at + 0xFFF, hw.rom + (at & 0x1000), NULL);
		} else {
			arc6502Map(&bus, at, at + RAM - 1, board.ram, board.ram);
			arc6502Map(&bus, at + RAM, at + RAM + MAP - 1, board.map, board.map);
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0x0000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x0800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&recordings);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arc6502Power(&board.cpu, &bus);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, 1.0);
	board.late = arcMameLike;                               // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (++board.quiet >= PATIENCE) {
		board.quiet = 0;
		for (unsigned i = 0; i < LATCHES; i++) {
			latchSet(i, 0);
		}
		arcSamplesPower(&board.recorded);
		board.cpu.cpu.irq = 0;
		arc6502Reset(&board.cpu, &bus);
		return;
	}
	board.cpu.cpu.irq = 1;
	board.inBlank = 1;
	nmiSet();
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	board.late = 0;
	for (unsigned line = BLANK_LINES; line < LINES; line += CALL_LINES) {
		arc6502Run(&board.cpu, &bus, blankCycles(&board.clock, line * LINE, TICKS));
		if (line == BLANK_LINES) {
			board.inBlank = 0;
			nmiSet();
		}
		board.cpu.cpu.irq = 1;
	}
	arc6502Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcSamplesTo(&board.recorded, SOUNDS, SOUND_RATE, &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arc6502Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard tankbattBoard = { "Namco's board of 1980 with a 6502", load, unload, power, frame, mode };
