/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/funkybee.cpp (BSD-3-Clause). */

#include "funkybee.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// A Z80 and two memories of 8 KB, of which each 256 bytes have a row of the map in their first 32. The last rows, which aren't seen, have the lists of
// the sprites and the numbers of two columns of tiles that stand anywhere across, in front of all.
enum { MAIN_HERTZ = 3072000, PSG_HERTZ = 1500000, LEFT = 12, WIDTH = 236, HEIGHT = 224, SIDE = 32 };
enum { MAME_HERTZ = 60 * ORCA_LINES * ORCA_DOTS };
enum { MAIN };                                        // processors
enum { IN0, IN1, IN2, DSW };                          // ports
enum { SCROLL };                                      // small.registers
enum { TURNS = 0, BANK = 5 };                         // the switches
enum { RAM = 0, RAM_SIZE = 0x800, CODES = 0x1000, HOW = 0x3000, PART = 0x2000, RAM_ALL = 0x5000 };  // small.ram
enum { ROW = 0x100, COLUMN_0 = 0x1C00, COLUMN_1 = 0x1D00, LIST = 0x1E00, SPRITES = 16, ACROSS = 0x1F10, ACROSS_TURNED = 0x1F1F };  // places in both
enum { SPRITE_SETS = 4, SPRITE_FIRST = 4, COLORS = 32 };

static struct {
	struct ArcTiles tiles[2], sprites[2];
} hw;

static void unload(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.tiles[i]);
		arcTilesFree(&hw.sprites[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0xF800: smallWatchdog(); return smallPort(IN0);
	case 0xF801: return smallPort(IN1);
	case 0xF802: return smallPort(IN2);
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE800 && at < 0xE808) {
		smallSwitch(at & 7, data);
		turnSet();
	} else if (at == 0xE000) {
		small.registers[SCROLL] = data;
	} else if (at == 0xF800) {
		smallWatchdog();
	}
}

static uint8_t mainIn(uint16_t port) {
	return (port & 0xFF) == 2 ? smallSoundRead(0, 0) : 0;
}

static void mainOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		smallSoundWrite(0, port & 1, data);
	}
}

static uint8_t switchesIn(unsigned port) {
	return port ? 0xFF : smallPort(DSW);
}

static void line(unsigned n) {
	if (n == HEIGHT) {
		smallIrqOnce(MAIN);
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * ROW + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[CODES + at] | (how & 0x80u) << 1, orcaPens[how & 3], false, false };
}

// (The whole picture is turned at its end. The program itself gives sprites other places then: hence those from the other side.)
static void show(struct KonamiPicture* p) {
	enum { RIGHT = 2 * LEFT + WIDTH };
	const uint8_t* const codes = small.ram + CODES, * const how = small.ram + HOW;
	bool const turned = smallHw.turnX;
	unsigned const bank = smallIsOn(BANK);
	const struct ArcTiles* const tiles = &hw.tiles[bank], * const sprites = &hw.sprites[bank];
	const struct SmallLayer map = { tiles, SIDE, SIDE, cell };
	smallLayer(p, NULL, &map, turned ? -small.registers[SCROLL] : small.registers[SCROLL], 0);
	for (unsigned i = SPRITES; i-- > 0;) {
		uint8_t const code = codes[LIST + i];
		int x = codes[LIST + SPRITES + i], y = how[LIST + i];
		x = turned ? RIGHT - 8 - x : x, y = turned ? y - 64 : 224 - y;
		smallSprite(p, sprites, (code >> 2 | (code & 2u) << 5) % sprites->count, orcaSpritePens[SPRITE_FIRST + how[LIST + SPRITES + i] % SPRITE_SETS],
			false, (code & 1) != turned, x, y);
	}
	for (unsigned i = SIDE; i-- > 0;) {
		for (unsigned n = 0; n < 2; n++) {
			int const across = codes[turned ? ACROSS_TURNED - n : ACROSS + n], down = (int) i * 8;
			smallSprite(p, tiles, codes[(n ? COLUMN_1 : COLUMN_0) + i], orcaSpritePens[how[ACROSS + n] & 3], false, false,
				turned ? RIGHT - 8 - across : across, turned ? down - 32 : down);
		}
	}
}

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x5000);
	const struct ArcMemory* const proms = arcMemory("proms");
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + CODES, PART, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + HOW, PART, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0x8000 };
	if (!rom || !proms || proms->size < COLORS) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0x4FFF, rom, NULL);
	smallMap(MAIN, 0x8000, 0x87FF, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, 0xA000, 0xBFFF, small.ram + CODES, small.ram + CODES);
	smallMap(MAIN, 0xC000, 0xDFFF, small.ram + HOW, small.ram + HOW);
	smallColorsRound(proms->data, COLORS, arcMameLike);  // (MAME gives blue the weights that the upper two of three resistors have)
	orcaPensSet();
	return orcaTiles(&hw.tiles[0], "gfxbank1", 0, 0, 8, 8, 0, false) && orcaTiles(&hw.tiles[1], "gfxbank2", 0, 0, 8, 8, 0, false)
		&& orcaTiles(&hw.sprites[0], "gfxbank1", 0, 0, 8, 32, 0, false) && orcaTiles(&hw.sprites[1], "gfxbank2", 0, 0, 8, 32, 0, false);
}

static const struct SmallChip chips[] = { { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.5, .in = switchesIn }, { .kind = SMALL_S_END } };

static const struct SmallMachine machines[] = {
	{ .name = "funkybee", .hertz = ORCA_HERTZ_18, .dots = ORCA_DOTS, .lines = ORCA_LINES, .mameHertz = MAME_HERTZ, .mameLines = ORCA_LINES, .left = LEFT,
		.width = WIDTH, .seen = HEIGHT, .dogWaits = true, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .map = turnSet, .line = line, .show = show,
		.chips = chips, .ports = { "IN0", "IN1", "IN2", "DSW" }, .ramAt = 0x8000,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, mainIn, mainOut, false } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard funkybeeBoard = { "Orca funkybee", load, smallUnload, smallPower, smallFrame, smallMode };
