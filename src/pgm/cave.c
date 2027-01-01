/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/cave.cpp and cave_v.cpp (BSD-3-Clause). */

// The boards of 1994 to 2001 with NEC's 013 and 038: a 68000, one sprite chip (sprite013.c) and one to four tile chips (tile038.c), and a
// serial EEPROM for the settings. Cave's own have a YMZ280B, the others what cavesound.c has. Every game has its chips at addresses of its own,
// so what is where is a list for each.
//
// The picture. A dot is that of the tile with the highest priority; among those with the same, of the layer with the highest order; and then of
// the later layer. A sprite's dot is in front of tiles whose priority is lower than its own.
//
// The interrupt comes when the sprites are drawn. How long that is before the picture starts isn't known: MAME, which makes a picture at the
// blank all at once, has a time for each game at which its layers and sprites go together, and that is kept here.

#include "cave.h"
#include "../eeprom.h"
#include "../ymz280b.h"
#include "cavesound.h"
#include "sprite013.h"
#include "tile038.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 16000000, TICKS_US = BASE_HERTZ / 1000000, FRAME_US = 17376, TICKS_FRAME = FRAME_US * TICKS_US,  // 271.5 lines of 64 us
	BLANK_US = 2000, HOPPER_US = 200000, DOG_US = 3000000, AGAIN_US = 1000, SPIN = 800,
	HIGH = 240, WIDTH_MOST = 384, COLORS = 0x8000, LAYERS = 4, SPARE = 0xC000, ODD = 4, AREAS = 28,
};
#define NEVER INT64_MAX

enum Kind {
	END,
	ROM, USER,                    // the program, by the address; and the region of data beside it
	WORK, SPRITES, COLOR, OTHER,  // OTHER: memory that nothing but the program reads; n: from which 32 KB of it on
	BLIND_SPRITES, BLIND_COLOR, BLIND_LAYER,  // memory that the program can only write
	LAYER, SMALL,                 // a 038's memory, n; one that has nothing but the small tiles' map, over and over
	TWICE,                        // the upper half of one: the small tiles' map to read, and the lower half to write
	// What isn't memory
	REGS, REGS_ORDER, REGS_BLIND,  // a 038's registers, n; with the order as one of four bits; that the program can only write
	VIDEO,                        // the 013's registers
	PORT, PORT_DOG,               // an input port, n; one whose writes are the watchdog's
	YMZ, OKI, PARTS,              // the sound chips on the lower half of the bus, n, and an NMK112
	WORD, ANSWER,                 // to the sound side and back, where they aren't with the 013's registers
	DOG,
	SETTINGS, SETTINGS_FREE,      // the EEPROM and the coin locks, on the upper half; without the locks
	SETTINGS_BANK, SETTINGS_ASIDE,  // with the tiles' bank on bit 0; only when bit 0 is 0
	SETTINGS_LOW,                 // on the lower half, with the locks elsewhere
	SETTINGS_HOPPER, SETTINGS_BARE,  // with a hopper on the upper half; without locks on the lower
	SETTINGS_READ,                // the EEPROM's output on a port of its own
	LAMPS,                        // a hopper with lamps
	ODD_WORD,                     // a word of memory, n
};
struct Place {
	uint8_t kind, n;
	uint32_t first, last;
};
enum Dots { NO_LAYER, FOUR, FOUR_FAR, SIX, SIX_SPLIT, EIGHT };  // bits to a dot. FOUR_FAR: with 256 color numbers to a color
enum SpriteDots { LOW_FIRST, HIGH_FIRST, BYTES };                // which of a byte's two dots comes first; or eight bits to a dot
enum Lines { STRAIGHT, LINES_MAZINGER, LINES_SAILORMN, LINES_PWRINST2 };  // how the sprites' ROMs are wired
struct Machine {
	const char* name;
	enum CaveSound sound;
	uint32_t okiHertz;
	uint32_t ymzHertz;
	uint32_t hertz;               // the 68000's
	int16_t wide;                 // the screen's dots, with those that aren't seen
	int16_t left, width, height;  // and what is
	uint16_t ahead;               // how many microseconds before MAME's blank the interrupt comes
	uint16_t colors, background;
	uint16_t spriteColor, spriteEach;  // the sprites' first color number, and how many each of their colors has
	uint8_t spriteDots, lines;
	bool plain;                   // the sprites are of the older kind, without a size
	bool late;                    // they come from the list that was chosen a frame ago
	bool second;                  // another interrupt at the blank's end
	bool link;                    // the sound side is at the 013's registers
	bool dog;                     // a watchdog, that is started with the board
	bool again;                   // a circuit starts the 68000 a second time, soon after the first
	bool battery;                 // the work RAM is kept
	bool bets;                    // three buttons bet by pressing two of the panel's switches
	uint8_t level;
	uint8_t outPort, hopperPort;  // the port with the EEPROM's output, and that with the hopper's
	uint16_t outBit, hopperBit;
	struct { uint8_t dots; uint16_t color; } layer[LAYERS];
	struct Place places[AREAS];
};

#define PLACES_NAMCO(layer, regs, color, in, video) { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { SPRITES, 0, 0x200000, 0x20FFFF }, \
	{ LAYER, 0, layer, layer + 0x7FFF }, { REGS_BLIND, 0, regs, regs + 5 }, { COLOR, 0, color, color + 0xFFFF }, { PORT, 0, in, in + 1 }, { PORT, 1, in + 2, in + 3 }, \
	{ VIDEO, 0, video, video + 0x7F }, { OKI, 0, 0x800000, 0x800001 }, { LAMPS, 0, 0xC00000, 0xC00001 }, { SETTINGS_BARE, 0, 0xE00000, 0xE00001 }
#define MACHINE_NAMCO .hertz = 14000000, .sound = CAVE_MSM6295, .ahead = FRAME_US, .colors = 0x8000, .background = 0x7F00, .spriteEach = 256, \
	.late = true, .second = true, .dog = true, .battery = true, .level = 1, .outPort = 0, .outBit = 8, .hopperPort = 0, .hopperBit = 0x80, \
	.layer = { { EIGHT, 0x4000 } }
#define VIEW_320 .wide = 320, .left = 0, .width = 320, .height = 240
#define VIEW_NAMCO .wide = 512, .left = 0x80, .width = 320, .height = 240
#define CAVES .hertz = 16000000, .sound = CAVE_YMZ280B, .ymzHertz = 16934400, .level = 1, .outPort = 1
#define THREE_EIGHT .layer = { { EIGHT, 0x4000 }, { EIGHT, 0x4000 }, { EIGHT, 0x4000 } }
#define PLACES_KOROKORO(video, work) { ROM, 0, 0x000000, 0x07FFFF }, { BLIND_LAYER, 0, 0x100000, 0x107FFF }, { REGS_BLIND, 0, 0x140000, 0x140005 }, \
	{ BLIND_SPRITES, 0, 0x180000, 0x187FFF }, { VIDEO, 0, video, video + 0x7F }, { BLIND_COLOR, 0, 0x200000, 0x207FFF }, { YMZ, 0, 0x240000, 0x240003 }, \
	{ PORT, 0, 0x280000, 0x280001 }, { PORT, 1, 0x280002, 0x280003 }, { SETTINGS_HOPPER, 0, 0x28000A, 0x28000B }, { WORK, 0, work, work + 0xFFFF }
