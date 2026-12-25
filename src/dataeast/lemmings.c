/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/lemmings.cpp (BSD-3-Clause). */

// A prototype board of Data East's of 1991, after a computer game: a 68000, a landscape of 2048 by 256 dots in RAM that can be shown in two halves
// for two players, characters whose dots are in RAM too, two of the sprite chips 52 and the protection chip 146; a 6809 plays a YM2151 and an
// MSM6295. The players steer with trackballs.

#include "lemmings.h"

#include <stdio.h>
#include <string.h>

#include "../tiles.h"
#include "deco146.h"
#include "deco52.h"
#include "decosound.h"
#include "../slices.h"

enum {
	TOP = 16, BOTTOM = 240, WIDTH = 320, HEIGHT = BOTTOM - TOP,
	LINES = 274, LINE = 442 * 2, HERTZ = 14000000,  // the time goes by halves of a dot
	MAME_FRAMES = 60, MAME_BLANK = 529, MICRO = 1000000,
	RAM_WORDS = 0x8000, SPRITE_WORDS = 0x400, COLOR_WORDS = 0x800, MAP_WORDS = 0x1800, LAND_WORDS = 0x40000, LETTER_WORDS = 0x10000,
	LAND_WIDTH = 2048, LAND_HEIGHT = 256, LAND_COLORS = 0x100, HALVES = 2,
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM_WORDS], sprites[2][SPRITE_WORDS], taken[2][SPRITE_WORDS], shown[2][SPRITE_WORDS];
	uint16_t colors[COLOR_WORDS], control[8], map[MAP_WORDS], land[LAND_WORDS], letters[LETTER_WORDS];
	struct Deco146 guard;
	uint32_t frames, rest;
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t *port[3], *balls[4];
	struct ArcTiles tiles[2];
	struct Deco52Look sprites[2];
	struct Deco146Look guard;
	uint32_t length, remainder, blank, ticks;
	bool began;  // the frame began a part of a tick later
} hw;
static struct Arc68kBus bus;

// --- The 68000's memory ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t guardPort(unsigned n) {
	enum { BLANK = 8 };
	uint32_t const word = *hw.port[n];
	bool const blank = !isOverPart(&board.clock, readCycle68k(), hw.blank, hw.began, 2, MAME_FRAMES)
		|| isTherePart(&board.clock, readCycle68k(), hw.ticks, board.rest != 0, 2, MAME_FRAMES);  // (an instruction may end after the frame)
	return (uint16_t) (n == 1 ? (word & ~(uint32_t) BLANK) | (blank ? BLANK : 0) : word);
}

static uint16_t* wordOf(uint32_t address) {
	uint32_t const word = (address & 0xFFFF) >> 1;
	switch (address >> 16) {
	case 0x12: return address < 0x120800 ? &board.sprites[0][word] : NULL;
	case 0x14: return address < 0x140800 ? &board.sprites[1][word] : NULL;
	case 0x16: return address < 0x161000 ? &board.colors[word] : NULL;
	case 0x17: return address < 0x170010 ? &board.control[word] : NULL;
	default: return NULL;
	}
}

static uint16_t wordRead(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >= 0x190000 && address < 0x190010) {
		unsigned const n = address >> 1 & 7;
		return (uint16_t) (n & 2 ? 0 : *hw.balls[(n & 1) | (n & 4) >> 1]);
	}
	if (address >= 0x1A0000 && address < 0x1A4000) {
		return deco146Read(&board.guard, &hw.guard, deco146Address(address - 0x1A0000));
	}
	const uint16_t* const plain = wordOf(address);
	return plain ? *plain : 0;
}

static void wordWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x1A0000 && address < 0x1A4000) {
		if (deco146Write(&board.guard, &hw.guard, deco146Address(address - 0x1A0000), data, mask)) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		return;
	}
	if ((address & ~1u) == 0x1C0000 || (address & ~1u) == 0x1E0000) {
		unsigned const chip = address >> 17 & 1;
		memcpy(board.taken[chip], board.sprites[chip], sizeof(board.taken[0]));
		return;
	}
	uint16_t* const plain = wordOf(address);
	if (plain && plain != &board.control[4]) {
		*plain = (uint16_t) ((*plain & ~mask) | (data & mask));
	}
}

// --- The picture ---

static uint32_t hues[COLOR_WORDS / 2];
static uint16_t spriteDots[2][DECO52_LINES * WIDTH];

static void spritesPut(unsigned chip, int y, bool raised, uint32_t* out) {
	const uint16_t* const dots = spriteDots[chip] + (size_t) y * WIDTH;
	const uint32_t* const its = hues + (chip ? 0x200 : 0x300);
	for (unsigned x = 0; x < WIDTH; x++) {
		if (dots[x] && dots[x] >> 15 == raised) {
			out[x] = its[(dots[x] >> 4 & 0xF0) | (dots[x] & 15)];
		}
	}
}

static void landPut(int y, unsigned from, unsigned to, uint16_t scroll, uint32_t* out) {
	const uint16_t* const line = board.land + (size_t) y * (LAND_WIDTH / 2);
	for (unsigned x = from; x < to; x++) {
		unsigned const at = (x + scroll) % LAND_WIDTH, dot = line[at >> 1] >> (at & 1 ? 0 : 8) & 15;
		if (dot) {
			out[x] = hues[LAND_COLORS + dot];
		}
	}
}

