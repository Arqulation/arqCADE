/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/marineb.cpp (BSD-3-Clause). */

#include "marineb.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// A Z80, a map of 32 x 32 tiles whose columns on the left can scroll, and sprites of 16 x 16 and 32 x 32 dots, two bits to a dot. The sprites' list
// is in those rows of the map that aren't seen, 32 places to each half of an entry. small.ram has the memories where the program has them, less 8000.
enum { MAIN_HERTZ = 3000000, PSG_HERTZ = 1500000, FIRST = 16, BLANK = 240, SIDE = 32 };
enum { MAME_HERTZ = 60 * ORCA_LINES * ORCA_DOTS };
enum { MAIN };                                        // processors
enum { P1, P2, DSW, SYSTEM };                         // ports
enum { SCROLL, BANK_LOW, BANK_HIGH };                 // small.registers
enum { ASKS, TURNS_Y, TURNS_X };                      // the switches
enum { RAM_AT = 0x8000, RAM = 0, RAM_SIZE = 0x800, CODES = 0x0800, LIST = 0x0C00, LIST_SIZE = 0x40, HOW = 0x1000, RAM_ALL = 0x1400 };  // small.ram
enum { PLACES = 0x20 };                               // from a sprite's number to its place across, and from its place down to its colors
enum { WIDE = 4, NONE_0 = 0, NONE_2 = 2 };            // the first four sprites are large ones, two of which aren't there

struct Kind {                                         // what differs between the machines
	const char* name;
	uint8_t scrolled;                                 // how many columns scroll
	bool upright;                                     // the switches that turn the picture are on when it isn't turned
	bool irq;                                         // the blank asks by /INT, not by /NMI
	bool kicks;                                       // the watchdog is reset by a write, not by reading a port
	bool mirrored;                                    // sprites' places across count from the right
	int8_t shift;                                     // how far across sprites are from where the list says. (A dot more when the picture is turned.)
	void (*sprites)(struct KonamiPicture* p);
};
static struct {
	struct ArcTiles tiles, small, large;
	const struct Kind* kind;
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static void turnSet(void) {
	smallHw.turnX = smallIsOn(TURNS_X) != hw.kind->upright, smallHw.turnY = smallIsOn(TURNS_Y) != hw.kind->upright;
}

static bool isList(uint16_t at) {
	return at >= RAM_AT + LIST && at < RAM_AT + LIST + LIST_SIZE;
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0xA000: return smallPort(P2);
	case 0xA800: return smallPort(P1);
	case 0xB000: return smallPort(DSW);
	case 0xB800:
		if (!hw.kind->kicks) {
			smallWatchdog();
		}
		return smallPort(SYSTEM);
	default: return isList(at) ? small.ram[at - RAM_AT] : 0;
	}
}

static void mainSwitch(unsigned n, uint8_t data) {
	smallSwitch(n, data);
	turnSet();
	if (n == ASKS && !(data & 1)) {
		if (hw.kind->irq) {
			smallIrq(MAIN, false);
		} else {
			smallNmi(MAIN, false);
		}
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xA000 && at < 0xA008) {
		mainSwitch(at & 7, data);
		return;
	}
	switch (at) {
	case 0x9800: small.registers[SCROLL] = data; break;
	case 0x9A00: small.registers[BANK_LOW] = data & 1; break;
	case 0x9C00: small.registers[BANK_HIGH] = data & 1; break;
	case 0xB800:
		if (hw.kind->kicks) {
			smallWatchdog();
		}
		break;
	default:
		if (isList(at)) {
			small.ram[at - RAM_AT] = data;
		}
		break;
	}
}

static void oneOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 0x08 || port == 0x09) {
		smallSoundWrite(0, port & 1, data);
	}
}

static void twoOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 4) {
		smallSoundWrite(port >> 1, port & 1, data);
	}
}

static void line(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		if (hw.kind->irq) {
			smallIrq(MAIN, true);
		} else {
			smallNmi(MAIN, true);
		}
	}
}

// --- The picture ---

static unsigned bank(void) {
	return (unsigned) (small.registers[BANK_HIGH] << 1 | small.registers[BANK_LOW]) << 4;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[CODES + at] | (how & 0xC0u) << 2, orcaPens[(how & 15) | bank()], how & 0x20, how & 0x10 };
}

// Sprites aren't turned with the picture: the program puts them elsewhere by itself. (Here the whole picture is turned at its end, and so their places
// count from the other side until then.) at: where its number is among the map's; how: the same place among its colors.
static void sprite(struct KonamiPicture* p, const struct ArcTiles* t, const uint8_t* at, const uint8_t* how, uint32_t tile, unsigned set, int beside) {
	int const side = t->width;
	uint8_t const code = at[0];
	bool const turnX = smallHw.turnX, turnY = smallHw.turnY;
	int x = at[PLACES], y = how[0];
	bool flipX = code & 2, flipY = !(code & 1);
	if (hw.kind->mirrored) {
		x = 256 - side - x, flipX = !flipX;
	}
	x += hw.kind->shift + turnX;
	if (!turnY) {
		y = 256 - side - y, flipY = !flipY;
	}
	x = turnX ? 256 - side - x : x, flipX = flipX != turnX;
	y = turnY ? 256 - side - y : y, flipY = flipY != turnY;
	smallSprite(p, t, tile % t->count, orcaSpritePens[set], flipX, flipY, x + beside, y);
}