#define MACHINE_KOROKORO .hertz = 16000000, .sound = CAVE_YMZ280B, .ymzHertz = 16934400, .wide = 320, .left = 0, .width = 318, .height = 239, .ahead = 2000, \
	.colors = 0x4000, .background = 0x7F0, .spriteColor = 0x3C00, .spriteEach = 16, .level = 2, .outPort = 1, .outBit = 0x1000, .hopperPort = 0, .hopperBit = 0x8000, \
	.layer = { { FOUR, 0x400 } }

static const struct Machine machines[] = {
	{ "dfeveron", CAVES, .outBit = 0x800, VIEW_320, .ahead = 100, .colors = 0x800, .background = 0x3F0, .spriteEach = 16, .layer = { { FOUR, 0x400 }, { FOUR, 0x400 } }, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { YMZ, 0, 0x300000, 0x300003 }, { SPRITES, 0, 0x400000, 0x40FFFF },
		{ LAYER, 0, 0x500000, 0x507FFF }, { LAYER, 1, 0x600000, 0x607FFF }, { COLOR, 0, 0x708000, 0x708FFF }, { OTHER, 0, 0x710000, 0x710FFF },
		{ VIDEO, 0, 0x800000, 0x80007F }, { REGS, 0, 0x900000, 0x900005 }, { REGS, 1, 0xA00000, 0xA00005 }, { PORT, 0, 0xB00000, 0xB00001 },
		{ PORT, 1, 0xB00002, 0xB00003 }, { SETTINGS, 0, 0xC00000, 0xC00001 } } },
	{ "ddonpach", CAVES, .outBit = 0x800, VIEW_320, .ahead = 90, .colors = 0x8000, .background = 0x7F00, .spriteEach = 256, .spriteDots = HIGH_FIRST, .plain = true,
		.layer = { { FOUR_FAR, 0x4000 }, { FOUR_FAR, 0x4000 }, { EIGHT, 0x4000 } }, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { YMZ, 0, 0x300000, 0x300003 }, { SPRITES, 0, 0x400000, 0x40FFFF },
		{ LAYER, 0, 0x500000, 0x507FFF }, { LAYER, 1, 0x600000, 0x607FFF }, { SMALL, 2, 0x700000, 0x70FFFF }, { VIDEO, 0, 0x800000, 0x80007F },
		{ REGS, 0, 0x900000, 0x900005 }, { REGS, 1, 0xA00000, 0xA00005 }, { REGS, 2, 0xB00000, 0xB00005 }, { COLOR, 0, 0xC00000, 0xC0FFFF },
		{ PORT, 0, 0xD00000, 0xD00001 }, { PORT, 1, 0xD00002, 0xD00003 }, { SETTINGS, 0, 0xE00000, 0xE00001 } } },
	{ "donpachi", .hertz = 16000000, .sound = CAVE_NMK112, .level = 1, .outPort = 1, .outBit = 0x800, VIEW_320, .ahead = 90, .colors = 0x800, .background = 0x7F0,
		.spriteEach = 16, .spriteDots = HIGH_FIRST, .plain = true, .layer = { { FOUR, 0x400 }, { FOUR, 0x400 }, { FOUR, 0x400 } }, .places = {
		{ ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { LAYER, 1, 0x200000, 0x207FFF }, { LAYER, 0, 0x300000, 0x307FFF },
		{ SMALL, 2, 0x400000, 0x407FFF }, { SPRITES, 0, 0x500000, 0x50FFFF }, { REGS, 1, 0x600000, 0x600005 }, { REGS, 0, 0x700000, 0x700005 },
		{ REGS, 2, 0x800000, 0x800005 }, { VIDEO, 0, 0x900000, 0x90007F }, { COLOR, 0, 0xA08000, 0xA08FFF }, { OKI, 0, 0xB00000, 0xB00003 },
		{ OKI, 1, 0xB00010, 0xB00013 }, { PARTS, 0, 0xB00020, 0xB0002F }, { PORT, 0, 0xC00000, 0xC00001 }, { PORT, 1, 0xC00002, 0xC00003 },
		{ SETTINGS, 0, 0xD00000, 0xD00001 } } },
	{ "esprade", CAVES, .outBit = 0x800, VIEW_320, .ahead = 2000, .colors = 0x8000, .background = 0x7F00, .spriteEach = 256, .spriteDots = BYTES, THREE_EIGHT, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { YMZ, 0, 0x300000, 0x300003 }, { SPRITES, 0, 0x400000, 0x40FFFF },
		{ LAYER, 0, 0x500000, 0x507FFF }, { LAYER, 1, 0x600000, 0x607FFF }, { LAYER, 2, 0x700000, 0x707FFF }, { VIDEO, 0, 0x800000, 0x80007F },
		{ REGS, 0, 0x900000, 0x900005 }, { REGS, 1, 0xA00000, 0xA00005 }, { REGS, 2, 0xB00000, 0xB00005 }, { COLOR, 0, 0xC00000, 0xC0FFFF },
		{ PORT, 0, 0xD00000, 0xD00001 }, { PORT, 1, 0xD00002, 0xD00003 }, { SETTINGS, 0, 0xE00000, 0xE00001 } } },
	{ "gaia", .hertz = 16000000, .sound = CAVE_YMZ280B, .ymzHertz = 16000000, .level = 1, .wide = 320, .left = 0, .width = 320, .height = 224, .ahead = 2000,
		.colors = 0x8000, .background = 0x7F00, .spriteEach = 256, THREE_EIGHT, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { YMZ, 0, 0x300000, 0x300003 }, { SPRITES, 0, 0x400000, 0x40FFFF },
		{ LAYER, 0, 0x500000, 0x507FFF }, { OTHER, 0, 0x508000, 0x50FFFF }, { LAYER, 1, 0x600000, 0x607FFF }, { OTHER, 1, 0x608000, 0x60FFFF },
		{ LAYER, 2, 0x700000, 0x707FFF }, { OTHER, 2, 0x708000, 0x70FFFF }, { VIDEO, 0, 0x800000, 0x80007F }, { REGS, 0, 0x900000, 0x900005 },
		{ REGS, 1, 0xA00000, 0xA00005 }, { REGS, 2, 0xB00000, 0xB00005 }, { COLOR, 0, 0xC00000, 0xC0FFFF }, { PORT, 0, 0xD00010, 0xD00011 },
		{ PORT, 1, 0xD00012, 0xD00013 }, { PORT_DOG, 2, 0xD00014, 0xD00015 } } },
	{ "guwange", CAVES, .outBit = 0x80, VIEW_320, .ahead = 2000, .colors = 0x8000, .background = 0x7F00, .spriteEach = 256, .spriteDots = BYTES, THREE_EIGHT, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x200000, 0x20FFFF }, { VIDEO, 0, 0x300000, 0x30007F }, { SPRITES, 0, 0x400000, 0x40FFFF },
		{ LAYER, 0, 0x500000, 0x507FFF }, { LAYER, 1, 0x600000, 0x607FFF }, { LAYER, 2, 0x700000, 0x707FFF }, { YMZ, 0, 0x800000, 0x800003 },
		{ REGS, 0, 0x900000, 0x900005 }, { REGS, 1, 0xA00000, 0xA00005 }, { REGS, 2, 0xB00000, 0xB00005 }, { COLOR, 0, 0xC00000, 0xC0FFFF },
		{ SETTINGS_LOW, 0, 0xD00010, 0xD00011 }, { PORT, 1, 0xD00012, 0xD00013 } } },
	{ "hotdogst", .hertz = 16000000, .sound = CAVE_HOTDOGST, .level = 1, .outPort = 1, .outBit = 0x800, .link = true, .wide = 384, .left = 0, .width = 384, .height = 240,
		.ahead = 2000, .colors = 0x800, .background = 0x3F0, .spriteEach = 16, .layer = { { FOUR, 0 }, { FOUR, 0 }, { FOUR, 0 } }, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x300000, 0x30FFFF }, { COLOR, 0, 0x408000, 0x408FFF }, { LAYER, 0, 0x880000, 0x887FFF },
		{ LAYER, 1, 0x900000, 0x907FFF }, { LAYER, 2, 0x980000, 0x987FFF }, { VIDEO, 0, 0xA80000, 0xA8007F }, { REGS, 0, 0xB00000, 0xB00005 },
		{ REGS, 1, 0xB80000, 0xB80005 }, { REGS, 2, 0xC00000, 0xC00005 }, { PORT, 0, 0xC80000, 0xC80001 }, { PORT, 1, 0xC80002, 0xC80003 },
		{ SETTINGS_FREE, 0, 0xD00000, 0xD00001 }, { SPRITES, 0, 0xF00000, 0xF0FFFF } } },
	{ "korokoro", MACHINE_KOROKORO, .places = { PLACES_KOROKORO(0x1C0000, 0x300000) } },
	{ "crusherm", MACHINE_KOROKORO, .places = { PLACES_KOROKORO(0x300000, 0x340000) } },
	{ "mazinger", .hertz = 16000000, .sound = CAVE_MAZINGER, .level = 1, .outPort = 1, .outBit = 0x800, .link = true, .wide = 384, .left = 0, .width = 384, .height = 240,
		.ahead = 2100, .colors = 0x4000, .background = 0x3F0, .spriteEach = 16, .lines = LINES_MAZINGER, .late = true, .second = true, .dog = true,
		.layer = { { FOUR, 0 }, { SIX, 0x400 } }, .places = {
		{ ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { SPRITES, 0, 0x200000, 0x20FFFF }, { VIDEO, 0, 0x300000, 0x30007F },
		{ SMALL, 1, 0x400000, 0x407FFF }, { SMALL, 0, 0x500000, 0x507FFF }, { REGS, 1, 0x600000, 0x600005 }, { REGS, 0, 0x700000, 0x700005 },
		{ PORT, 0, 0x800000, 0x800001 }, { PORT, 1, 0x800002, 0x800003 }, { SETTINGS, 0, 0x900000, 0x900001 }, { COLOR, 0, 0xC08000, 0xC0FFFF },
		{ USER, 0, 0xD00000, 0xD7FFFF } } },
	{ "metmqstr", .hertz = 16000000, .sound = CAVE_METMQSTR, .level = 1, .outPort = 1, .outBit = 0x800, .link = true, .wide = 512, .left = 0x7D, .width = 384, .height = 240,
		.ahead = FRAME_US, .colors = 0x800, .background = 0x7F0, .spriteEach = 16, .late = true, .second = true, .dog = true,
		.layer = { { FOUR, 0x400 }, { FOUR, 0x400 }, { FOUR, 0x400 } }, .places = {
		{ ROM, 0, 0x000000, 0x07FFFF }, { ROM, 0, 0x100000, 0x17FFFF }, { ROM, 0, 0x200000, 0x27FFFF }, { COLOR, 0, 0x408000, 0x408FFF },
		{ DOG, 0, 0x600000, 0x600001 }, { LAYER, 2, 0x880000, 0x887FFF }, { OTHER, 0, 0x888000, 0x88FFFF }, { LAYER, 1, 0x900000, 0x907FFF },
		{ OTHER, 1, 0x908000, 0x90FFFF }, { LAYER, 0, 0x980000, 0x987FFF }, { OTHER, 2, 0x988000, 0x98FFFF }, { VIDEO, 0, 0xA80000, 0xA8007F },
		{ REGS, 2, 0xB00000, 0xB00005 }, { REGS, 1, 0xB80000, 0xB80005 }, { REGS, 0, 0xC00000, 0xC00005 }, { PORT, 0, 0xC80000, 0xC80001 },
		{ PORT, 1, 0xC80002, 0xC80003 }, { SETTINGS_ASIDE, 0, 0xD00000, 0xD00001 }, { SPRITES, 0, 0xF00000, 0xF0FFFF } } },
	{ "pwrinst2", .hertz = 16000000, .sound = CAVE_PWRINST2, .level = 1, .outPort = 1, .outBit = 0x800, .wide = 512, .left = 0x70, .width = 320, .height = 240, .ahead = 2000,
		.colors = 0x2800, .background = 0x7F0, .spriteEach = 16, .spriteDots = HIGH_FIRST, .lines = LINES_PWRINST2, .plain = true,
		.layer = { { FOUR, 0x800 }, { FOUR, 0x1000 }, { FOUR, 0x1800 }, { FOUR, 0x2000 } }, .places = {
		{ ROM, 0, 0x000000, 0x1FFFFF }, { WORK, 0, 0x400000, 0x40FFFF }, { PORT, 0, 0x500000, 0x500001 }, { PORT, 1, 0x500002, 0x500003 },
		{ USER, 0, 0x600000, 0x6FFFFF }, { SETTINGS, 0, 0x700000, 0x700001 }, { LAYER, 2, 0x800000, 0x807FFF }, { LAYER, 0, 0x880000, 0x887FFF },
		{ LAYER, 1, 0x900000, 0x907FFF }, { SMALL, 3, 0x980000, 0x987FFF }, { SPRITES, 0, 0xA00000, 0xA0FFFF }, { OTHER, 0, 0xA10000, 0xA1FFFF },
		{ VIDEO, 0, 0xA80000, 0xA8007F }, { REGS_ORDER, 2, 0xB00000, 0xB00005 }, { REGS_ORDER, 0, 0xB80000, 0xB80005 }, { REGS_ORDER, 1, 0xC00000, 0xC00005 },
		{ REGS_ORDER, 3, 0xC80000, 0xC80005 }, { ANSWER, 0, 0xD80000, 0xD80001 }, { WORD, 0, 0xE00000, 0xE00001 }, { SETTINGS_READ, 0, 0xE80000, 0xE80001 },
		{ COLOR, 0, 0xF00000, 0xF04FFF } } },
#define PLACES_SAILORMN { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { ODD_WORD, 0, 0x110000, 0x110001 }, { ROM, 0, 0x200000, 0x3FFFFF }, \
	{ OTHER, 0, 0x400000, 0x407FFF }, { COLOR, 0, 0x408000, 0x40BFFF }, { OTHER, 1, 0x40C000, 0x40FFFF }, { ODD_WORD, 1, 0x410000, 0x410001 }, \
	{ SPRITES, 0, 0x500000, 0x50FFFF }, { ODD_WORD, 2, 0x510000, 0x510001 }, { PORT, 0, 0x600000, 0x600001 }, { PORT, 1, 0x600002, 0x600003 }, \
	{ SETTINGS_BANK, 0, 0x700000, 0x700001 }, { LAYER, 0, 0x800000, 0x807FFF }, { LAYER, 1, 0x880000, 0x887FFF }, { LAYER, 2, 0x900000, 0x907FFF }, \
	{ ODD_WORD, 3, 0x908000, 0x908001 }, { REGS, 0, 0xA00000, 0xA00005 }, { REGS, 1, 0xA80000, 0xA80005 }, { REGS, 2, 0xB00000, 0xB00005 }, { VIDEO, 0, 0xB80000, 0xB8007F }
#define MACHINE_SAILORMN .hertz = 16000000, .again = true, .sound = CAVE_SAILORMN, .level = 1, .outPort = 1, .outBit = 0x800, .link = true, .wide = 321, .left = 1, .width = 320, \
	.height = 240, .colors = 0x2000, .background = 0x7F0, .spriteEach = 16, .layer = { { FOUR, 0x400 }, { FOUR, 0x800 }, { SIX_SPLIT, 0xC00 } }
	{ "sailormn", MACHINE_SAILORMN, .ahead = 2000, .lines = LINES_SAILORMN, .places = { PLACES_SAILORMN } },
	{ "agallet", MACHINE_SAILORMN, .ahead = 100, .places = { PLACES_SAILORMN } },
	{ "uopoko", CAVES, .outBit = 0x800, VIEW_320, .ahead = 2000, .colors = 0x8000, .background = 0x3F00, .spriteEach = 256, .layer = { { EIGHT, 0x4000 } }, .places = {
		{ ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { YMZ, 0, 0x300000, 0x300003 }, { SPRITES, 0, 0x400000, 0x40FFFF },
		{ LAYER, 0, 0x500000, 0x507FFF }, { VIDEO, 0, 0x600000, 0x60007F }, { REGS, 0, 0x700000, 0x700005 }, { COLOR, 0, 0x800000, 0x80FFFF },
		{ PORT, 0, 0x900000, 0x900001 }, { PORT, 1, 0x900002, 0x900003 }, { SETTINGS, 0, 0xA00000, 0xA00001 } } },
	{ "tjumpman", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1000000, .places = {
		PLACES_NAMCO(0x300000, 0x400000, 0x500000, 0x600000, 0x700000), { TWICE, 0, 0x304000, 0x307FFF } } },
	{ "tekkencw", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1000000, .places = { PLACES_NAMCO(0x300000, 0x500000, 0x600000, 0x400000, 0x700000) } },
	{ "tekkenbs", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1000000, .places = { PLACES_NAMCO(0x300000, 0x500000, 0x400000, 0x600000, 0x700000) } },
	{ "pacslot", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1055000, .places = { PLACES_NAMCO(0x300000, 0x500000, 0x600000, 0x700000, 0x400000) } },
	{ "paceight", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1055000, .places = { PLACES_NAMCO(0x300000, 0x600000, 0x400000, 0x500000, 0x700000) } },
	{ "paccarn", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1055000, .bets = true, .places = { PLACES_NAMCO(0x300000, 0x600000, 0x500000, 0x400000, 0x700000) } },
	{ "jumbogod", MACHINE_NAMCO, VIEW_NAMCO, .okiHertz = 1055000, .places = {
		PLACES_NAMCO(0x300000, 0x500000, 0x600000, 0x700000, 0x400000), { OKI, 1, 0x900000, 0x900001 } } },
};

enum { ASKS_BLANK = 1, ASKS_SECOND = 2, ASKS_SOUND = 4 };
static struct {
	struct Arc68k cpu;
	struct ArcClock clock, ymzClock;
	struct Ymz280b ymz;
	struct Tile038 layer[LAYERS];
	uint16_t sprites[4 * SPRITE013_LIST];
	uint16_t colors[COLORS];
	uint16_t other[SPARE];
	uint16_t odd[ODD];
	uint16_t video[SPRITE013_REGS];    // the 013's registers
	int64_t blankEnd, dogBites;        // when, in ticks; NEVER for not at all
	int64_t hopperNext;                // when the hopper's switch next changes
	uint8_t asks, late;
	uint8_t inBlank, spriteList;       // the list of sprites that was chosen a frame ago
	uint8_t tileBank, hopperOn, hopperOut;
	uint8_t spare;
} board;
static struct {
	uint16_t work[0x8000];
	struct Eeprom eeprom;
} lasting;                             // apart, for the boards that keep both
static struct {
	const struct Machine* machine;
	uint8_t where[ARC_68K_PAGES];      // for each page, the first of the places in it that aren't memory, from 1
	const uint32_t *port[3], *bets;
	struct Tile038Of layer[LAYERS];
	struct Sprite013Of sprites;
	uint8_t *spriteDots, *tileDots[LAYERS];
	unsigned layers, lists;
	uint16_t spritePens[256];          // for each of a sprite dot's upper bytes: its color's first number, and its priority
	uint8_t spriteFront[256];
	struct Ymz280bRom samples;
} hw;
static uint16_t spritePicture[SPRITE013_HIGH][SPRITE013_WIDE];
static struct Arc68kBus bus;
static struct ArcStream ymz;
static int64_t ymzNext, runsTo;        // when the YMZ280B may next ask for an interrupt, and until when the 68000 runs

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() / TICKS_US);
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks ? hw.machine->level : 0);
}

