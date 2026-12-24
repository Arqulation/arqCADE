/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/kiwame.cpp (BSD-3-Clause). */

// A TMP68301 with the X1-001 for the picture, which is all sprites, the X1-010 for the sound, and 64 KB with a battery. The five rows of its keys are
// chosen by the processor's parallel port.

#include "kiwame.h"
#include "setavideo.h"
#include "../tmp68301.h"
#include "../x1010.h"

#include <stdio.h>
#include <string.h>

enum {
	CRYSTAL = 16000000, RATE = 60, SOUND_RATE = 48000, LINES = 256, TICKS_LINE = 10000, TICKS_FRAME = LINES * TICKS_LINE,
	WIDTH = 448, HEIGHT = 240, TOP = 8, KEPT = 0x10000, PAGE = 0x1000, OPEN_COLORS = 0x200, ROWS = 5, KEYS = 0x3F,
};

static struct {
	struct Arc68k cpu;
	struct Tmp68301 own;
	struct ArcClock clock, waveClock, mixClock;
	struct SetaVideo video;
	struct X1010 waves;
	uint16_t colors[PAGE / 2];
	uint16_t rows;                    // of keys, those chosen
	uint8_t replan;                   // the 68000 was stopped to look at what is next
	uint8_t late;
	uint8_t spare[4];
} board;
static uint16_t kept[KEPT / 2];
static struct {
	uint64_t base;                    // ticks a second
	struct SetaWiring video;
	struct X1010Rom samples;
	const uint32_t *key[2 * ROWS], *coins, *switches[2];
} hw;
static uint32_t colors[SETA_COLORS];
static struct Arc68kBus bus;
static struct ArcStream waves;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void wavesTo(uint64_t ticks) {
	x1010To(&board.waves, &hw.samples, arcCycles(&board.waveClock, ticks), &waves);
}

// --- The processor's own parts ---

static void asks(void) {
	arc68kIrq(&board.cpu, tmp68301Level(&board.own));
}

static int vector(int level) {
	(void) level;
	int const n = tmp68301Vector(&board.own);
	asks();
	return n;
}

static void rowsWrite(uint16_t data) {
	board.rows = data;
}

static struct Tmp68301Port const port = { NULL, rowsWrite };

// --- The 68000's bus, where it isn't memory ---

static uint16_t keysRead(unsigned half) {
	static const uint8_t lines[ROWS] = { 2, 1, 3, 4, 0 };  // of the parallel port, for each row
	unsigned pressed = KEYS;
	for (unsigned i = 0; i < ROWS; i++) {
		pressed &= board.rows >> lines[i] & 1 ? *hw.key[half * ROWS + i] : KEYS;
	}
	return (uint16_t) (0xFFC0 | pressed);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const struct X1001* const x = &board.video.sprites;
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= TMP68301_AT) {
		tmp68301To(&board.own, arc68kNow());
		uint16_t const data = tmp68301Read(&board.own, &port, at, arc68kNow());
		asks();
		return data;
	} else if (at - 0xA00000 < 0x600) {
		return x->lines[(at - 0xA00000) / 2];
	} else if (at - 0xA00600 < 8) {
		return x->control[(at - 0xA00600) / 2];
	} else if (at - 0xC00000 < X1010_SPACE) {
		wavesTo(now());
		return x1010ReadWord(&board.waves, (at - 0xC00000) / 2);
	}
	switch (at) {
	case 0xD00000: case 0xD00002: return keysRead(at >> 1 & 1);
	case 0xD00004: return (uint16_t) *hw.coins;
	case 0xE00000: case 0xE00002: return (uint16_t) *hw.switches[at >> 1 & 1];
	default: return 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	struct X1001* const x = &board.video.sprites;
	at &= 0xFFFFFE;
	if (at >= TMP68301_AT) {
		tmp68301To(&board.own, arc68kNow());
		tmp68301Write(&board.own, &port, at, data, mask, arc68kNow());
		asks();
		board.replan = 1;
		arc68kStop();
	} else if (at - 0xC00000 < X1010_SPACE) {
		wavesTo(now());
		x1010WriteWord(&board.waves, (at - 0xC00000) / 2, data, mask);
	} else if (at == 0x900000 && mask & 0xFF00) {
		x->opaque = (uint8_t) (data >> 8);
	} else if (at - 0xA00000 < 0x600 && mask & 0xFF) {
		x->lines[(at - 0xA00000) / 2] = (uint8_t) data;
	} else if (at - 0xA00600 < 8 && mask & 0xFF) {
		x->control[(at - 0xA00600) / 2] = (uint8_t) data;
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CRYSTAL * arcCpuPercent / 100, hw.base);
	arcClockRate(&board.waveClock, CRYSTAL, hw.base * X1010_SAMPLE);
	arcClockRate(&board.mixClock, SOUND_RATE, hw.base);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	tmp68301Loaded(&board.own);
	x1010Loaded(&board.waves);
	arcStreamLoaded(&waves);
	board.replan = 0, board.late &= 1;
}

