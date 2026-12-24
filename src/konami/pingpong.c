/* Copyright (c) Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/pingpong.cpp (BSD-3-Clause). */

#include "pingpong.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// All of it comes from 18.432 MHz, dots of 6.144 MHz too. A map of 32 x 32 tiles and 20 sprites, two bits to a dot. small.ram has the memories where
// the program has them, less 5000.
enum { MAIN_HERTZ = 3072000, QUIZ_SN_HERTZ = 2304000, FIRST = 16, BLANK = 240, SIDE = 32 };
enum { MAME_LINES = 262, MAME_HERTZ = 60 * MAME_LINES * SMALL_DOTS };
enum { MAIN };                                        // processors
enum { SYSTEM, INPUTS, DSW1, DSW2 };                  // ports of pingpong; the others have IN0 to IN4
enum { CONTROL, QUESTIONS, PART_HIGH, PART_LOW = 16 };  // small.registers. The last two: which part of cashquiz's questions each window has.
enum { CONTROL_IRQ = 4, CONTROL_NMI = 8 };            // CONTROL
enum { RAM_AT = 0x5000, HOW = 0x3000, NUMBERS = 0x3400, RAM = 0x4000, LIST = 0x4003, LIST_SIZE = 0x50, RAM_ALL = 0x4800 };  // small.ram
enum { WINDOWS = 8, WINDOW_SIZE = 0x100 };

static struct {
	struct ArcTiles tiles, sprites;
	uint16_t tilePens[64][16], spritePens[64][16];
	const uint8_t* questions;
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t mirrored(uint8_t data) {
	uint8_t other = 0;
	for (unsigned i = 0; i < 8; i++) {
		other = (uint8_t) (other | (data >> i & 1) << (7 - i));
	}
	return other;
}

static uint8_t pingRead(uint16_t at) {
	switch (at) {
	case 0xA800: return smallPort(SYSTEM);
	case 0xA880: return smallPort(INPUTS);
	case 0xA900: return smallPort(DSW1);
	case 0xA980: return smallPort(DSW2);
	default: return 0;
	}
}

static void pingWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xA000: small.registers[CONTROL] = data; break;
	case 0xA400: smallSoundWrite(0, 0, data); break;  // (there is a latch at A200 before it, which the program gives the same)
	case 0xA600: smallWatchdog(); break;
	default: break;
	}
}

static uint8_t quizRead(uint16_t at) {
	switch (at) {
	case 0x7000: return smallPort(4);
	case 0xA000: return smallPort(0);
	case 0xA080: return smallPort(1);
	case 0xA100: return smallPort(2);
	case 0xA180: return smallPort(3);
	default: return 0;
	}
}

static void cashWrite(uint16_t at, uint8_t data) {
	if (at == 0x4000) {                               // the only line that is low says which 32 KB
		for (unsigned i = 0; i < 8; i++) {
			if ((uint8_t) ~data == 1u << i) {
				small.registers[QUESTIONS] = (uint8_t) i;
			}
		}
	} else if (at == 0x4001) {
		if (data >= 0x60 && data < 0xE0) {
			unsigned const part = small.registers[QUESTIONS] << 7 | (data - 0x60);
			small.registers[PART_LOW + (data & 7)] = (uint8_t) part, small.registers[PART_HIGH + (data & 7)] = (uint8_t) (part >> 8);
			smallHw.machine->map();
		}
	} else {
		pingWrite(at, data);
	}
}

static void cashMap(void) {
	for (unsigned i = 0; i < WINDOWS; i++) {
		unsigned const part = small.registers[PART_LOW + i] | (small.registers[PART_HIGH + i] & 3u) << 8;
		smallMap(MAIN, 0x5000 + i * WINDOW_SIZE, 0x50FF + i * WINDOW_SIZE, hw.questions + part * WINDOW_SIZE, NULL);
	}
}

static void cashReset(void) {
	for (unsigned i = 0; i < WINDOWS; i++) {
		small.registers[PART_LOW + i] = (uint8_t) i;
	}
}

static bool colorsLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 0x220) {
		return false;
	}
	smallColorsRound(proms->data, 32, arcMameLike);  // (MAME gives blue the weights that the upper two of three resistors have)
	smallPens(hw.tilePens, proms->data + 0x20, 64, 4, 0x10, SMALL_CLEAR_NONE);
	uint8_t others[0x100];                            // the sprites' table has its lines the other way round
	for (unsigned i = 0; i < sizeof(others); i++) {
		others[i] = mirrored(proms->data[0x120 + i]) >> 4;
	}
	smallPens(hw.spritePens, others, 64, 4, 0, SMALL_CLEAR_COLOR);
	return true;
}