// --- What isn't memory ---

static void ymzTo(uint64_t ticks) {
	uint32_t const from = ymz.count;
	ymz280bTo(&board.ymz, &hw.samples, arcCycles(&board.ymzClock, ticks), &ymz);
	for (uint32_t i = from; i < ymz.count; i++) {
		ymz.left[i] = ymz.right[i] = ymz.left[i] + ymz.right[i];  // (one speaker)
	}
}

static void ymzPins(void) {
	int64_t const next = ymz280bNext(&board.ymz);
	board.asks = (uint8_t) ((board.asks & ~ASKS_SOUND) | (ymz280bIrq(&board.ymz) ? ASKS_SOUND : 0));
	interrupts();
	ymzNext = next == INT64_MAX ? NEVER : (int64_t) arcTicks(&board.ymzClock, next);
}

static void dogKicked(uint64_t ticks) {
	board.dogBites = (int64_t) ticks + (int64_t) DOG_US * TICKS_US;
}

static void hopperTo(int64_t ticks) {
	while (board.hopperOn && board.hopperNext <= ticks) {
		board.hopperOut ^= 1;
		board.hopperNext += (int64_t) HOPPER_US * TICKS_US;
	}
}

static void hopper(bool on) {
	int64_t const now = (int64_t) nowTicks();
	hopperTo(now);
	if (on && !board.hopperOn) {
		board.hopperNext = now + (int64_t) HOPPER_US * TICKS_US;
		board.hopperOut = 0;
	}
	board.hopperOn = on;
}