static void spritesMixed(struct KonamiPicture* p, unsigned low, unsigned high) {  // where the first eight and the others are
	for (unsigned i = 16; i-- > 0;) {
		unsigned const at = (i < 8 ? low : high) + i;
		uint8_t const code = small.ram[CODES + at];
		unsigned const set = (small.ram[HOW + at + PLACES] & 15) | bank();
		if (i == NONE_0 || i == NONE_2) {
			continue;
		}
		sprite(p, i < WIDE ? &hw.large : &hw.small, small.ram + CODES + at, small.ram + HOW + at,
			i < WIDE ? code >> 4 | (code & 0x0Cu) << 2 : code >> 2, set, 0);
	}
}

static void marinebSprites(struct KonamiPicture* p) {
	spritesMixed(p, 0x018, 0x3D0);
}

static void springerSprites(struct KonamiPicture* p) {
	spritesMixed(p, 0x010, 0x010);
}

static void changesSprites(struct KonamiPicture* p) {
	enum { SMALL_AT = 0x1A, SMALL_ONES = 6, LARGE_AT = 0x3DF };
	for (unsigned i = SMALL_ONES; i-- > 0;) {
		unsigned const at = SMALL_AT + i;
		sprite(p, &hw.small, small.ram + CODES + at, small.ram + HOW + at, small.ram[CODES + at] >> 2, (small.ram[HOW + at + PLACES] & 15) | bank(), 0);
	}
	for (int beside = 0; beside >= -256; beside -= 256) {  // it goes out on one side and comes in on the other
		sprite(p, &hw.large, small.ram + CODES + LARGE_AT, small.ram + HOW + LARGE_AT, small.ram[CODES + LARGE_AT] >> 4,
			small.ram[HOW + LARGE_AT + PLACES] & (ORCA_SETS - 1), smallHw.turnX ? -beside : beside);
	}
}

static void hoccerSprites(struct KonamiPicture* p) {  // the board turns these by itself
	enum { AT = 0x18, ONES = 8 };
	for (unsigned i = ONES; i-- > 0;) {
		unsigned const at = AT + i;
		const uint8_t* const how = small.ram + HOW + at;
		int const x = small.ram[LIST + at + PLACES];
		uint8_t const code = small.ram[LIST + at];
		smallSprite(p, &hw.small, (code >> 2) % hw.small.count, orcaSpritePens[how[PLACES] & 15], code & 2, code & 1, x, 240 - how[0]);
	}
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, cell };
	int16_t scrolls[SIDE] = { 0 };
	for (unsigned i = 0; i < hw.kind->scrolled; i++) {
		scrolls[i] = small.registers[SCROLL];
	}
	smallLayerColumns(p, NULL, &map, 0, scrolls);
	hw.kind->sprites(p);
}

// --- The machines ---

static const struct Kind kinds[] = {
	{ .name = "marineb", .scrolled = 24, .sprites = marinebSprites },
	{ .name = "changes", .scrolled = 26, .sprites = changesSprites },
	{ .name = "springer", .upright = true, .mirrored = true, .shift = -1, .sprites = springerSprites },
	{ .name = "hoccer", .sprites = hoccerSprites },
	{ .name = "hopprobo", .shift = -1, .sprites = springerSprites },
	{ .name = "wanted", .irq = true, .kicks = true, .mirrored = true, .shift = -1, .sprites = springerSprites },
	{ .name = "bcruzm12", .irq = true, .kicks = true, .mirrored = true, .shift = -1, .upright = true, .sprites = springerSprites },
};

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x8000);
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		hw.kind = !strcmp(smallHw.machine->name, kinds[i].name) ? &kinds[i] : hw.kind;
	}
	bool const fours = hw.kind->sprites == changesSprites || hw.kind->sprites == hoccerSprites;  // a sprite's four dots share a byte
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + CODES, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + HOW, 0x400, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + LIST, LIST_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, RAM_AT };
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0x8000, 0x8BFF, small.ram, small.ram);
	smallMap(MAIN, 0x9000, 0x93FF, small.ram + HOW, small.ram + HOW);
	orcaPensSet();
	return rom && orcaColors() && orcaTiles(&hw.tiles, "tiles", 0, 0, 8, 8, 0, hw.kind->irq)
		&& orcaTiles(&hw.small, "sprites", 0, 64, 16, 16, fours ? 0 : 0x2000, false)
		&& (hw.kind->sprites == hoccerSprites || orcaTiles(&hw.large, "sprites", fours ? 0x1000 : 0, 0, 32, 32, fours ? 0 : 0x2000, false));
}

static const struct SmallChip oneChip[] = { { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.5 }, { .kind = SMALL_S_END } };
static const struct SmallChip twoChips[] = { { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.25 }, { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.25 },
	{ .kind = SMALL_S_END } };

#define MACHINE .hertz = ORCA_HERTZ_12, .dots = ORCA_DOTS, .lines = ORCA_LINES, .mameHertz = MAME_HERTZ, .mameLines = ORCA_LINES, .width = 256, \
	.first = FIRST, .seen = BLANK - FIRST, .dogBlanks = 16, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .line = line, .show = show, .map = turnSet, \
	.ports = { "P1", "P2", "DSW", "SYSTEM" }, .ramAt = RAM_AT
#define ONE(NAME) { MACHINE, .name = NAME, .chips = oneChip, .cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, oneOut, false } } }
#define TWO(NAME) { MACHINE, .name = NAME, .chips = twoChips, .cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, twoOut, false } } }

static const struct SmallMachine machines[] = {
	ONE("marineb"), ONE("changes"), ONE("springer"), ONE("hoccer"), ONE("hopprobo"), TWO("wanted"), TWO("bcruzm12"),
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard marinebBoard = { "Orca marineb", load, smallUnload, smallPower, smallFrame, smallMode };
