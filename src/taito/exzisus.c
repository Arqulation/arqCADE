/* Copyright (c) Yochizo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/exzisus.cpp (BSD-3-Clause). */

// A board of Taito's of 1987 with four Z80s: two for the game, which share RAM, a third that helps the first with one of the two halves of
// the picture, and the sound's, with a YM2151. Each half is one of Taito's TC0010VCU chips: it shows objects alone, each a column of its
// RAM, 16 dots wide and either 16 or 256 high.

#include "exzisus.h"
#include "cells.h"
#include "taitosound.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60, SLICES = 1600,  // (no clock of its is known: these are its authors' guesses)
	CPU_HERTZ = 6000000, SOUND_HERTZ = 4000000,
	VIDEO = 0x2000, OBJECTS = 0x600, SHARED = 0x1000, COMMON = 0x800, BANK = 0x4000, BANKS = 16, COLORS = 1024, HALF_COLORS = 256,
	TILES = 0x4000,
};
enum Port { P1, P2, SYSTEM, DSWA, DSWB, PORTS };
enum { FIRST, SECOND, THIRD, CPUS };

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock[CPUS];
	uint8_t video[2][VIDEO];         // the second Z80's half of the picture, and the first's, which is in front; each starts with its objects
	uint8_t shared[SHARED];          // between the first and the third
	uint8_t common[COMMON];          // between the first and the second
	uint8_t own[2][SHARED];          // the second's, and the third's
	uint8_t bank[2], turned, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program[2];
	const struct ArcMemory* tiles[2];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus[CPUS];

static uint64_t ticksOf(unsigned n) {
	return arcTicks(&board.clock[n], arcZ80Now());
}

static void bankSet(unsigned n) {
	arcZ80Map(&bus[n], 0x8000, 0xBFFF, hw.program[n] + (size_t) board.bank[n] * BANK, NULL);
}

static void bankWrite(unsigned n, uint8_t data) {
	board.bank[n] = data & (BANKS - 1), board.turned = data >> 6 & 1;
	bankSet(n);
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void firstWrite(uint16_t at, uint8_t data) {
	if (at == 0xF400) {
		bankWrite(FIRST, data);
	} else if (at == 0xF404) {  // (it starts the third anew: that is a guess, without which their test of the RAM fails)
		arcZ80Run(&board.cpu[THIRD], &bus[THIRD], arcCycles(&board.clock[THIRD], ticksOf(FIRST)));
		arcZ80Reset(&board.cpu[THIRD]);
	}
}

static uint8_t secondRead(uint16_t at) {
	switch (at) {
	case 0xF001:
		taitoSoundTo(ticksOf(SECOND));
		return taitoSoundRead();
	case 0xF400: case 0xF401: case 0xF402: return (uint8_t) *hw.port[P1 + (at & 3)];
	case 0xF404: case 0xF405: return (uint8_t) *hw.port[DSWA + (at & 1)];
	default: return 0;
	}
}

static void secondWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xF000:
		taitoSoundTo(ticksOf(SECOND));
		taitoSoundPort(data);
		break;
	case 0xF001:
		taitoSoundTo(ticksOf(SECOND));
		taitoSoundWrite(data);
		break;
	case 0xF400:
		bankWrite(SECOND, data);
		break;
	case 0xF402:
		arcCoinLocks(3, ~data & 3);
		break;
	default:
		break;
	}
}

static void firstTaken(void) {
	board.cpu[FIRST].irq = 0;
}

static void secondTaken(void) {
	board.cpu[SECOND].irq = 0;
}

static void thirdTaken(void) {
	board.cpu[THIRD].irq = 0;
}

// --- The picture ---

