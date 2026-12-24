/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/kyugo.cpp (BSD-3-Clause). */

#include "kyugo.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// All of it comes from 18.432 MHz. The main Z80 has the picture, the second one the sound and the controls; they share 2 KB, which are at another
// address on nearly every machine. A sprite is a column of sixteen tiles of 16 x 16 dots: its list is in those parts of three memories that aren't seen.
enum { MAIN_HERTZ = 3072000, PSG_HERTZ = 1536000, FIRST = 16, BLANK = 240, LINES = 260, WIDTH = 288 };
enum { MAIN, SECOND };                                // processors
enum { P1, P2, SYSTEM, DSW1, DSW2 };                  // ports
enum { SCROLL_X, SCROLL_Y, CONTROL };                 // small.registers
enum { CONTROL_FAR = 1, CONTROL_FRONT_COLOR = 0x20, CONTROL_BACK_COLOR = 0x40 };
enum { ASKS, TURNS, RUNS };                           // the switches
enum { BACK = 0x0000, BACK_HOW = 0x0800, FRONT = 0x1000, LIST_HOW = 0x1800, LIST = 0x2000, SHARED = 0x2800, SECOND_RAM = 0x3000, PART = 0x800,
	RAM_ALL = 0x3800 };                               // small.ram: as the main program has it, less 8000, to 2800
enum { COLUMNS = 64, ROWS = 32, COLORS = 256, SETS = 32, DOTS = 8, SPRITES = 24, LIST_AT = 0x28, PIECES = 16, PIECE = 128 };

struct Kind {                                         // where the second Z80 has what
	const char* name;
	uint16_t rom, shared;                             // how much ROM; and the shared memory
	uint16_t system, p1, p2;
	uint8_t first, other;                             // ports of the two PSGs
	bool own;                                         // it has 2 KB of its own at 8800
	bool twice;                                       // the main Z80 has the shared memory at E000 too
};
static struct {
	struct ArcTiles front, back, sprites;
	uint16_t pens[SETS][DOTS], spritePens[SETS][DOTS];
	const uint8_t* frontColors;                       // a color to each eight tiles
	const struct Kind* kind;
} hw;

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

static uint8_t mainRead(uint16_t at) {                // only four of this memory's lines are there
	return at >= 0x9800 && at < 0xA000 ? small.ram[LIST_HOW + (at & 0x7FF)] | 0xF0 : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xA800: small.registers[SCROLL_X] = data; break;
	case 0xB000: small.registers[CONTROL] = data; break;
	case 0xB800: small.registers[SCROLL_Y] = data; break;
	case 0xE000: smallWatchdog(); break;              // (on gyrodine only: the others never start it)
	default: break;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	smallSwitch(port & 7, data);
	if ((port & 7) == TURNS) {
		turnSet();
	} else if ((port & 7) == RUNS) {
		smallTo(SECOND);
		smallHold(SECOND, !(data & 1));
	}
}

static uint8_t secondRead(uint16_t at) {
	return at == hw.kind->system ? smallPort(SYSTEM) : at == hw.kind->p1 ? smallPort(P1) : at == hw.kind->p2 ? smallPort(P2) : 0;
}

static uint8_t secondIn(uint16_t port) {
	return (port & 0xFF) == hw.kind->first + 2 ? smallSoundRead(0, 0) : 0;
}

static void secondOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if ((port & ~1) == hw.kind->first) {
		smallSoundWrite(0, port & 1, data);
	} else if ((port & ~1) == hw.kind->other) {
		smallSoundWrite(1, port & 1, data);
	}
}

static uint8_t switchesIn(unsigned port) {
	return smallPort(port ? DSW2 : DSW1);
}

static void line(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
	if (n % 64 == 32 && smallIsOn(RUNS)) {
		smallIrqOnce(SECOND);
	}
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column;
	uint8_t const how = small.ram[BACK_HOW + at];
	unsigned const set = how >> 4 | (small.registers[CONTROL] & CONTROL_BACK_COLOR ? 16u : 0);
	return (struct ArcCell) { (small.ram[BACK + at] | (how & 3u) << 8) % hw.back.count, hw.pens[set], how & 4, how & 8 };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	uint8_t const code = small.ram[FRONT + row * COLUMNS + column];
	unsigned const set = (unsigned) hw.frontColors[code >> 3] << 1 | (small.registers[CONTROL] & CONTROL_FRONT_COLOR ? 1u : 0);
	return (struct ArcCell) { code % hw.front.count, orcaSpritePens[set % ORCA_SETS], false, false };
}

// (The whole picture is turned at its end. Sprites turn from top to bottom with it; across, the program itself gives other places.)
static void sprites(struct KonamiPicture* p) {
	const uint8_t* const lists[3] = { small.ram + LIST + LIST_AT, small.ram + LIST_HOW + LIST_AT, small.ram + FRONT + LIST_AT };
	for (unsigned i = 0; i < SPRITES; i++) {
		unsigned const at = 2 * (i % 12) + 64 * (i / 12);
		int x = lists[2][at + 1] + 256 * (lists[1][at + 1] & 1), y = 257 - lists[0][at];
		x = x > 320 ? x - 512 : x, x = smallHw.turnX ? WIDTH - 16 - x : x, y = y > 240 ? y - 256 : y;
		for (unsigned piece = 0; piece < PIECES; piece++) {
			uint8_t const how = lists[1][at + PIECE * piece];
			uint32_t const code = lists[2][at + PIECE * piece] | (how & 1u) << 9 | (how & 2u) << 7;
			smallSprite(p, &hw.sprites, code % hw.sprites.count, hw.spritePens[lists[0][at + 1] & (SETS - 1)], how & 8, how & 4, x, y + 16 * (int) piece);
		}
	}
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer back = { &hw.back, COLUMNS, ROWS, backCell }, front = { &hw.front, COLUMNS, ROWS, frontCell };
	int const scroll = small.registers[SCROLL_X] | (small.registers[CONTROL] & CONTROL_FAR) << 8;
	smallLayer(p, NULL, &back, smallHw.turnX ? 192 - scroll : 32 + scroll, small.registers[SCROLL_Y]);
	sprites(p);
	smallLayer(p, NULL, &front, 0, 0);
}

