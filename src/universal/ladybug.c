/* Copyright (c) Nicola Salmoria, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/ladybug.cpp, ladybug_video.cpp and sraider.cpp (BSD-3-Clause). */

#include "ladybug.h"
#include "universal.h"

#include <stdlib.h>
#include <string.h>

// A Z80 with two SN76489s; and a later board with the same video part, whose second Z80 has five of them. sraider adds stars and lines to it.
enum { HERTZ = 4000000 };
enum { MAIN, SUB };                                   // processors
enum { IN0, IN1, DSW0, DSW1, IN2, COINS, ONE, OTHER };  // ports
enum { FIVE = 0x1F, COCKTAIL = 0x20, IN_BLANK = 0x80, IN_PICTURE = 0x40 };  // bits of theirs
enum { COINS_WERE, LOW, HIGH, GRID };                 // small.registers
enum { TURNED };                                      // the switches
enum { RAM = 0, RAM_SIZE = 0x1000, SPRITES = 0x1000, SPRITES_SIZE = 0x400, MAP = 0x1400, MAP_SIZE = 0x800, HOW = MAP + 0x400, SUB_RAM = 0x1C00,
	SUB_RAM_SIZE = 0x400, COLUMNS = 0x2000, COLUMNS_SIZE = 0x100, RAM_ALL = 0x2100 };  // small.ram
enum { SIDE = 32, GROUP = 0x40, FIRST_GROUP = 2, GROUPS = 15 };
enum { GRID_COLOR = 2 * UNIVERSAL_COLORS, STARS_RIGHT = 0xD8 };

static struct UniversalStars stars;
static uint32_t noise;                                // what MAME takes for the noise of sraider's two oscillators
static struct {
	struct ArcTiles tiles, small, large, grid;
	uint8_t* opcodes;
} hw;

// --- What the processors see ---

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNED);
}

// A cabinet for two at one side has one stick for both.
static uint8_t playerIn(unsigned port, bool second) {
	uint8_t const in = smallPort(port);
	if (smallHw.port[ONE] == smallHw.port[OTHER]) {
		return in;                                    // (this game's port has the switches themselves)
	}
	return (uint8_t) ((in & ~FIVE) | (smallPort(second && (smallPort(DSW0) & COCKTAIL) ? OTHER : ONE) & FIVE));
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0x9000: return playerIn(IN0, false);
	case 0x9001: return (uint8_t) ((playerIn(IN1, true) & ~(IN_BLANK | IN_PICTURE)) | (universalBlank() ? IN_BLANK : IN_PICTURE));
	case 0x9002: return smallPort(DSW0);
	case 0x9003: return smallPort(DSW1);
	case 0xE000: return smallPort(IN2);
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xA000 && at < 0xA008) {
		smallSwitch(at & 7, data);
		turnSet();
	} else if (at >= 0xB000 && at < 0xD000) {
		smallSoundWrite(at >= 0xC000, 0, data);
	}
}

static uint8_t raiderRead(uint16_t at) {
	enum { GUARD = 5, ANSWER = 0x3E };                // (of a PAL that nobody has read: the program goes on with this)
	if (at < 0x8000 || at >= 0xA000) {
		return 0;
	}
	switch (at & 7) {
	case 0: return smallPort(IN0);
	case 1: return smallPort(IN1);
	case 2: return smallPort(DSW0);
	case 3: return smallPort(DSW1);
	case GUARD: return ANSWER;
	default: return 0;
	}
}

static void raiderWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0xA000 && (at & 7) >= 6) {
		smallTo(SUB);
		small.registers[(at & 7) == 6 ? LOW : HIGH] = data;
	}
}

static uint8_t subRead(uint16_t at) {
	switch (at >> 13) {
	case 4: return small.registers[LOW];
	case 5: return small.registers[HIGH];
	case 6:
		noise = 1664525 * noise + 1013904223;
		return noise >> 16 & 3;
	default: return 0;
	}
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xE400) {
		small.ram[COLUMNS + (at & 0xFF)] = data;
	} else if (at >= 0xE800 && at < 0xF000) {
		small.registers[GRID] = data >> 4 & 7;
		smallSwitch(TURNED, data >> 7);
		turnSet();
		universalStarsOn(&stars, data & 8);
		stars.speed = (uint8_t) ((data - 1) & 7);     // (MAME: "there must be a subtle clocking difference" to the other boards with these stars)
	}
}

static uint8_t subIn(uint16_t port) {
	(void) port;
	return 0;
}

static void subOut(uint16_t port, uint8_t data) {
	unsigned const chip = port >> 3 & 31;
	if (chip < 5) {                                   // (28 to 3F switch resistors behind them, which nobody has traced)
		smallSoundWrite(chip, 0, data);
	}
}

// --- The picture ---

