/* Copyright (c) Angelo Salese, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/sub.cpp (BSD-3-Clause). */

#include "sub.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// Two Z80s that leave each other bytes in two latches, and a picture with three bits a dot, whose colors go through a table. All of it is taken to come
// from its crystal of 18.432 MHz.
enum { MAIN_HERTZ = 3072000, PSG_HERTZ = 1536000, FIRST = 16, BLANK = 240, SIDE = 32, SPRITES = 32 };
enum { MAME_HERTZ = 60 * ORCA_LINES * ORCA_DOTS };
enum { MAIN, SOUND };                                 // processors
enum { DSW0, DSW1, SYSTEM, IN0 };                     // ports
enum { TO_SOUND, TO_MAIN, SOUND_NMI_ON };             // small.registers
enum { ASKS, UPRIGHT };                               // the switches
enum { RAM = 0, RAM_SIZE = 0x1000, HOW = 0x1000, CODES = 0x1400, LIST_0 = 0x1800, LIST_1 = 0x1900, SCROLLS = 0x1940, SOUND_RAM = 0x2000, SOUND_SIZE = 0x800,
	RAM_ALL = 0x2800 };                               // small.ram
enum { SETS = 0x80, DOTS = 8, TILE_SETS = 0x40, COLORS = 0x100, WINDOW = 33 };

static struct {
	struct ArcTiles tiles, sprites;
	uint16_t pens[SETS][DOTS], spritePens[SETS][DOTS];
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = !smallIsOn(UPRIGHT);
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0xF000: return smallPort(DSW0);
	case 0xF020: return smallPort(DSW1);
	case 0xF040: return smallPort(SYSTEM);
	case 0xF060: return smallPort(IN0);
	default: return at >= 0xD000 && at < 0xD040 ? small.ram[LIST_0 + (at & 0x3F)] : at >= 0xD800 && at < 0xD860 ? small.ram[LIST_1 + (at & 0x7F)] : 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE800 && at < 0xE808) {
		smallSwitch(at & 7, data);
		turnSet();
		if ((at & 7) == ASKS && !(data & 1)) {
			smallIrq(MAIN, false);
		}
	} else if (at >= 0xD000 && at < 0xD040) {
		small.ram[LIST_0 + (at & 0x3F)] = data;
	} else if (at >= 0xD800 && at < 0xD860) {
		small.ram[LIST_1 + (at & 0x7F)] = data;
	} else if (at == 0xE000) {
		smallWatchdog();
	}
}

static uint8_t mainIn(uint16_t port) {
	if (port & 0xFF) {
		return 0;
	}
	smallTo(SOUND);
	return small.registers[TO_MAIN];
}

static void mainOut(uint16_t port, uint8_t data) {
	if (!(port & 0xFF)) {
		smallTo(SOUND);
		small.registers[TO_SOUND] = data;
		smallIrq(SOUND, true);
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x6000) {
		small.registers[SOUND_NMI_ON] = data & 1;
		if (!(data & 1)) {
			smallNmi(SOUND, false);
		}
	}
}

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFE) {
	case 0x00:
		if (port & 1) {
			return 0;
		}
		smallIrq(SOUND, false);
		return small.registers[TO_SOUND];
	case 0x40: return smallSoundRead(0, 0);
	case 0x80: return smallSoundRead(1, 0);
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (!port) {
		small.registers[TO_MAIN] = data;
	} else if ((port & 0xFE) == 0x40 || (port & 0xFE) == 0x80) {
		smallSoundWrite(port >> 7, port & 1, data);
	}
}