static void lettersPut(int y, uint32_t* out) {
	for (unsigned column = 0; column < WIDTH / 8; column++) {
		uint16_t const word = board.map[column * 32 + (unsigned) y / 8];
		unsigned const letter = word & 0x7FF, line = letter % 32 * 8 + (unsigned) y % 8;
		const uint16_t* const dots = board.letters + line * 256 + letter / 32 * 4;  // their own picture has them by columns as well
		for (unsigned i = 0; i < 8; i++) {
			unsigned const dot = dots[i >> 1] >> (i & 1 ? 0 : 8) & 15;
			if (dot) {
				out[column * 8 + i] = hues[(word >> 12) * 16 + dot];
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	unsigned const less = arcMameLike;  // (MAME leaves out the landscape's last line, and each half's last column)
	for (unsigned i = 0; i < COLOR_WORDS / 2; i++) {
		uint16_t const* const c = board.colors + 2 * i;
		hues[i] = (c[1] & 0xFFu) << 16 | (c[1] & 0xFF00u) | (c[0] & 0xFFu);
	}
	for (unsigned chip = 0; chip < 2; chip++) {
		deco52Draw(board.shown[!chip], SPRITE_WORDS, &hw.sprites[chip], true, board.frames & 1, TOP, BOTTOM, spriteDots[chip]);
	}
	for (int y = TOP; y < BOTTOM; y++) {
		uint32_t* const out = arcPicture + (size_t) (y - TOP) * WIDTH;
		memset(out, 0, WIDTH * sizeof(out[0]));
		spritesPut(0, y, true, out);
		if (y < BOTTOM - (int) less) {
			if (board.control[6] & HALVES) {
				landPut(y, 0, WIDTH / 2 - less, board.control[2], out);
				landPut(y, WIDTH / 2, WIDTH - less, board.control[0], out);
			} else {
				landPut(y, 0, WIDTH - less, board.control[0], out);
			}
		}
		spritesPut(1, y, true, out);
		spritesPut(0, y, false, out);
		lettersPut(y, out);
		spritesPut(1, y, false, out);
	}
}

// --- Loading ---

static const struct DecoPlace soundPlaces[] = { { 0x0800, 0x0801, DECO_OPM }, { 0x1000, 0x1000, DECO_OKI }, { 0x1800, 0x1800, DECO_LATCH } };

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) 14000000 * arcCpuPercent / 100, board.clock.base = HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	deco146Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= board.clock.base;
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const audio = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	bool good = program && program->size >= 0x100000 && audio && audio->size >= 0x10000 && samples;
	for (unsigned chip = 0; chip < 2; chip++) {
		const struct ArcMemory* const from = arcMemory(chip ? "sprites1" : "sprites2");
		struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 8, 16, 24 } };
		for (unsigned i = 0; i < 16; i++) {
			l.x[i] = i < 8 ? 512 + i : i - 8, l.y[i] = i * 32;
		}
		l.count = from ? (uint32_t) from->size / 128 : 0;
		good = good && from && arcTilesLoad(&hw.tiles[chip], from, &l);
		hw.sprites[chip] = (struct Deco52Look) { .tiles = &hw.tiles[chip], .width = WIDTH };
	}
	if (!good) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	static const char* const tags[3] = { "INPUTS", "SYSTEM", "DSW" };
	for (unsigned i = 0; i < 3; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 4; i++) {
		char const tag[4] = { 'A', 'N', (char) ('0' + i), 0 };
		hw.balls[i] = arcPort(tag);
	}
	hw.guard = (struct Deco146Look) { .crossed = true, .wires = DECO146_STRAIGHT, .port = guardPort };

	hw.length = LINES * LINE, hw.blank = (LINES - HEIGHT) * LINE;
	if (arcMameLike) {
		hw.length = HERTZ / MAME_FRAMES, hw.remainder = partOfTick((double) HERTZ / MAME_FRAMES);
		hw.blank = (uint32_t) ((uint64_t) MAME_BLANK * HERTZ / MICRO);
	}

	memset(&bus, 0, sizeof(bus));
	bus.acknowledge = acknowledge, bus.readOther = wordRead, bus.writeOther = wordWrite;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x10FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x200000, 0x202FFF, board.map, board.map);
	arc68kMap(&bus, 0x300000, 0x37FFFF, board.land, board.land);
	arc68kMap(&bus, 0x380000, 0x39FFFF, board.letters, board.letters);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike ? MAME_FRAMES : (double) HERTZ / hw.length;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites[0], sizeof(board.sprites[0]), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites[1], sizeof(board.sprites[1]), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.map, 0x2000, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.land, 0x10000, 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.letters, 0x10000, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct DecoSound sound = { .cpu = DECO_6809, .hertz = 32220000 / 24, .program = audio->data, .programFrom = 0x8000, .ramSize = 0x800,
		.places = soundPlaces, .count = 3, .opm = 32220000 / 9, .opmGain = 0.45, .stereo = true, .opmAsks = true, .latchIrq = true,
		.oki = { 1023924 }, .okiGain = { 0.50 } };
	sound.samples[0] = samples;
	decoSoundLoad(&sound, HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	deco146Power(&board.guard);
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	uint64_t const rest = (uint64_t) board.rest + hw.remainder;
	hw.began = board.rest != 0;
	clocksSet();
	hw.ticks = hw.length + (uint32_t) (rest >> 32), board.rest = (uint32_t) rest;
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);
	}
	board.late = 0;
	memcpy(board.shown, board.taken, sizeof(board.shown));
	arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, hw.ticks, MAME_FRAMES));
	draw();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(hw.ticks, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
}

static void mode(void) {
}

const struct ArcBoard lemmingsBoard = { "a prototype of Data East's of 1991 with a landscape in RAM", load, unload, power, frame, mode };