static void line(unsigned n) {
	if (n == UNIVERSAL_BLANK) {
		uint8_t const now = smallPort(COINS) & 3;     // the coins' switches are the processor's interrupts themselves
		smallNmi(MAIN, now & 1);
		if (now & ~small.registers[COINS_WERE] & 2) {
			smallIrqOnce(MAIN);
		}
		small.registers[COINS_WERE] = now;
	}
}

static void raiderLine(unsigned n) {
	if (n == UNIVERSAL_BLANK) {
		smallIrqOnce(MAIN);
		smallIrqOnce(SUB);
	} else if (n == UNIVERSAL_FIRST) {
		universalStarsNext(&stars);
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[MAP + at] | (how & 8u) << 5, universalPens[how & 7], false, false };
}

// The sprites are in groups for each 16 lines from the top of 256, and a group ends at the first that is 0.
static void sprite(struct KonamiPicture* p, const uint8_t* s, unsigned group) {
	bool const turned = smallHw.turnX, large = s[0] & 0x40;
	const struct ArcTiles* const tiles = large ? &hw.large : &hw.small;
	unsigned const code = s[1] | (s[2] & 0x10u) << 4;
	int const side = large ? 16 : 8;
	int x = s[3], y = (int) (group * 16 | (s[0] & 15)) - (large ? 8 : 0);
	x = turned ? UNIVERSAL_RIGHT + 1 - side - x : x, y = turned ? UNIVERSAL_BOTTOM + 1 - side - y : y;
	smallSprite(p, tiles, large ? code >> 2 : code, universalSpritePens[s[2] & 15], !(s[0] & 0x20) == turned, !(s[0] & 0x10) == turned, x, y);
}

static void mapShow(struct KonamiPicture* p) {
	static const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, cell };
	int16_t scroll[SIDE];
	for (unsigned row = 0; row < SIDE; row++) {
		int const by = small.ram[MAP + ((row & 3) << 5 | row >> 2)];
		scroll[row] = (int16_t) (smallHw.turnX ? -by : by);
	}
	smallLayerRows(p, NULL, &map, scroll, 0);
	for (unsigned group = GROUPS; group-- > FIRST_GROUP;) {
		const uint8_t* const list = small.ram + SPRITES + group * GROUP;
		unsigned count = 0;
		while (count < GROUP && list[count]) {
			count += 4;
		}
		while (count) {
			count -= 4;
			if (list[count] & 0x80) {
				sprite(p, list + count, group);
			}
		}
	}
}

static void show(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	mapShow(p);
}

// Lines that stand still, the lower half's being the upper one's mirrored
static struct ArcCell gridCell(unsigned column, unsigned row) {
	static uint16_t const pens[2] = { ARC_CLEAR, GRID_COLOR };
	return (struct ArcCell) { (row < SIDE / 2 ? row : SIDE - 1 - row) * SIDE + column, pens, false, row >= SIDE / 2 };
}

static void raiderShow(struct KonamiPicture* p) {
	static const struct SmallLayer grid = { &hw.grid, SIDE, SIDE, gridCell };
	struct KonamiClip const c = konamiClip(p);
	uint8_t const color = small.registers[GRID];
	konamiPictureFill(p, 0);
	universalStarsShow(&stars, p, false, STARS_RIGHT);
	smallHw.colors[GRID_COLOR] = (color & 4 ? 0xFF0000u : 0) | (color & 2 ? 0xFF00u : 0) | (color & 1 ? 0xFFu : 0);
	smallLayer(p, NULL, &grid, 0, 0);
	for (int x = c.left; x < c.right; x++) {
		for (int y = small.ram[COLUMNS + x] ? c.top : c.bottom; y < c.bottom; y++) {
			p->dots[(y - p->top) * p->width + x - p->left] = GRID_COLOR;
		}
	}
	mapShow(p);
}

// --- Loading ---

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	arcTilesFree(&hw.grid);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

#define EIGHT(from, step) (from), (from) + (step), (from) + 2 * (step), (from) + 3 * (step), (from) + 4 * (step), (from) + 5 * (step), \
	(from) + 6 * (step), (from) + 7 * (step)

static bool videoLoad(const struct UniversalColors* colors) {
	static const struct ArcLayout letters = { 8, 8, 2, 512, 64, { 0, 512 * 64 }, { EIGHT(7, -1) }, { EIGHT(0, 8) } };
	static const struct ArcLayout small8 = { 8, 8, 2, 512, 128, { 1, 0 }, { EIGHT(0, 2) }, { EIGHT(7 * 16, -16) } };
	static const struct ArcLayout large16 = { 16, 16, 2, 128, 512, { 1, 0 }, { EIGHT(0, 2), EIGHT(128, 2) }, { EIGHT(23 * 16, -16), EIGHT(7 * 16, -16) } };
	const struct ArcMemory* const sprites = arcMemory("gfx2");
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + MAP, MAP_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + SUB_RAM, SUB_RAM_SIZE, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + COLUMNS, COLUMNS_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0x6000 };
	return universalColors(colors) && arcTilesLoad(&hw.tiles, arcMemory("gfx1"), &letters) && arcTilesLoad(&hw.small, sprites, &small8)
		&& arcTilesLoad(&hw.large, sprites, &large16);
}