static uint16_t portRead(unsigned n) {
	uint16_t value = (uint16_t) *hw.port[n];
	const struct Machine* const m = hw.machine;
	if (n == m->outPort && m->outBit) {
		value = (uint16_t) ((value & ~m->outBit) | (eepromOut(&lasting.eeprom, microseconds()) ? m->outBit : 0));
	}
	if (n == m->hopperPort && m->hopperBit) {
		hopperTo((int64_t) nowTicks());
		value = (uint16_t) ((value & ~m->hopperBit) | (board.hopperOut ? 0 : m->hopperBit));
	}
	if (m->bets) {
		value = (uint16_t) ((value & ~0x10) | (*hw.bets & (n ? 6 : 5) ? 0 : 0x10));
	}
	return value;
}

static uint16_t videoRead(unsigned at) {
	uint16_t cause;
	switch (at) {
	case 0x00: case 0x02: case 0x04: case 0x06:
		cause = 3 & ~board.asks;
		cause |= at == 0 && !board.inBlank ? 4 : 0;
		board.asks &= (uint8_t) ~(at == 0x04 ? ASKS_BLANK : at == 0x06 ? ASKS_SECOND : 0);
		interrupts();
		return cause;
	case 0x6C: return hw.machine->link && hw.machine->sound != CAVE_HOTDOGST && hw.machine->sound != CAVE_MAZINGER ? caveSoundFlags(nowTicks()) : 0;
	case 0x6E: return hw.machine->link && hw.machine->sound != CAVE_HOTDOGST ? caveSoundAnswer(nowTicks()) : 0;
	default: return 0;
	}
}