static void line(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		smallIrq(MAIN, true);
	}
	if ((n + ORCA_LINES - BLANK) % (ORCA_LINES / 2) == 0 && small.registers[SOUND_NMI_ON]) {  // (twice a picture is a guess of MAME's)
		smallNmi(SOUND, true);
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { (small.ram[CODES + at] | (how & 0xE0u) << 3) % hw.tiles.count, hw.pens[TILE_SETS | (how & 0x1F)], false, false };
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, cell };
	struct KonamiClip score = konamiClip(p);
	bool const turned = smallHw.turnX;
	int16_t scrolls[SIDE];
	for (unsigned i = 0; i < SIDE; i++) {
		scrolls[i] = small.ram[SCROLLS + i];
	}
	smallLayerColumns(p, NULL, &map, 0, scrolls);
	for (unsigned i = 0; i < SPRITES; i++) {
		const uint8_t* const first = small.ram + LIST_0 + 2 * i, * const second = small.ram + LIST_1 + 2 * i;
		uint8_t const y = (uint8_t) (0xE0 - second[1]);
		uint8_t x = turned ? (uint8_t) (0xE0 - first[0]) : first[0];
		bool const flipX = turned, flipY = !(second[0] & 0x40);
		x = second[0] & 0x80 ? x : (uint8_t) (0xE0 - x);
		smallSprite(p, &hw.sprites, first[1] % hw.sprites.count, hw.spritePens[second[0] & 0x3F], flipX != turned, flipY != turned,
			turned ? 240 - x : x, turned ? 224 - y : y);
	}
	// The score's columns are in front of the sprites. (Where the picture is turned they are on its other side, and so on the same one here.)
	score.left = score.right - WINDOW;
	smallLayerColumns(p, &score, &map, 0, scrolls);
}

static bool tilesLoad(void) {
	const struct ArcMemory* const tiles = arcMemory("tiles"), * const sprites = arcMemory("sprites");
	if (!tiles || !sprites) {
		return false;
	}
	uint32_t const third = (uint32_t) tiles->size / 3 * 8, thirdSprites = (uint32_t) sprites->size / 3 * 8;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 3, .count = third / 64, .step = 64, .plane = { 2 * third, third, 0 } };
	struct ArcLayout sprite = { .width = 16, .height = 32, .planes = 3, .count = thirdSprites / 512, .step = 512, .plane = { 2 * thirdSprites, thirdSprites, 0 } };
	for (unsigned i = 0; i < 32; i++) {
		if (i < 8) {
			tile.x[i] = i, tile.y[i] = (7 - i) * 8;
		}
		if (i < 16) {
			sprite.x[i] = i < 8 ? 64 + i : i - 8;
		}
		sprite.y[i] = ((3 - i / 8) * 16 + 7 - i % 8) * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.sprites, sprites, &sprite);
}

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0xB000);
	const uint8_t* const program = smallRom(SOUND, 0, 0x4000);
	const struct ArcMemory* const proms = arcMemory("proms"), * const table = arcMemory("proms2");
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + HOW, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + CODES, 0x400, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + LIST_0, 0x40, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + LIST_1, 0x60, 0 };
	arcWatched[5] = (struct ArcWork) { small.ram + SOUND_RAM, SOUND_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0xB000 };
	if (!rom || !program || !proms || proms->size < 3 * COLORS || !table || table->size < 2 * SETS * DOTS) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0xAFFF, rom, NULL);
	smallMap(MAIN, 0xB000, 0xBFFF, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, 0xC000, 0xC7FF, small.ram + HOW, small.ram + HOW);
	smallMap(SOUND, 0x0000, 0x3FFF, program, NULL);
	smallMap(SOUND, 0x4000, 0x47FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	for (unsigned i = 0; i < COLORS; i++) {
		smallHw.colors[i] = (proms->data[i] & 15) * 0x110000u | (proms->data[COLORS + i] & 15) * 0x1100u | (proms->data[2 * COLORS + i] & 15) * 0x11u;
	}
	for (unsigned i = 0; i < SETS * DOTS; i++) {
		uint16_t const color = (uint16_t) ((table->data[SETS * DOTS + i] & 15) | (table->data[i] & 15) << 4);
		hw.pens[i / DOTS][i % DOTS] = color, hw.spritePens[i / DOTS][i % DOTS] = i % DOTS ? color : ARC_CLEAR;
	}
	return tilesLoad();
}

#define PSG { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.23 }
static const struct SmallChip chips[] = { PSG, PSG, { .kind = SMALL_S_END } };

static const struct SmallMachine machines[] = {
	{ .name = "sub", .hertz = ORCA_HERTZ_18, .dots = ORCA_DOTS, .lines = ORCA_LINES, .mameHertz = MAME_HERTZ, .mameLines = ORCA_LINES, .width = 256,
		.first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .map = turnSet, .line = line,
		.show = show, .chips = chips, .ports = { "DSW0", "DSW1", "SYSTEM", "IN0" }, .ramAt = 0xB000,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, mainIn, mainOut, false },
			{ SMALL_Z80, MAIN_HERTZ, "soundcpu", NULL, soundWrite, soundIn, soundOut, false } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard subBoard = { "Sigma sub", load, smallUnload, smallPower, smallFrame, smallMode };