static void half(unsigned n) {
	const uint8_t* const ram = board.video[n];
	unsigned across = 0;
	for (unsigned at = 0; at < OBJECTS; at += 4) {
		const uint8_t* const o = ram + at;
		if (!(o[0] | o[1] | o[2] | o[3])) {
			continue;
		}
		bool const tall = o[1] & 0x80;
		unsigned const height = tall ? 32 : 2, from = tall ? (o[1] & 0x3Fu) * 0x80 + 0xA00 : (o[1] & 0x7Fu) * 8 + OBJECTS;
		across = tall && o[1] & 0x40 ? across + 16 : o[2];  // (or it is beside the one before)
		for (unsigned i = 0; i < 2 * height; i++) {
			const uint8_t* const t = ram + ((from + 2 * i) & (VIDEO - 1));
			int x = (int) ((across + i / height * 8) & 0xFF), y = (int) ((256 - height * 8 - o[0] + i % height * 8) & 0xFF);
			if (board.turned) {
				x = 248 - x, y = 248 - y;
			}
			cellsDraw(hw.tiles[n], (t[0] | t[1] << 8) & (TILES - 1), n * HALF_COLORS + ((t[1] >> 6 | (o[3] & 15u)) << 4), board.turned, board.turned, x, y);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		board.clock[n].hertz = n == THIRD ? CPU_HERTZ : (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock[n].base = BASE_HERTZ;
	}
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Loaded(&board.cpu[n]);
		board.clock[n].rest %= BASE_HERTZ;
	}
	clocksSet();
	taitoSoundLoaded();
	board.turned &= 1, board.late &= 1;
	for (unsigned n = 0; n < 2; n++) {
		board.bank[n] &= BANKS - 1;
		bankSet(n);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSWA", "DSWB" };
	const struct ArcMemory *const programs[2] = { arcMemory("cpua"), arcMemory("cpub") }, *const third = arcMemory("cpuc"), *const sound = arcMemory("audiocpu");
	struct ArcMemory* const tiles[2] = { arcMemory("bg0"), arcMemory("bg1") };
	const struct ArcMemory* const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!programs[0] || programs[0]->size < BANKS * BANK || !programs[1] || programs[1]->size < BANKS * BANK || !third || third->size < 0x8000 || !sound
			|| sound->size < 0x8000 || !tiles[0] || tiles[0]->size < TILES * 32 || !tiles[1] || tiles[1]->size < TILES * 32 || !proms || proms->size < 3 * COLORS) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (!cellsReady(tiles[0]) || !cellsReady(tiles[1])) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.tiles[0] = tiles[0], hw.tiles[1] = tiles[1], hw.program[0] = programs[0]->data, hw.program[1] = programs[1]->data;
	cellsColors(hw.colors, proms->data, COLORS);

	memset(bus, 0, sizeof(bus));
	bus[FIRST].readOther = nothing, bus[FIRST].writeOther = firstWrite, bus[FIRST].acknowledge = firstTaken;
	bus[SECOND].readOther = secondRead, bus[SECOND].writeOther = secondWrite, bus[SECOND].acknowledge = secondTaken;
	bus[THIRD].readOther = nothing, bus[THIRD].writeOther = nowhere, bus[THIRD].acknowledge = thirdTaken;
	for (unsigned n = 0; n < 2; n++) {
		uint8_t* const beside = n == FIRST ? board.shared : board.own[0];
		arcZ80Map(&bus[n], 0x0000, 0x7FFF, hw.program[n], NULL);
		arcZ80Map(&bus[n], 0xC000, 0xDFFF, board.video[!n], board.video[!n]);
		arcZ80Map(&bus[n], 0xE000, 0xEFFF, beside, beside);
		arcZ80Map(&bus[n], 0xF800, 0xFFFF, board.common, board.common);
	}
	arcZ80Map(&bus[THIRD], 0x0000, 0x7FFF, third->data, NULL);
	arcZ80Map(&bus[THIRD], 0x8000, 0x9FFF, board.video[1], board.video[1]);
	arcZ80Map(&bus[THIRD], 0xA000, 0xAFFF, board.shared, board.shared);
	arcZ80Map(&bus[THIRD], 0xB000, 0xBFFF, board.own[1], board.own[1]);

	arcOutput.width = CELLS_WIDTH, arcOutput.height = CELLS_HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.common, sizeof(board.common), 0xF800 };
	arcWatched[1] = (struct ArcWork) { board.shared, sizeof(board.shared), 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.video[0], sizeof(board.video[0]), 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.video[1], sizeof(board.video[1]), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct TaitoSoundRom const rom = { .kind = TAITO_2151, .program = sound->data, .programSize = (uint32_t) sound->size, .z80Hertz = SOUND_HERTZ,
		.fmHertz = SOUND_HERTZ, .fmGain = 0.50 };
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Power(&board.cpu[n]);
		board.cpu[n].vector = 0xFF;
	}
	bankSet(FIRST);
	bankSet(SECOND);
	taitoSoundPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	for (unsigned n = 0; n < CPUS && !board.late; n++) {
		board.cpu[n].irq = 1;
	}
	board.late = 0;
	// They share RAM, and none may get further ahead of another than 63 cycles: each clears a flag as its interrupt begins that the others look
	// at some 140 cycles later, and if it is still set they leave this frame's work to the next.
	for (unsigned i = 1; i <= SLICES; i++) {
		for (unsigned n = 0; n < CPUS; n++) {
			arcZ80Run(&board.cpu[n], &bus[n], arcCycles(&board.clock[n], (uint64_t) i * (TICKS_FRAME / SLICES)));
		}
	}
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	cellsStart(COLORS - 1);
	half(0);
	half(1);
	cellsShow(hw.colors);
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Frame(&board.cpu[n], arcClockFrame(&board.clock[n], TICKS_FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard exzisusBoard = { "Taito's board of 1987 with four Z80s", load, unload, power, frame, mode };