static void command(uint16_t data) {
	caveSoundCommand(nowTicks(), data);
	arc68kWait(SPIN);  // (as MAME has it, for the Z80 to take the word: what holds the 68000 until then on the board isn't known)
}

static void videoWrite(unsigned at, uint16_t data, uint16_t mask) {
	if (at == 0x6E && hw.machine->link) {
		command(data);
	} else if (at == 0x68 && hw.machine->dog) {
		dogKicked(nowTicks());
	} else {
		uint16_t* const reg = &board.video[at / 2];
		*reg = (uint16_t) ((*reg & ~mask) | (data & mask));
	}
}

static void tileBankSet(uint8_t bank) {
	board.tileBank = bank;
	hw.layer[2].bank = bank ? 0x40000 : 0;
}

// The EEPROM and what else is on its latch
static void settingsWrite(unsigned kind, uint8_t data) {
	int32_t const now = microseconds();
	switch (kind) {
	case SETTINGS_ASIDE:
		if (data & 1) {
			return;
		}
		break;
	case SETTINGS_LOW:
		arcCoinLocks(3, (data & 4 ? 0 : 1) | (data & 8 ? 0 : 2));
		eepromSet(&lasting.eeprom, data & 0x20, data & 0x40, data & 0x80, now);
		return;
	case SETTINGS_BARE:
		eepromSet(&lasting.eeprom, data & 8, data & 0x10, data & 0x20, now);
		return;
	case SETTINGS_HOPPER:
		hopper(data & 1);
		eepromSet(&lasting.eeprom, data & 0x10, data & 0x20, data & 0x40, now);
		return;
	case SETTINGS_BANK:
		tileBankSet(data & 1);
		arcCoinLocks(3, (data & 0x40 ? 0 : 1) | (data & 0x80 ? 0 : 2));
		break;
	case SETTINGS:
		arcCoinLocks(3, (data & 0x40 ? 0 : 1) | (data & 0x80 ? 0 : 2));
		break;
	default:
		break;
	}
	eepromSet(&lasting.eeprom, data & 2, data & 4, data & 8, now);
}