static bool tilesLoad(void) {
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = 512, .step = 128, .plane = { 4, 0 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 2, .count = 128, .step = 512, .plane = { 4, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			tile.x[i] = i / 4 * 64 + 3 - i % 4, tile.y[i] = i * 8;
		}
		sprite.x[i] = (3 - i / 4) * 64 + 3 - i % 4, sprite.y[i] = i % 8 * 8 + i / 8 * 256;
	}
	return arcTilesLoad(&hw.tiles, arcMemory("tiles"), &tile) && arcTilesLoad(&hw.sprites, arcMemory("sprites"), &sprite);
}

static bool boardLoad(uint32_t romSize) {
	const uint8_t* const rom = smallRom(MAIN, 0, romSize);
	arcWatched[0] = (struct ArcWork) { small.ram + HOW, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + NUMBERS, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + RAM, 0x800, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram, 0x800, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, 0x800, RAM + RAM_AT };
	smallMap(MAIN, 0x0000, romSize - 1, rom, NULL);
	smallMap(MAIN, 0x8000, 0x87FF, small.ram + HOW, small.ram + HOW);
	smallMap(MAIN, 0x9000, 0x97FF, small.ram + RAM, small.ram + RAM);
	return rom && colorsLoad() && tilesLoad();
}

static bool pingLoad(void) {
	return boardLoad(0x8000);
}

// The bits of a byte are the other way round in the ROMs of both of these.
static bool quizLoad(void) {
	struct ArcMemory* const rom = arcMemory("maincpu"), * const questions = arcMemory("questions");
	for (size_t i = 0; i < 0x4000 && i < rom->size; i++) {
		rom->data[i] = mirrored(rom->data[i]);
	}
	for (size_t i = 0; questions && i < questions->size; i++) {
		questions->data[i] = mirrored(questions->data[i]);
	}
	hw.questions = questions && questions->size >= 0x40000 ? questions->data : NULL;
	return boardLoad(0x4000);
}

static bool merlinLoad(void) {
	arcKept = (struct ArcKept) { small.ram, 0x400 };
	smallMap(MAIN, 0x5000, 0x57FF, small.ram, small.ram);
	return quizLoad();
}

static bool cashLoad(void) {
	return quizLoad() && hw.questions;
}

static void nmi(void) {
	if (small.registers[CONTROL] & CONTROL_NMI) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
}

static void pingLine(unsigned n) {
	if (n == BLANK && (small.registers[CONTROL] & CONTROL_IRQ)) {
		smallIrqOnce(MAIN);
	} else if (n % 32 == 0) {
		nmi();
	}
}

static void quizLine(unsigned n) {
	if (n == BLANK && (small.registers[CONTROL] & CONTROL_IRQ)) {
		smallIrqOnce(MAIN);
	} else if (n == 0) {
		nmi();
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[NUMBERS + at] | (how & 0x20u) << 3, hw.tilePens[how & 0x1F], how & 0x40, how & 0x80 };
}

static void show(struct KonamiPicture* p) {
	enum { TOP = 32 - FIRST, BOTTOM = 232 - FIRST };  // sprites are only seen between the bars at the picture's top and bottom. MAME doesn't know why.
	const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, cell };
	struct KonamiPicture part = *p;
	smallLayer(p, NULL, &map, 0, 0);
	part.from = p->from > TOP ? p->from : TOP, part.to = p->to < BOTTOM ? p->to : BOTTOM;
	for (const uint8_t* s = small.ram + LIST + LIST_SIZE - 4; part.from < part.to && s >= small.ram + LIST; s -= 4) {
		smallSprite(&part, &hw.sprites, s[2] & 0x7F, hw.spritePens[s[0] & 0x1F], s[0] & 0x40, s[0] & 0x80, s[3], 241 - s[1]);
	}
}

// --- The machines ---

static const struct SmallChip pingChips[] = { { .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_END } };
static const struct SmallChip quizChips[] = { { .kind = SMALL_S_SN, .hertz = QUIZ_SN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_END } };

#define MACHINE .hertz = SMALL_HERTZ_18, .mameHertz = MAME_HERTZ, .mameLines = MAME_LINES, .width = 256, .first = FIRST, .seen = BLANK - FIRST, \
	.dogWaits = true, .ram = RAM_ALL, .unload = unload, .show = show
#define QUIZ MACHINE, .ports = { "IN0", "IN1", "IN2", "IN3", "IN4" }, .chips = quizChips, .line = quizLine

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "pingpong", .ports = { "SYSTEM", "INPUTS", "DSW1", "DSW2" }, .chips = pingChips, .load = pingLoad, .line = pingLine,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", pingRead, pingWrite, NULL, NULL, false } } },
	{ QUIZ, .name = "merlinmm", .load = merlinLoad,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", quizRead, pingWrite, NULL, NULL, false } } },
	{ QUIZ, .name = "cashquiz", .load = cashLoad, .map = cashMap, .reset = cashReset,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", quizRead, cashWrite, NULL, NULL, false } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard pingpongBoard = { "Konami pingpong", load, smallUnload, smallPower, smallFrame, smallMode };