static void unload(void) {
	setaVideoFree(&hw.video);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const struct ArcMemory* const none[2] = { NULL, NULL };
	static const enum SetaTiles fours[2] = { SETA_4, SETA_4 };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const samples = arcMemory("x1snd"), *const before = arcMemory("nvram");
	uint16_t* const codes = board.video.sprites.codes;
	memset(&hw, 0, sizeof(hw));
	hw.base = (uint64_t) RATE * TICKS_FRAME;
	hw.video.top = TOP, hw.video.width = WIDTH, hw.video.height = HEIGHT;
	hw.video.sprites = (struct X1001Rom) { .bank = 0x1000, .down = 0xE, .downTurned = -0x12, .backDown = -1, .backDownTurned = 1, .acrossTurned = -16,
		.banked = true };
	if (!program || program->size != 0x80000 || !samples || !samples->size || !setaVideoLoad(&hw.video, arcMemory("gfx1"), SETA_PLAIN, none, fours)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	x1010Load(&hw.samples, samples->data, samples->size);
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vector;
	arc68kMap(&bus, 0, 0x7FFFF, program->data, NULL);
	arc68kMap(&bus, 0x200000, 0x20FFFF, kept, kept);
	arc68kMap(&bus, 0x800000, 0x803FFF, codes, codes);
	arc68kMap(&bus, 0xB00000, 0xB00FFF, board.colors, board.colors);
	for (unsigned i = 0; i < 2 * ROWS; i++) {
		char tag[] = "KEY0";
		tag[3] = (char) ('0' + i);
		hw.key[i] = arcPort(tag);
	}
	hw.coins = arcPort("COINS"), hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	memset(kept, 0, sizeof(kept));
	if (before && before->size == sizeof(kept)) {  // (without it the program stops at its first start; the words are in this file's order)
		for (unsigned i = 0; i < KEPT / 2; i++) {
			kept[i] = (uint16_t) (before->data[2 * i] | before->data[2 * i + 1] << 8);
		}
	}
	arcKept = (struct ArcKept) { (uint8_t*) kept, sizeof(kept) };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = RATE;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) kept, sizeof(kept), 0x200000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.colors, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) codes, sizeof(board.video.sprites.codes), 0 };
	arcWatched[3] = (struct ArcWork) { board.video.sprites.lines, sizeof(board.video.sprites.lines), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	arcStreamPart(&waves);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	x1001Power(&board.video.sprites);
	x1010Power(&board.waves);
	arcStreamSet(&waves, (double) CRYSTAL / X1010_SAMPLE, SOUND_RATE, X1010_LEVEL);
	tmp68301Power(&board.own);
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void run(uint64_t until) {
	int64_t const end = arcCycles(&board.clock, until);
	while (board.cpu.clock < end) {
		int64_t const next = tmp68301Next(&board.own);
		board.replan = 0;
		arc68kRun(&board.cpu, &bus, next < end ? next : end);
		if (!board.replan || board.cpu.clock >= next) {
			tmp68301To(&board.own, board.cpu.clock);
			asks();
		}
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		tmp68301Pin(&board.own, 0, true);
		tmp68301Pin(&board.own, 0, false);  // (the program asks for the edge)
		asks();
	}
	board.late = 0;
	run(TICKS_FRAME);

	setaColors(colors, board.colors, OPEN_COLORS);
	setaVideoDraw(&board.video, &hw.video, 0, X1001_HEIGHT);
	setaVideoShow(&hw.video, colors);

	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME);
	wavesTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&waves, sums, samples);
	arcSoundFinish(sums, samples);
	x1010Frame(&board.waves, arcClockFrame(&board.waveClock, TICKS_FRAME));
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	arc68kFrame(&board.cpu, cycles);
	tmp68301Frame(&board.own, cycles);
}

static void mode(void) {
}

const struct ArcBoard kiwameBoard = { "Seta's mahjong board", load, unload, power, frame, mode };