static const struct Place* placeOf(uint32_t address) {
	unsigned const first = hw.where[address >> ARC_68K_PAGE];
	if (first) {
		for (const struct Place* p = &hw.machine->places[first - 1]; p < hw.machine->places + AREAS && p->kind != END; p++) {
			if (address >= p->first && address <= p->last && p->kind >= REGS) {
				return p;
			}
		}
	}
	return NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? address - p->first : 0;
	if (!p) {
		return 0;
	}
	switch (p->kind) {
	case REGS: case REGS_ORDER: return board.layer[p->n].regs[at / 2];
	case VIDEO: return videoRead(at);
	case PORT: case PORT_DOG: return portRead(p->n);
	case SETTINGS_LOW: return portRead(0);
	case YMZ: {
		if (!(mask & 0xFF)) {
			return 0;
		}
		ymzTo(nowTicks());
		uint8_t const data = ymz280bRead(&board.ymz, &hw.samples, at / 2);
		ymzPins();
		return data;
	}
	case OKI: return mask & 0xFF ? caveSoundChipRead(nowTicks(), p->n) : 0;
	case ANSWER: return caveSoundAnswer(nowTicks());
	case DOG:
		dogKicked(nowTicks());
		return 0;
	case SETTINGS_READ: return eepromOut(&lasting.eeprom, microseconds()) ? 0xFFFF : 0xFFF7;
	case ODD_WORD: return board.odd[p->n];
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? address - p->first : 0;
	if (!p) {
		return;
	}
	switch (p->kind) {
	case REGS_ORDER:
		if (at == 4) {
			unsigned const order = data & 15;
			data = (uint16_t) ((data & ~15) | (order == 1 ? 0 : order == 2 ? 1 : order == 4 ? 2 : 3));
		}
		// fall through
	case REGS: case REGS_BLIND: {
		uint16_t* const reg = &board.layer[p->n].regs[at / 2];
		*reg = (uint16_t) ((*reg & ~mask) | (data & mask));
		break;
	}
	case VIDEO:
		videoWrite(at, data, mask);
		break;
	case PORT_DOG: case DOG:
		dogKicked(nowTicks());
		break;
	case YMZ:
		if (mask & 0xFF) {
			ymzTo(nowTicks());
			ymz280bWrite(&board.ymz, &hw.samples, at / 2, (uint8_t) data);
			ymzPins();
			if (ymzNext < runsTo) {
				arc68kStop();
			}
		}
		break;
	case OKI:
		if (mask & 0xFF) {
			caveSoundChipWrite(nowTicks(), p->n, (uint8_t) data);
		}
		break;
	case PARTS:
		if (mask & 0xFF) {
			caveSoundPart(nowTicks(), at / 2, (uint8_t) data);
		}
		break;
	case WORD:
		command(data);
		break;
	case SETTINGS: case SETTINGS_FREE: case SETTINGS_BANK: case SETTINGS_ASIDE: case SETTINGS_HOPPER:
		if (mask & 0xFF00) {
			settingsWrite(p->kind, (uint8_t) (data >> 8));
		}
		break;
	case SETTINGS_LOW: case SETTINGS_BARE:
		if (mask & 0xFF) {
			settingsWrite(p->kind, (uint8_t) data);
		}
		break;
	case LAMPS:
		if (mask & 0xFF) {
			hopper(data & 0x40);
		}
		break;
	case ODD_WORD:
		board.odd[p->n] = (uint16_t) ((board.odd[p->n] & ~mask) | (data & mask));
		break;
	default:
		break;
	}
}

// --- The picture ---

static void spritesDraw(void) {
	uint8_t const chosen = (uint8_t) ((board.video[4] & 3) % hw.lists), list = hw.machine->late ? board.spriteList : chosen;
	board.spriteList = chosen;
	sprite013Draw(spritePicture, &hw.sprites, board.sprites + list * SPRITE013_LIST, board.video);
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[COLORS];
	const struct Machine* const m = hw.machine;
	unsigned order[LAYERS], layers = 0;
	int const width = m->width;
	for (unsigned i = 0; i < m->colors; i++) {  // (green, red and blue, five bits each)
		uint32_t const c = board.colors[i], r = c >> 5 & 31, g = c >> 10 & 31, b = c & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	for (unsigned o = 0; o < 4; o++) {
		for (unsigned n = 0; n < hw.layers; n++) {
			if (tile038Seen(&board.layer[n]) && tile038Order(&board.layer[n]) == o) {
				order[layers++] = n;
			}
		}
	}
	for (int y = 0; y < m->height; y++) {
		uint16_t room[WIDTH_MOST + 2 * TILE038_MARGIN], *const dots = room + TILE038_MARGIN;
		uint8_t marks[WIDTH_MOST + 2 * TILE038_MARGIN], *const mark = marks + TILE038_MARGIN;
		const uint16_t* const sprites = spritePicture[y] + m->left;
		uint32_t* const out = arcPicture + y * width;
		for (int x = 0; x < width; x++) {
			dots[x] = m->background;
		}
		memset(marks, 0, sizeof(marks));
		for (unsigned i = 0; i < layers; i++) {
			tile038Line(&board.layer[order[i]], &hw.layer[order[i]], board.video[0], board.video[1], y, dots, mark);
		}
		for (int x = 0; x < width; x++) {
			unsigned const s = sprites[x], looks = s >> 8;
			out[x] = colors[s && mark[x] <= hw.spriteFront[looks] ? hw.spritePens[looks] + (s & 0xFF) : dots[x]];
		}
	}
}

// --- Loading ---

// The sprites' ROMs on some boards have their address lines, and in part their contents, mixed up.
static uint32_t mixed(uint32_t at, const uint8_t* lines) {
	uint32_t from = 0;
	for (unsigned i = 0; i < 24; i++) {
		from |= (at >> lines[i] & 1) << (23 - i);
	}
	return from;
}

static bool straighten(struct ArcMemory* rom, enum Lines how) {
	static const uint8_t mazinger[24] = { 23, 22, 21, 20, 19, 9, 7, 3, 15, 4, 17, 14, 18, 2, 16, 5, 11, 8, 6, 13, 1, 10, 12, 0 };
	static const uint8_t sailormn[24] = { 23, 22, 21, 20, 15, 10, 12, 6, 11, 1, 13, 3, 16, 17, 2, 5, 14, 7, 18, 8, 4, 19, 9, 0 };
	static const uint8_t pwrinst2[24] = { 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 2, 4, 6, 1, 5, 3, 0 };
	uint8_t* const to = malloc(rom->size);
	if (!to) {
		return false;
	}
	for (uint32_t i = 0; i < rom->size; i++) {
		if (how == LINES_PWRINST2) {
			uint32_t at = (i & 0xFF000000) | mixed(i, pwrinst2);
			at ^= (at & 6) == 0 || (at & 6) == 6 ? 6 : 0;
			to[(at ^ 7) % rom->size] = rom->data[i];
		} else {
			uint32_t const at = (i & 0xFF000000) | mixed(i, how == LINES_MAZINGER ? mazinger : sailormn);
			to[(i ^ (how == LINES_MAZINGER ? 0xDF88u : 0x950C4u)) % rom->size] = rom->data[at % rom->size];
		}
	}
	memcpy(rom->data, to, rom->size);
	free(to);
	return true;
}

// The sprites' dots, a byte each. More are given than there are, up to the address lines' reach.
static uint8_t* spritesExpand(const struct ArcMemory* rom, enum SpriteDots how, uint32_t* count) {
	*count = how == BYTES ? rom->size : rom->size * 2;
	uint8_t* const dots = malloc(*count);
	for (uint32_t i = 0; dots && i < rom->size; i++) {
		uint8_t const byte = rom->data[i];
		if (how != BYTES) {
			dots[2 * i] = how == HIGH_FIRST ? byte >> 4 : byte & 15, dots[2 * i + 1] = how == HIGH_FIRST ? byte & 15 : byte >> 4;
		} else if (!(i & 3) && i + 3 < rom->size) {
			// Four dots to four bytes: their upper halves in the first two, the last dot's first, then their lower ones
			const uint8_t* const b = rom->data + i;
			dots[i] = (uint8_t) (b[1] << 4 | (b[3] & 15)), dots[i + 1] = (uint8_t) ((b[1] & 0xF0) | b[3] >> 4);
			dots[i + 2] = (uint8_t) (b[0] << 4 | (b[2] & 15)), dots[i + 3] = (uint8_t) ((b[0] & 0xF0) | b[2] >> 4);
		}
	}
	return dots;
}

// A layer's tiles, 64 dots of a byte each
static uint8_t* tilesExpand(const struct ArcMemory* rom, enum Dots how, uint32_t* tiles) {
	bool const wide = how == SIX || how == EIGHT;  // (two bytes to two dots)
	*tiles = rom->size / (how == SIX_SPLIT || wide ? 64 : 32);
	uint8_t* const dots = malloc((size_t) *tiles * 64);
	for (uint32_t i = 0; dots && i < *tiles * 64; i++) {
		if (wide) {
			uint8_t const low = rom->data[i & ~1u], high = rom->data[i | 1];
			unsigned const l = i & 1 ? low & 15 : low >> 4, h = i & 1 ? high & 15 : high >> 4;
			dots[i] = (uint8_t) (how == EIGHT ? h << 4 | l : (h >> 2) << 4 | l);
		} else {
			uint8_t const byte = rom->data[i / 2];
			dots[i] = i & 1 ? byte & 15 : byte >> 4;
			if (how == SIX_SPLIT) {  // the upper two bits in the ROM's second half, four dots to a byte from its lowest bits on
				dots[i] |= (rom->data[rom->size / 2 + i / 4] >> 2 * (i & 3) & 3) << 4;
			}
		}
	}
	return dots;
}

static void unload(void) {
	free(hw.spriteDots);
	for (unsigned i = 0; i < LAYERS; i++) {
		free(hw.tileDots[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool picturesLoad(void) {
	static const char* const tags[LAYERS] = { "layer0", "layer1", "layer2", "layer3" };
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const sprites = arcMemory("sprites0");
	if (!sprites || !sprites->size || (m->lines && !straighten(sprites, m->lines)) || !(hw.spriteDots = spritesExpand(sprites, m->spriteDots, &hw.sprites.size))) {
		return false;
	}
	struct Sprite013Of* const s = &hw.sprites;
	s->dots = hw.spriteDots;
	for (s->mask = 1; s->mask < s->size; s->mask <<= 1) {
	}
	s->mask--;
	s->plain = m->plain, s->y = m->sound == CAVE_PWRINST2;
	s->wide = m->wide, s->high = HIGH, s->left = m->left, s->width = m->width, s->height = m->height;
	s->clocks = (uint32_t) (m->width > 360 ? 512 : 448) * 272 * 2;
	for (unsigned i = 0; i < 256; i++) {
		bool const more = m->sound == CAVE_PWRINST2;  // (twice as many colors, and the two higher priorities)
		unsigned const color = more ? (i & 63) | (i & 0x80) >> 1 : i & 63;
		hw.spritePens[i] = (uint16_t) (m->spriteColor + color * m->spriteEach);
		hw.spriteFront[i] = (uint8_t) (more ? (i >> 6 & 1) + 2 : i >> 6);
	}
	for (unsigned n = 0; n < LAYERS && m->layer[n].dots; n++) {
		const struct ArcMemory* const rom = arcMemory(tags[n]);
		struct Tile038Of* const l = &hw.layer[n];
		if (!rom || rom->size < 64 || !(hw.tileDots[n] = tilesExpand(rom, m->layer[n].dots, &l->tiles))) {
			return false;
		}
		bool const six = m->layer[n].dots == SIX || m->layer[n].dots == SIX_SPLIT;
		unsigned const each = six ? 64 : m->layer[n].dots == FOUR ? 16 : 256;
		for (unsigned i = 0; i < 64; i++) {
			l->pens[i] = (uint16_t) (m->layer[n].color + (six ? i & 15 : i) * each);
		}
		l->dots = hw.tileDots[n];
		int const across = 0x12 - (int) n, down = m->sound == CAVE_PWRINST2 ? 0x11 : 0x12;
		l->x[0][1] = (int16_t) -across, l->x[0][0] = (int16_t) (8 - across), l->x[1][1] = (int16_t) (across + 2), l->x[1][0] = (int16_t) (across - 8 + 2);
		l->y[0] = (int16_t) down, l->y[1] = (int16_t) (2 - down);
		l->lineY[0] = -1, l->lineY[1] = m->lines == LINES_SAILORMN ? -1 : 1;
		l->wide = m->wide, l->high = HIGH, l->left = m->left, l->width = m->width;
		hw.layers = n + 1;
	}
	return true;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.ymzClock.hertz = hw.machine->ymzHertz, board.ymzClock.base = BASE_HERTZ;
}

static int64_t inRange(int64_t when) {
	return when == NEVER || (when >= 0 && when <= (int64_t) DOG_US * TICKS_US + TICKS_FRAME) ? when : NEVER;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ, board.ymzClock.rest %= BASE_HERTZ;
	clocksSet();
	ymz280bLoaded(&board.ymz);
	eepromLoaded(&lasting.eeprom);
	arcStreamLoaded(&ymz);
	board.blankEnd = inRange(board.blankEnd), board.dogBites = inRange(board.dogBites), board.hopperNext = inRange(board.hopperNext);
	board.asks &= 7, board.late &= 1, board.inBlank &= 1, board.spriteList &= 3, board.hopperOn &= 1, board.hopperOut &= 1;
	tileBankSet(board.tileBank & 1);
	if (hw.machine->sound != CAVE_YMZ280B) {
		caveSoundLoaded();
	}
}

// Maps what is memory, and notes where the rest is.
static bool placesMap(void) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const user = arcMemory("user1");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	for (const struct Place* p = hw.machine->places; p < hw.machine->places + AREAS && p->kind != END; p++) {
		uint32_t const size = p->last - p->first + 1;
		uint16_t* words;
		switch (p->kind) {
		case ROM: {
			if (!program || program->size < p->last + 1) {
				if (!program || p->first >= program->size) {
					return false;
				}
				arc68kMap(&bus, p->first, program->size - 1, program->data + p->first, NULL);  // (what is beyond the ROM reads as 0)
				break;
			}
			arc68kMap(&bus, p->first, p->last, program->data + p->first, NULL);
			break;
		}
		case USER:
			if (!user || user->size < size) {
				return false;
			}
			arc68kMap(&bus, p->first, p->last, user->data, NULL);
			break;
		case WORK:
			arc68kMap(&bus, p->first, p->last, lasting.work, lasting.work);
			break;
		case SPRITES: case BLIND_SPRITES:
			hw.lists = size / (SPRITE013_LIST * 2);
			arc68kMap(&bus, p->first, p->last, p->kind == SPRITES ? board.sprites : NULL, board.sprites);
			break;
		case COLOR: case BLIND_COLOR:
			arc68kMap(&bus, p->first, p->last, p->kind == COLOR ? board.colors : NULL, board.colors);
			break;
		case OTHER:
			words = board.other + p->n * 0x4000u;
			arc68kMap(&bus, p->first, p->last, words, words);
			break;
		case LAYER: case BLIND_LAYER:
			words = board.layer[p->n].ram;
			arc68kMap(&bus, p->first, p->last, p->kind == LAYER ? words : NULL, words);
			break;
		case SMALL:
			words = board.layer[p->n].ram;
			hw.layer[p->n].smallOnly = true;
			for (uint32_t at = p->first; at < p->last; at += 0x4000) {
				arc68kMap(&bus, at, at + 0x3FFF, words, words);
			}
			break;
		case TWICE:
			arc68kMap(&bus, p->first, p->last, board.layer[p->n].ram + TILE038_SMALL, board.layer[p->n].ram);
			break;
		default:
			if (!hw.where[p->first >> ARC_68K_PAGE]) {
				hw.where[p->first >> ARC_68K_PAGE] = (uint8_t) (p - hw.machine->places + 1);
			}
			break;
		}
	}
	arcWordsToHost(program->data, program->size);
	if (user) {
		arcWordsToHost(user->data, user->size);
	}
	return true;
}

static const struct Place* placeKind(unsigned kind, unsigned n) {
	for (const struct Place* p = hw.machine->places; p < hw.machine->places + AREAS && p->kind != END; p++) {
		if (p->kind == kind && p->n == n) {
			return p;
		}
	}
	return NULL;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[3] = { "IN0", "IN1", "DSW" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	bool const plain = m->sound == CAVE_YMZ280B;
	const struct ArcMemory* const samples = arcMemory("ymz");
	arcStatePart(&board, sizeof(board), NULL);
	if (!picturesLoad() || !placesMap() || (plain ? !samples : !caveSoundLoad(m->sound, m->okiHertz, BASE_HERTZ))) {
		unload();
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	if (plain) {
		hw.samples = (struct Ymz280bRom) { samples->data, samples->size, NULL };
	}
	for (unsigned i = 0; i < 3; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.bets = arcPort("BET");
	if (!strcmp(arcGame.set->init, "pwrinst2a")) {
		// (MAME's patch for a word that this set alone has otherwise: without it one of the moves goes wrong.)
		((uint16_t*) arcMemory("maincpu")->data)[0xD46C / 2] = 0xD482;
	}

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = 1000000.0 / FRAME_US;
	arcOutput.soundRate = plain ? (double) m->ymzHertz / YMZ280B_SAMPLE : caveSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	const struct Place *const work = placeKind(WORK, 0), *const sprites = placeKind(m->level == 2 ? BLIND_SPRITES : SPRITES, 0);
	const struct Place* const color = placeKind(m->level == 2 ? BLIND_COLOR : COLOR, 0);
	arcWatched[0] = (struct ArcWork) { (uint8_t*) lasting.work, sizeof(lasting.work), work ? work->first : 0 };
	arcWork = work ? arcWatched[0] : (struct ArcWork) { ARC_BIG((board.sprites + 2 * SPRITE013_LIST)), 4 * SPRITE013_LIST, sprites->first + 4 * SPRITE013_LIST };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), sprites->first };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), color->first };
	for (unsigned i = 0; i < LAYERS; i++) {
		arcWatched[3 + i] = (struct ArcWork) { (uint8_t*) board.layer[i].ram, sizeof(board.layer[i].ram), 0 };
	}
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.video, sizeof(board.video), 0 };

	const struct ArcMemory* const first = arcMemory("eeprom");
	uint8_t* const settings = lasting.eeprom.data;
	memset(&lasting, 0, sizeof(lasting));
	memset(settings, 0xFF, sizeof(lasting.eeprom.data));
	if (first && first->size == sizeof(lasting.eeprom.data)) {
		memcpy(settings, first->data, sizeof(lasting.eeprom.data));
	}
	if (m->battery) {
		arcKept = (struct ArcKept) { (uint8_t*) &lasting, sizeof(lasting) };
	} else {
		arcKept = (struct ArcKept) { m->outBit ? settings : NULL, m->outBit ? sizeof(lasting.eeprom.data) : 0 };
		arcStatePart(&lasting, offsetof(__typeof__(lasting), eeprom) + offsetof(struct Eeprom, data), NULL);
	}
	arcStreamPart(&ymz);
	arcStatePart(&board.spare, sizeof(board.spare), stateLoaded);  // (once all the rest is in place)
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	memset(spritePicture, 0, sizeof(spritePicture));
	if (!m->battery) {
		memset(lasting.work, 0, sizeof(lasting.work));
	}
	eepromPower(&lasting.eeprom, true);
	clocksSet();
	board.blankEnd = board.hopperNext = NEVER;
	board.dogBites = m->dog ? (int64_t) DOG_US * TICKS_US : m->again ? (int64_t) AGAIN_US * TICKS_US : NEVER;
	ymz280bPower(&board.ymz);
	arcStreamSet(&ymz, 1.0, 1.0, YMZ280B_GAIN);
	if (m->sound != CAVE_YMZ280B) {
		caveSoundPower();
	}
	tileBankSet(0);
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The watchdog's: the memories stay as they are.
static void reset(void) {
	int64_t const at = board.ymz.at;
	board.asks = board.inBlank = 0;
	board.blankEnd = NEVER;
	board.dogBites = hw.machine->dog ? runsTo + (int64_t) DOG_US * TICKS_US : NEVER;
	ymz280bPower(&board.ymz);
	board.ymz.at = at;
	if (hw.machine->sound != CAVE_YMZ280B) {
		caveSoundReset();
	}
	arc68kReset(&board.cpu, &bus);
	interrupts();
}

static int64_t earlier(int64_t a, int64_t b) {
	return a < b ? a : b;
}

// From one of MAME's blanks to the next: the interrupt comes some time before its end
static void frame(void) {
	const struct Machine* const m = hw.machine;
	bool const plain = m->sound == CAVE_YMZ280B;
	int64_t blankStart = board.late ? NEVER : (int64_t) (FRAME_US - m->ahead) * TICKS_US;
	board.late = 0;
	clocksSet();
	ymzNext = NEVER;
	if (plain) {
		ymzPins();
	}
	for (bool over = false; !over;) {
		runsTo = earlier(earlier(earlier(TICKS_FRAME, blankStart), earlier(board.blankEnd, board.dogBites)), ymzNext);
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) runsTo));
		if (ymzNext < runsTo) {
			continue;  // (it was given something new to play, and stopped the 68000)
		}
		if (runsTo >= blankStart) {
			blankStart = NEVER;
			board.asks |= ASKS_BLANK;
			interrupts();
			spritesDraw();
			board.inBlank = 1;
			board.blankEnd = runsTo + (int64_t) BLANK_US * TICKS_US;
		}
		if (runsTo >= board.blankEnd) {
			board.blankEnd = NEVER;
			board.inBlank = 0;
			board.asks |= m->second ? ASKS_SECOND : 0;
			interrupts();
		}
		if (runsTo >= board.dogBites && m->again) {             // (agalleta and its kin write a mark and wait for it. When it comes is MAME's guess)
			board.dogBites = NEVER;
			arc68kReset(&board.cpu, &bus);
		} else if (runsTo >= board.dogBites) {
			reset();
		}
		if (runsTo >= ymzNext) {
			ymzTo((uint64_t) runsTo);
			ymzPins();
		}
		over = runsTo == TICKS_FRAME;
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n;
	if (plain) {
		ymzTo(TICKS_FRAME);
		n = ymz.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&ymz, sums, n);
		ymz280bFrame(&board.ymz, arcClockFrame(&board.ymzClock, TICKS_FRAME));
	} else {
		n = caveSoundFrame(TICKS_FRAME, sums);
	}
	arcSoundFinish(sums, n);
	hopperTo(TICKS_FRAME);
	board.hopperNext -= board.hopperOn ? TICKS_FRAME : 0;
	board.blankEnd -= board.blankEnd == NEVER ? 0 : TICKS_FRAME;
	board.dogBites -= board.dogBites == NEVER ? 0 : TICKS_FRAME;
	eepromFrame(&lasting.eeprom, FRAME_US);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard caveBoard = { "NEC's 013 and 038", load, unload, power, frame, mode };