static bool boardLoad(void) {
	static const struct UniversalColors colors = { { { 0, 5 }, { 2, 6 }, { 4, 7 } }, true, false };
	const uint8_t* const rom = smallRom(MAIN, 0, 0x6000);
	if (!rom || !videoLoad(&colors)) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0x5FFF, rom, NULL);
	smallMap(MAIN, 0x6000, 0x6FFF, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, 0x7000, 0x73FF, NULL, small.ram + SPRITES);
	smallMap(MAIN, 0xD000, 0xD7FF, small.ram + MAP, small.ram + MAP);
	return true;
}

// dorodon's opcodes go through a table, which is a ROM of its board's.
static bool dorodonLoad(void) {
	enum { SIZE = 0x6000 };
	const struct ArcMemory* const table = arcMemory("user1");
	const uint8_t* const rom = smallRom(MAIN, 0, SIZE);
	hw.opcodes = malloc(SIZE);
	if (!rom || !table || table->size < 256 || !hw.opcodes || !boardLoad()) {
		return false;
	}
	for (unsigned i = 0; i < SIZE; i++) {
		hw.opcodes[i] = table->data[rom[i]];
	}
	for (unsigned page = 0; page < SIZE >> 8; page++) {
		smallHw.busZ80[MAIN].fetch[page] = hw.opcodes + (page << 8);
	}
	return true;
}

static bool raiderLoad(void) {
	static const struct UniversalColors colors = { { { 3, 0 }, { 5, 4 }, { 7, 6 } }, true, false };
	static const struct ArcLayout lines = { 8, 8, 1, 512, 64, { 0 }, { EIGHT(7, -1) }, { EIGHT(0, 8) } };
	const uint8_t* const rom = smallRom(MAIN, 0, 0x6000), * const second = smallRom(SUB, 0, 0x6000);
	bool const alone = !arcMemory("gfx3");            // mrsdyna, which has neither the lines nor the stars
	if (!rom || !second || !videoLoad(&colors) || (!alone && !arcTilesLoad(&hw.grid, arcMemory("gfx3"), &lines))) {
		return false;
	}
	universalStarsLoad();
	arcStatePart(&stars, sizeof(stars), NULL);
	arcStatePart(&noise, sizeof(noise), NULL);
	smallMap(MAIN, 0x0000, 0x5FFF, rom, NULL);
	smallMap(MAIN, 0x6000, 0x6FFF, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, 0x7000, 0x73FF, NULL, small.ram + SPRITES);
	smallMap(MAIN, 0xD000, 0xD7FF, NULL, small.ram + MAP);
	smallMap(SUB, 0x0000, 0x5FFF, second, NULL);
	smallMap(SUB, 0x6000, 0x63FF, small.ram + SUB_RAM, small.ram + SUB_RAM);
	smallMap(SUB, 0x6400, 0x67FF, small.ram + SUB_RAM, small.ram + SUB_RAM);
	return true;
}

static void raiderPower(void) {
	memset(&stars, 0, sizeof(stars));
	noise = 0x9D14ABD7;
}

#define SN(level) { .kind = SMALL_S_SN, .hertz = HERTZ, .gain = level }
static const struct SmallChip two[] = { SN(0.5), SN(0.5), { .kind = SMALL_S_END } };
static const struct SmallChip five[] = { SN(0.2), SN(0.2), SN(0.2), SN(0.2), SN(0.2), { .kind = SMALL_S_END } };

#define LADYBUG(set, loads) { .name = set, UNIVERSAL_PICTURE, .ram = RAM_ALL, .load = loads, .unload = unload, .map = turnSet, .line = line, .show = show, \
		.chips = two, .ports = { "IN0", "IN1", "DSW0", "DSW1", "IN2", "COIN", "CONTP1", "CONTP2" }, .ramAt = 0x6000, \
		.cpus = { { SMALL_Z80, HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false } } }
#define SRAIDER(set, shows) { .name = set, UNIVERSAL_PICTURE, .ram = RAM_ALL, .load = raiderLoad, .unload = unload, .power = raiderPower, .map = turnSet, \
		.line = raiderLine, .show = shows, .chips = five, .ports = { "IN0", "IN1", "DSW0", "DSW1" }, .ramAt = 0x6000, \
		.cpus = { { SMALL_Z80, HERTZ, "maincpu", raiderRead, raiderWrite, NULL, NULL, false }, \
			{ SMALL_Z80, HERTZ, "sub", subRead, subWrite, subIn, subOut, false } } }
static const struct SmallMachine machines[] = {
	LADYBUG("ladybug", boardLoad),
	LADYBUG("dorodon", dorodonLoad),
	SRAIDER("sraider", raiderShow),
	SRAIDER("mrsdyna", show),
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard ladybugBoard = { "Universal ladybug", load, smallUnload, smallPower, smallFrame, smallMode };