// --- Loading ---

static bool threesLoad(struct ArcTiles* t, const char* tag, unsigned side) {  // three bits a dot, each in a third of its ROMs
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom) {
		return false;
	}
	uint32_t const third = (uint32_t) rom->size / 3 * 8;
	struct ArcLayout layout = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 3, .count = third / (side * side), .step = side * side,
		.plane = { 0, third, 2 * third } };
	for (unsigned i = 0; i < side; i++) {
		layout.x[i] = i % 8 + i / 8 * 64, layout.y[i] = i % 8 * 8 + i / 8 * 128;
	}
	return arcTilesLoad(t, rom, &layout);
}

static const struct Kind kinds[] = {
	{ "gyrodine", 0x2000, 0x4000, 0x8080, 0x8040, 0x8000, 0x00, 0xC0, false, false },
	{ "repulse", 0x8000, 0xA000, 0xC080, 0xC040, 0xC000, 0x00, 0x40, false, false },
	{ "srdmissn", 0x8000, 0x8000, 0xF400, 0xF401, 0xF402, 0x80, 0x84, true, true },
	{ "legend", 0x8000, 0xC000, 0xF800, 0xF801, 0xF802, 0x80, 0x84, false, false },
	{ "flashgala", 0x8000, 0xE000, 0xC040, 0xC080, 0xC0C0, 0x40, 0x80, false, false },
};

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x8000);
	const struct ArcMemory* const proms = arcMemory("proms");
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		hw.kind = !strcmp(smallHw.machine->name, kinds[i].name) ? &kinds[i] : hw.kind;
	}
	const uint8_t* const program = smallRom(SECOND, 0, hw.kind->rom);
	arcWatched[0] = (struct ArcWork) { small.ram + SHARED, PART, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + BACK, PART, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + BACK_HOW, PART, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + FRONT, PART, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + LIST_HOW, PART, 0 };
	arcWatched[5] = (struct ArcWork) { small.ram + LIST, PART, 0 };
	arcWork = (struct ArcWork) { small.ram + SHARED, PART, 0xF000 };
	if (!rom || !program || !proms || proms->size < 0x320) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0x8000, 0x97FF, small.ram, small.ram);
	smallMap(MAIN, 0x9800, 0x9FFF, NULL, small.ram + LIST_HOW);
	smallMap(MAIN, 0xA000, 0xA7FF, small.ram + LIST, small.ram + LIST);
	smallMap(MAIN, 0xF000, 0xF7FF, small.ram + SHARED, small.ram + SHARED);
	if (hw.kind->twice) {
		smallMap(MAIN, 0xE000, 0xE7FF, small.ram + SHARED, small.ram + SHARED);
	}
	smallMap(SECOND, 0x0000, hw.kind->rom - 1u, program, NULL);
	smallMap(SECOND, hw.kind->shared, hw.kind->shared + PART - 1, small.ram + SHARED, small.ram + SHARED);
	if (hw.kind->own) {
		smallMap(SECOND, 0x8800, 0x8FFF, small.ram + SECOND_RAM, small.ram + SECOND_RAM);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i / DOTS][i % DOTS] = (uint16_t) i, hw.spritePens[i / DOTS][i % DOTS] = i % DOTS ? (uint16_t) i : ARC_CLEAR;
	}
	orcaColors444(proms->data);
	hw.frontColors = proms->data + 0x300;
	orcaPensSet();
	return orcaTiles(&hw.front, "gfx1", 0, 0, 8, 8, 0, false) && threesLoad(&hw.back, "gfx2", 8) && threesLoad(&hw.sprites, "gfx3", 16);
}

#define PSG .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.30
static const struct SmallChip chips[] = { { PSG, .in = switchesIn }, { PSG }, { .kind = SMALL_S_END } };

#define MACHINE(NAME) { .name = NAME, .hertz = ORCA_HERTZ_18, .dots = ORCA_DOTS, .lines = LINES, .width = WIDTH, .first = FIRST, .seen = BLANK - FIRST, \
	.dogWaits = true, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .map = turnSet, .line = line, .show = show, .chips = chips, .ramAt = 0xF000, \
	.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, .cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, mainOut, false }, \
		{ SMALL_Z80, MAIN_HERTZ, "sub", secondRead, NULL, secondIn, secondOut, true } } }

static const struct SmallMachine machines[] = {
	MACHINE("gyrodine"), MACHINE("repulse"), MACHINE("srdmissn"), MACHINE("legend"), MACHINE("flashgala"),
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard kyugoBoard = { "Kyugo", load, smallUnload, smallPower, smallFrame, smallMode };
