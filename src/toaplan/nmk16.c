/* Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, David Haywood, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia, Sergio Galiano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp, nmk16_v.cpp and nmk_irq.cpp (BSD-3-Clause). */

#include "cpu6805.h"
#include "nmk16.h"
#include "nmkguard.h"
#include "nmkside.h"
#include "nmkvideo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	RAM = 0x8000, SPARE = 0x2000, LIST = 0x8000 / 2, STRAHL_LIST = 0xF000 / 2,   // words
	MOST_LINES = 278, COPY = 1, COPY_TIME = 694,                                 // (that the 68000 waits for the sprites' chip to copy its list, in µs)
	TIMES_FROM = 0x75, TIMES = 0x100 - TIMES_FROM, TIMES_AHEAD = 0x0B,           // of the PROM that times a frame: two lines to an entry
};

// --- What is where on the 68000's bus ---

enum What {
	NOTHING,
	WORK,             // its RAM
	STRANGE,          // the same, but a byte is written to both halves of its word
	SWAPPED,          // the same, with two lines of its address exchanged
	MORE,             // further RAM
	COLORS, BACK, SECOND, TEXT, LINES,
	REGISTERS,        // ports, latches, and what turns the picture and chooses tiles
	SCROLL, SCROLL_SECOND, SCROLL_UPPER, SCROLL_UPPER_SECOND,  // a map's place, in four bytes, the lower or the upper halves of words
	SCROLL_WORDS,     // the same in words' upper halves (vandyke)
	SCROLL_HALVES,    // the map's place across, a half at a time (mustang)
	SCROLL_PLAIN,     // two words (tdragonb2)
	SCROLL_AFEGA,     // four words
	SCROLL_RAM,       // RAM with the map's place in it (manybloc)
	SCROLL_TWIN,      // the characters' part and the place down (bjtwin)
	MAP_PART,         // of the ROM that has a map (bioship)
	THIRD,            // a port apart (tharrier)
	VOICES,           // the MSM6295s and their NMK112 (bjtwin)
	VOICE,            // an MSM6295, written at the first word and read at the second (tomagic)
	ALWAYS_3, ALWAYS_EE,  // what reads so (tdragonb and tdragonb3)
	FIRST_PORT,       // the players' switches (tdragonb2)
};
struct Area {
	uint32_t start, end;
	uint8_t what;
	uint16_t words;   // that are there over and over; 0 for all of it
};

#define REGISTERS_80 { 0x80000, 0x8001F, REGISTERS, 0 }
#define COLORS_88 { 0x88000, 0x887FF, COLORS, 0 }
#define BACK_90 { 0x90000, 0x93FFF, BACK, 0 }
#define TEXT_9C { 0x9C000, 0x9C7FF, TEXT, 0 }
#define TEXT_9D { 0x9D000, 0x9D7FF, TEXT, 0 }
#define TEXT_WIDE { 0x9C000, 0x9DFFF, TEXT, 0x800 }
#define WIDE_BOARD { 0x100000, 0x10001F, REGISTERS, 0 }, { 0x120000, 0x1207FF, COLORS, 0 }, { 0x140000, 0x14FFFF, BACK, 0 }, { 0x170000, 0x171FFF, TEXT, 0x800 }
#define DRAGON_BOARD { 0xC0000, 0xC001F, REGISTERS, 0 }, { 0xC8000, 0xC87FF, COLORS, 0 }, { 0xCC000, 0xCFFFF, BACK, 0 }
#define ROWS_8C { 0x8C000, 0x8C3FF, LINES, 0 }

static const struct Area vandyke[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, REGISTERS_80, COLORS_88, { 0x8C000, 0x8C007, SCROLL_WORDS, 0 }, BACK_90,
	{ 0x94000, 0x97FFF, MORE, 0 }, TEXT_9D, { 0 } };
static const struct Area manybloc[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, { 0x88000, 0x883FF, COLORS, 0 }, BACK_90, { 0x9C000, 0x9CFFF, SCROLL_RAM, 0 },
	TEXT_9D, { 0 } };
static const struct Area tomagic[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, COLORS_88, ROWS_8C, BACK_90, { 0x94000, 0x94003, VOICE, 0 }, TEXT_WIDE, { 0 } };
static const struct Area tharrier[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, REGISTERS_80, { 0x80202, 0x80203, THIRD, 0 }, { 0x88000, 0x883FF, COLORS, 0 }, BACK_90,
	{ 0x9C000, 0x9C7FF, MORE, 0 }, TEXT_9D, { 0 } };
static const struct Area lettering[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, { 0x80000, 0x80FFF, REGISTERS, 0x10 }, { 0x88000, 0x883FF, COLORS, 0 }, BACK_90,
	TEXT_9D, { 0x9C000, 0x9DFFF, MORE, 0 }, { 0 } };
static const struct Area mustang[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, REGISTERS_80, COLORS_88, { 0x8C000, 0x8C001, SCROLL_HALVES, 0 }, BACK_90, TEXT_9C, { 0 } };
static const struct Area acrobatm[] = { { 0x80000, 0x8FFFF, WORK, 0 }, { 0xC0000, 0xC001F, REGISTERS, 0 }, { 0xC4000, 0xC45FF, COLORS, 0 },
	{ 0xC8000, 0xC8007, SCROLL, 0 }, { 0xCC000, 0xCFFFF, BACK, 0 }, { 0xD4000, 0xD47FF, TEXT, 0 }, { 0 } };
static const struct Area bioship[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, REGISTERS_80, { 0x84000, 0x84001, MAP_PART, 0 }, COLORS_88,
	{ 0x8C000, 0x8C007, SCROLL_UPPER_SECOND, 0 }, { 0x8C010, 0x8C017, SCROLL_UPPER, 0 }, { 0x90000, 0x93FFF, SECOND, 0 }, TEXT_9C, { 0 } };
static const struct Area hachamf[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, COLORS_88, { 0x8C000, 0x8C007, SCROLL, 0 }, BACK_90, TEXT_9C, { 0 } };
static const struct Area macrossbl[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, COLORS_88, { 0x8C000, 0x8C007, SCROLL, 0 }, BACK_90,
	{ 0x98000, 0x9BFFF, MORE, 0 }, TEXT_9C, { 0 } };
static const struct Area macross[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, REGISTERS_80, COLORS_88, { 0x8C000, 0x8C007, SCROLL, 0 }, BACK_90, TEXT_9C, { 0 } };
static const struct Area tdragon[] = { { 0x80000, 0xBFFFF, WORK, RAM }, DRAGON_BOARD, { 0xE0000, 0xE001F, REGISTERS, 0 }, { 0xC4000, 0xC4007, SCROLL, 0 },
	{ 0xD0000, 0xD07FF, TEXT, 0 }, { 0 } };
static const struct Area tdragonb[] = { { 0xB0000, 0xBFFFF, WORK, 0 }, { 0x44022, 0x44023, ALWAYS_3, 0 }, DRAGON_BOARD, { 0xC4000, 0xC4007, SCROLL, 0 },
	{ 0xD0000, 0xD07FF, TEXT, 0 }, { 0 } };
static const struct Area tdragonb3[] = { { 0xB0000, 0xBFFFF, WORK, 0 }, { 0x60000, 0x60021, ALWAYS_EE, 0 }, DRAGON_BOARD, { 0xC4000, 0xC4007, SCROLL, 0 },
	{ 0xD0000, 0xD07FF, TEXT, 0 }, { 0 } };
static const struct Area tdragonb2[] = { { 0xB0000, 0xBFFFF, WORK, 0 }, { 0x8E294, 0x8E925, FIRST_PORT, 0 }, DRAGON_BOARD, { 0xC4000, 0xC4007, SCROLL_PLAIN, 0 },
	{ 0xD0000, 0xD07FF, TEXT, 0 }, { 0 } };
static const struct Area ssmissin[] = { { 0xB0000, 0xBFFFF, WORK, 0 }, DRAGON_BOARD, { 0xC4000, 0xC4007, SCROLL, 0 }, { 0xD0000, 0xD1FFF, TEXT, 0x400 }, { 0 } };
static const struct Area strahl[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, { 0x84000, 0x84007, SCROLL, 0 }, { 0x88000, 0x88007, SCROLL_SECOND, 0 },
	{ 0x8C000, 0x8C7FF, COLORS, 0 }, BACK_90, { 0x94000, 0x97FFF, SECOND, 0 }, TEXT_9C, { 0 } };
static const struct Area gunnail[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, COLORS_88, ROWS_8C, BACK_90, TEXT_WIDE, { 0 } };
static const struct Area gunnailb[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, COLORS_88, ROWS_8C, BACK_90, TEXT_WIDE, { 0x194000, 0x194001, VOICE, 0 }, { 0 } };
static const struct Area macross2[] = { { 0x1F0000, 0x1FFFFF, WORK, 0 }, WIDE_BOARD, { 0x130000, 0x130007, SCROLL, 0 }, { 0 } };
static const struct Area tdragon2[] = { { 0x1F0000, 0x1FFFFF, SWAPPED, 0 }, WIDE_BOARD, { 0x130000, 0x130007, SCROLL, 0 }, { 0 } };
static const struct Area raphero[] = { { 0x1F0000, 0x1FFFFF, SWAPPED, 0 }, WIDE_BOARD, { 0x130000, 0x1303FF, LINES, 0 }, { 0x130400, 0x1307FF, MORE, 0 }, { 0 } };
static const struct Area bjtwin[] = { { 0xF0000, 0xFFFFF, WORK, 0 }, REGISTERS_80, { 0x84000, 0x8402F, VOICES, 0 }, COLORS_88, { 0x94000, 0x94003, SCROLL_TWIN, 0 },
	{ 0x9C000, 0x9DFFF, BACK, 0x800 }, { 0 } };
static const struct Area powerins[] = { { 0x180000, 0x18FFFF, WORK, 0 }, { 0x100000, 0x10003F, REGISTERS, 0 }, { 0x120000, 0x120FFF, COLORS, 0 },
	{ 0x130000, 0x130007, SCROLL, 0 }, { 0x140000, 0x143FFF, BACK, 0 }, { 0x170000, 0x171FFF, TEXT, 0x800 }, { 0 } };
static const struct Area afega[] = { { 0xF0000, 0xFFFFF, STRANGE, 0 }, { 0xC0000, 0xCFFFF, STRANGE, 0 }, REGISTERS_80, { 0x84000, 0x84007, SCROLL_AFEGA, 0 },
	{ 0x88000, 0x885FF, COLORS, 0 }, { 0x8C000, 0x8C007, SCROLL_AFEGA, 0 }, BACK_90, TEXT_9C, { 0 } };
static const struct Area firehawk[] = { { 0x3F0000, 0x3FFFFF, STRANGE, 0 }, { 0x3C0000, 0x3CFFFF, STRANGE, 0 }, { 0x280000, 0x28001F, REGISTERS, 0 },
	{ 0x284000, 0x284007, SCROLL_AFEGA, 0 }, { 0x288000, 0x2885FF, COLORS, 0 }, { 0x28C000, 0x28C007, SCROLL_AFEGA, 0 }, { 0x290000, 0x293FFF, BACK, 0 },
	{ 0x29C000, 0x29C7FF, TEXT, 0 }, { 0 } };

// What the registers' words from 0 to E read, and which of them is what the sound side answers
static const char answer[] = "";
static const char *const older[8] = { "IN0", "IN1", "DSW1", NULL, NULL, NULL, NULL, answer };
static const char *const usual[8] = { "IN0", "IN1", NULL, NULL, "DSW1", "DSW2", NULL, answer };
static const char *const missing[8] = { "IN0", NULL, "IN1", "DSW1", NULL, NULL, NULL, NULL };
static const char *const other[8] = { "IN0", "IN1", NULL, NULL, "DSW1", answer, NULL, "DSW2" };
static const char *const fighter[8] = { "SYSTEM", "P1_P2", NULL, NULL, "DSW1", "DSW2", NULL, NULL };

// --- Pictures ---

enum { SMALL_CLOCKS = 384 * 263, MIDDLE_CLOCKS = 448 * 263, LARGE_CLOCKS = 512 * 263 };
#define SMALL .width = 256, .lines = 224, .top = 16, .textColumns = 32, .clocks = SMALL_CLOCKS, .bankBits = 12, .spriteColors = 15
#define LARGE .width = 384, .lines = 224, .top = 16, .shift = 64, .textColumns = 64, .clocks = LARGE_CLOCKS, .bankBits = 12, .spriteBase = 0x100
#define MIDDLE .width = 320, .lines = 224, .top = 16, .shift = 32, .textColumns = 64, .clocks = MIDDLE_CLOCKS, .bankBits = 11, .spriteBase = 0x400
static const struct NmkWiring
	tharrierLook = { SMALL, .spriteBase = 0x100, .text = true, .flips = NMK_BOTH },
	manyblocLook = { .width = 256, .lines = 240, .top = 8, .textColumns = 32, .clocks = SMALL_CLOCKS, .bankBits = 12, .spriteBase = 0x100, .spriteColors = 15, .text = true,
		.flips = NMK_BOTH, .once = true },
	macrossLook = { SMALL, .spriteBase = 0x100, .text = true, .textBase = 0x200 },
	bioshipLook = { SMALL, .text = true, .textBase = 0x300, .second = true, .fixed = true, .backBase = 0x100, .secondBase = 0, .spriteBase = 0x200 },
	strahlLook = { SMALL, .spriteBase = 0x100, .text = true, .second = true, .backBase = 0x300, .secondBase = 0x200 },
	gunnailLook = { LARGE, .spriteColors = 15, .text = true, .textBase = 0x200, .rows = true },
	macross2Look = { LARGE, .spriteColors = 31, .text = true, .textBase = 0x300 },
	rapheroLook = { LARGE, .spriteColors = 31, .text = true, .textBase = 0x300, .rows = true },
	bjtwinLook = { LARGE, .spriteColors = 15, .back = NMK_CHARACTERS, .once = true },
	powerinsLook = { MIDDLE, .spriteColors = 63, .text = true, .textBase = 0x200, .flips = NMK_ACROSS, .wide = true },
	staggerLook = { SMALL, .spriteBase = 0x100, .text = true, .textBase = 0x200, .flips = NMK_BOTH },
	redhawkiLook = { SMALL, .spriteBase = 0x100, .flips = NMK_BOTH },
	grdnstrmLook = { SMALL, .spriteBase = 0x100, .text = true, .textBase = 0x200, .flips = NMK_BOTH, .back = NMK_BYTES };

// --- Sound ---

#define OWN_VOICES { "oki1", "oki2" }, 4000000, false, 0.1
#define SEIBU(hertz, voices) { NMK_SEIBU, hertz, SIDE_3812, hertz, 1.0, 0, { "oki" }, voices, false, 0.4, NMK_WHOLE, 0, 0 }
static const struct NmkSound
	nmk004 = { NMK_004, 8000000, SIDE_2203, 1500000, 1.2, 0.5, OWN_VOICES, NMK_UPPER, 0x20000, 0 },
	harrierSound = { NMK_Z80_BANKS, 4915200, SIDE_2203, 1500000, 1.2, 0.5, OWN_VOICES, NMK_UPPER, 0x20000, 0 },
	letteringSound = { NMK_Z80_BANKS, 14318180 / 4, SIDE_2203, 1500000, 1.2, 0.5, OWN_VOICES, NMK_UPPER, 0x20000, 0 },
	blockSound = { NMK_Z80_BANKS, 3000000, SIDE_2203, 1500000, 1.2, 0.5, OWN_VOICES, NMK_UPPER, 0x20000, 0 },
	macross2Sound = { NMK_Z80_112, 4000000, SIDE_2203, 1500000, 1.2, 0.5, OWN_VOICES, NMK_112, 0, 0 },
	dragon3Sound = { NMK_Z80_112, 4000000, SIDE_NO_CHIP, 0, 0, 0, { NULL, "oki2" }, 4000000, false, 0.1, NMK_112, 0, NMK_MISSING_MUTE },
	rapheroSound = { NMK_90841, 8000000, SIDE_2203, 1500000, 1.2, 0.5, OWN_VOICES, NMK_112, 0, 0 },
	twinSound = { NMK_68000, 0, SIDE_NO_CHIP, 0, 0, 0, { "oki1", "oki2" }, 4000000, false, 0.2, NMK_112, 0, 0 },
	powerinsSound = { NMK_Z80_PLAIN, 6000000, SIDE_2203, 1500000, 2.0, 2.0, { "oki1", "oki2" }, 4000000, false, 0.15, NMK_112, 0, 0 },
	powerinsaSound = { NMK_68000, 0, SIDE_NO_CHIP, 0, 0, 0, { "oki1" }, 990000, false, 0.15, NMK_LAST, 0x30000, 0 },
	powerinsbSound = { NMK_Z80_PLAIN, 6000000, SIDE_NO_CHIP, 0, 0, 0, { "oki1", "oki2" }, 4000000, false, 0.15, NMK_112, 0, NMK_MISSING },
	raidenSound = SEIBU(14318180 / 4, 1320000), missionSound = SEIBU(4000000, 1000000), strahljblSound = SEIBU(3000000, 1000000),
	ssmissinSound = { NMK_Z80_ONE, 4000000, SIDE_NO_CHIP, 0, 0, 0, { "oki1" }, 1000000, true, 1.0, NMK_UPPER, 0x80000, 0 },
	twinactnSound = { NMK_Z80_ONE, 4000000, SIDE_NO_CHIP, 0, 0, 0, { "oki1" }, 1000000, true, 1.0, NMK_UPPER, 0, 0 },
	staggerSound = { NMK_Z80_2151, 4000000, SIDE_2151, 4000000, 0.15, 0, { "oki1" }, 1000000, true, 0.7, NMK_WHOLE, 0, 0 },
	firehawkSound = { NMK_Z80_TWO, 4000000, SIDE_NO_CHIP, 0, 0, 0, { "oki1", "oki2" }, 1000000, true, 1.0, NMK_HALVES, 0, 0 },
	gunnailbSound = { NMK_Z80_PORTS, 6000000, SIDE_2203, 1500000, 1.2, 0.5, { "oki1" }, 3000000, false, 0.8, NMK_WHOLE, 0, 0 },
	tomagicSound = { NMK_Z80_PORTS, 3000000, SIDE_3812, 3000000, 0.5, 0, { "oki1" }, 3000000, false, 0.5, NMK_WHOLE, 0, 0 },
	vandykebSound = { NMK_68000, 0, SIDE_NO_CHIP, 0, 0, 0, { "oki1" }, 1000000, false, 0.2, NMK_UPPER, 0x20000, 0 },
	dragonb2Sound = { NMK_68000, 0, SIDE_NO_CHIP, 0, 0, 0, { "oki" }, 1320000, false, 0.4, NMK_UPPER, 0, 0 };

// --- Machines ---

enum Times { STEADY, SLOWER, BLOCK, COPIED };
static const struct Screen {
	uint32_t hertz;          // ticks a second
	uint16_t line, lines;    // ticks a line, and lines a frame
	uint16_t blank;          // the line that the blank begins with
} screens[] = {
	[STEADY] = { 15625000, 1000, 278, 240 },
	[SLOWER] = { 57 * 278 * 1000, 1000, 278, 240 },       // (grdnstrmk and its kin, beside a board: 57 a second)
	[BLOCK] = { 56 * 256 * 1000, 1000, 256, 248 },
	[COPIED] = { 14318181, 912, 262, 240 },
};
enum {
	PROM = 1 << 0,           // the lines that interrupts come at are in a PROM
	WAITS = 1 << 1,          // NMK's own chips: the 68000 is off its bus while the sprites' list is copied
	KEEPS_LOW = 1 << 2,      // the NMK004's NMI is the other way round
	TURNS_LOW = 1 << 3,      // the same of what turns the picture
	RESETS = 1 << 4,         // the 68000 can reset the Z80
	PLACES = 1 << 5,         // the map's place is in registers 10 to 1C (vandykeb)
	CONTROLLED = 1 << 6,     // UPL's older controller (tharrier)
	GUARDED = 1 << 7,        // NMK's
	PUZZLES = 1 << 14,       // a controller that nobody has read out answers at register 3 (mustangb3)
	COPIED_CONTROL = 1 << 15,  // a 68705 instead of UPL's, which has all the switches (tharrierb)
	SCRAMBLED = 1 << 8,      // it tells two NMK214s how to put the graphics in order
	UPPER_LIST = 1 << 9,     // the sprites' list is elsewhere (strahl)
	BANKED = 1 << 10,        // register 8 is the samples' part, 1E the MSM6295 (tdragonb2)
	SWITCHED = 1 << 11,      // two switches turn the picture (Afega's)
	ANSWERS_LAST = 1 << 12,  // the sound side's answer is read where its commands are written (manybloc)
	LATCH_ALONE = 1 << 13,   // of the registers that are written there is only the sound's latch (Afega's: some programs write to the others all the same)
};
enum AfegaMaps { AFEGA_USUAL, AFEGA_LOWER, AFEGA_REDHAWKI, AFEGA_FIREHAWK };

static const struct Machine {
	const char* name;
	const struct Area* areas;
	const char* const* ports;
	const struct NmkWiring* look;
	const struct NmkSound* sound;
	uint32_t clock;          // the 68000's
	uint32_t program;        // how much of its ROM it reaches
	uint32_t mask;           // of its address
	uint8_t times, afega;
	uint8_t game;            // what NMK's controller is told that it guards
	uint16_t is;
} machines[] = {
#define MACHINE(name, areas, ports, look, sound, clock) #name, areas, ports, &look, &sound, clock, 0x40000, 0xFFFFFF, STEADY, 0, 0
#define LARGER(name, areas, ports, look, sound, clock) #name, areas, ports, &look, &sound, clock, 0x80000, 0xFFFFFF, STEADY, 0, 0
#define FIGHTER(name, sound, times) #name, powerins, fighter, &powerinsLook, &sound, 12000000, 0x100000, 0xFFFFFF, times, 0, 0
#define AFEGA(name, look, times, maps) #name, afega, older, &look, &staggerSound, 12000000, 0x80000, 0xFFFFF, times, maps, 0
	{ MACHINE(tharrier, tharrier, older, tharrierLook, harrierSound, 10000000), PROM | WAITS | CONTROLLED },
	{ MACHINE(tharrierb, lettering, older, tharrierLook, harrierSound, 10000000), PROM | WAITS | COPIED_CONTROL },
	{ "manybloc", manybloc, older, &manyblocLook, &blockSound, 10000000, 0x40000, 0xFFFFFF, BLOCK, 0, 0, ANSWERS_LAST },
	{ MACHINE(mustang, mustang, older, macrossLook, nmk004, 8000000), PROM | WAITS },
	{ MACHINE(mustangb, mustang, older, macrossLook, raidenSound, 8000000), 0 },
	{ MACHINE(mustangb3, mustang, older, macrossLook, letteringSound, 8000000), PUZZLES },
	{ MACHINE(bioship, bioship, usual, bioshipLook, nmk004, 10000000), PROM | WAITS | KEEPS_LOW },
	{ MACHINE(vandyke, vandyke, usual, macrossLook, nmk004, 10000000), PROM | WAITS | TURNS_LOW },
	{ MACHINE(vandykeb, vandyke, usual, macrossLook, vandykebSound, 10000000), TURNS_LOW | PLACES },
	{ LARGER(blkheart, macross, usual, macrossLook, nmk004, 8000000), PROM | WAITS },
	{ MACHINE(acrobatm, acrobatm, usual, macrossLook, nmk004, 10000000), PROM | WAITS },
	{ MACHINE(acrobatmbl, acrobatm, usual, macrossLook, missionSound, 8000000), 0 },
	{ MACHINE(strahl, strahl, usual, strahlLook, nmk004, 12000000), WAITS | UPPER_LIST },
	{ MACHINE(strahljbl, strahl, usual, strahlLook, strahljblSound, 12000000), UPPER_LIST },
	{ MACHINE(tdragon, tdragon, usual, macrossLook, nmk004, 8000000), PROM | WAITS },
	{ MACHINE(tdragon_prot, tdragon, usual, macrossLook, nmk004, 8000000), PROM | WAITS | GUARDED },
	{ MACHINE(tdragonb, tdragonb, usual, macrossLook, raidenSound, 10000000), 0 },
	{ MACHINE(tdragonb2, tdragonb2, usual, macrossLook, dragonb2Sound, 10000000), BANKED },
	{ MACHINE(tdragonb3, tdragonb3, usual, macrossLook, raidenSound, 10000000), 0 },
	{ MACHINE(ssmissin, ssmissin, missing, macrossLook, ssmissinSound, 8000000), PROM },
	{ MACHINE(hachamf, hachamf, usual, macrossLook, nmk004, 10000000), PROM | WAITS },
	{ "hachamf_prot", hachamf, usual, &macrossLook, &nmk004, 10000000, 0x40000, 0xFFFFFF, STEADY, 0, 0x0C, PROM | WAITS | GUARDED },
	{ MACHINE(hachamfb2, hachamf, usual, macrossLook, missionSound, 8000000), 0 },
	{ LARGER(macross, macross, usual, macrossLook, nmk004, 10000000), PROM | WAITS },
	{ LARGER(macross_prot, macross, usual, macrossLook, nmk004, 10000000), PROM | WAITS | GUARDED | SCRAMBLED },
	{ LARGER(macrossbl, macrossbl, usual, macrossLook, missionSound, 8000000), 0 },
	{ LARGER(gunnail_prot, gunnail, usual, gunnailLook, nmk004, 10000000), PROM | WAITS | GUARDED | SCRAMBLED },
	{ LARGER(gunnailb, gunnailb, usual, gunnailLook, gunnailbSound, 10000000), 0 },
	{ LARGER(macross2, macross2, usual, macross2Look, macross2Sound, 10000000), PROM | WAITS | RESETS },
	{ LARGER(tdragon2, tdragon2, usual, macross2Look, macross2Sound, 10000000), PROM | WAITS | RESETS },
	{ LARGER(tdragon3h, tdragon2, other, macross2Look, dragon3Sound, 12000000), PROM | RESETS },
	{ LARGER(raphero, raphero, usual, rapheroLook, rapheroSound, 14000000), PROM | WAITS },
	{ LARGER(bjtwin, bjtwin, usual, bjtwinLook, twinSound, 10000000), PROM | WAITS },
	{ LARGER(bjtwin_prot, bjtwin, usual, bjtwinLook, twinSound, 10000000), PROM | WAITS | GUARDED | SCRAMBLED },
	{ LARGER(cactus, bjtwin, usual, bjtwinLook, twinSound, 10000000), 0 },
	{ FIGHTER(powerins, powerinsSound, STEADY), PROM | WAITS },
	{ FIGHTER(powerinsa, powerinsaSound, COPIED), 0 },
	{ FIGHTER(powerinsb, powerinsbSound, COPIED), 0 },
	{ FIGHTER(powerinsc, powerinsbSound, COPIED), 0 },
	{ LARGER(tomagic, tomagic, usual, gunnailLook, tomagicSound, 12000000), 0 },
	{ MACHINE(twinactn, mustang, older, macrossLook, twinactnSound, 12000000), 0 },
	{ AFEGA(stagger1, staggerLook, STEADY, AFEGA_USUAL), LATCH_ALONE | SWITCHED },
	{ AFEGA(redhawki, redhawkiLook, STEADY, AFEGA_REDHAWKI), LATCH_ALONE },
	{ AFEGA(redhawkb, staggerLook, STEADY, AFEGA_LOWER), LATCH_ALONE },
	{ AFEGA(grdnstrm, grdnstrmLook, STEADY, AFEGA_FIREHAWK), LATCH_ALONE },
	{ AFEGA(grdnstrmk, grdnstrmLook, SLOWER, AFEGA_USUAL), LATCH_ALONE | SWITCHED },
	{ AFEGA(popspops, grdnstrmLook, STEADY, AFEGA_USUAL), LATCH_ALONE },
	{ "spec2k", afega, older, &grdnstrmLook, &firehawkSound, 12000000, 0x80000, 0xFFFFF, STEADY, AFEGA_FIREHAWK, 0, LATCH_ALONE },
	{ "firehawk", firehawk, older, &grdnstrmLook, &firehawkSound, 12000000, 0x100000, 0x3FFFFF, STEADY, AFEGA_FIREHAWK, 0, LATCH_ALONE },
};

// --- The board ---

static struct {
	const struct Machine* machine;
	struct Screen screen;
	struct NmkWiring look;
	const uint32_t* ports[8];
	const uint32_t *first, *third;
	const uint32_t* switches[5];  // that the 68705 chooses from
	struct Arc6805Bus copied;
	uint8_t answers;           // the word of the registers that reads the sound side's answer
	uint8_t parts;             // of the first map's memory, less one
	uint8_t events[MOST_LINES];  // what each line begins with: COPY, and a bit for each interrupt's level
	uint8_t *tiles, *sprites;  // the graphics as they are in the ROMs, for the NMK214s
	uint8_t shown[2];          // what those have made of them
} hw;
static struct {
	struct Arc68k m68;
	struct ArcClock clock;
	uint16_t ram[RAM], more[SPARE];
	uint16_t scroll[2][4];
	uint8_t pending;           // interrupts asked for, a bit a level
	uint8_t late;
	uint8_t reset;             // the NMK004 holds the 68000 so
	uint8_t stage, says, number, given;  // of UPL's older controller
	struct Arc6805 copied;     // the 68705 in its place,
	struct ArcClock copiedClock;
	uint8_t asks, tells[2], chooses;  // what the 68000 has written to it, what it answers (the upper half first), and its port C
	uint8_t spare;
	int32_t asked;             // when the controller of PUZZLES was read last, in the 68000's clocks from that frame's start
} board;
static struct NmkPicture picture;
static struct NmkGuard guard;
static struct Arc68kBus bus;
static bool guardAsks;         // it is what works on the 68000's bus

static uint64_t nowTicks(void) {
	return guardAsks ? nmkGuardNow(&guard) : arcTicks(&board.clock, arc68kNow());
}

static bool is(unsigned kind) {
	return hw.machine->is & kind;
}

static void asksSet(void) {
	int level = 7;
	while (level && !(board.pending >> level & 1)) {
		level--;
	}
	arc68kIrq(&board.m68, level);
}

static void acknowledge(int level) {
	board.pending &= (uint8_t) ~(1u << level);
	asksSet();
}

// --- UPL's older controller, whose program nobody has read out ---

// It and the 68000 give each other numbers, both in the same way: the number with bit 7, taken with bit 5 instead; C7, taken with bits 5 and 6; and 0 from
// both. The 68000 stops unless it is given 2, 1F and 0B, between which it gives 0C and 09 itself.
enum Stage { GIVES, GIVEN, WAITS_FOR_ONE, HEARD, TAKEN, CLOSED };
static const uint8_t numbers[3] = { 0x02, 0x1F, 0x0B };

static void controllerGive(void) {
	if (board.given < sizeof(numbers)) {
		board.number = numbers[board.given++];
		board.says = board.number | 0x80, board.stage = GIVES;
	} else {
		board.stage = WAITS_FOR_ONE;
	}
}

static uint8_t controllerRead(void) {
	uint8_t const says = board.says;
	if (board.stage == CLOSED) {  // (the 68000 has seen its 0)
		controllerGive();
	}
	return says;
}

static void controllerWrite(uint8_t data) {
	enum Stage const stage = board.stage;
	if (stage == GIVES && data == (board.number | 0x20)) {
		board.says = 0xC7, board.stage = GIVEN;
	} else if (stage == GIVEN && data == (board.number | 0x60)) {
		board.says = 0, board.stage = WAITS_FOR_ONE;
	} else if (stage == WAITS_FOR_ONE && (data & 0xE0) == 0x80) {
		board.number = data & 0x1F;
		board.says = board.number | 0x20, board.stage = HEARD;
	} else if (stage == HEARD && data == 0xC7) {
		board.says = board.number | 0x60, board.stage = TAKEN;
	} else if (stage == TAKEN && !data) {
		board.says = 0, board.stage = CLOSED;
	}
}

// --- A 68705 in its place ---

static uint8_t copiedIn(unsigned port) {
	unsigned const n = board.chooses & 7;
	return port == 1 ? board.asks : port == 3 && n < 5 ? (uint8_t) *hw.switches[n] : 0;
}

static void copiedOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port < 2) {
		board.tells[port] = data;
	} else if (port == 2) {
		board.chooses = data;
	}
}

static void copiedTo(uint64_t ticks) {
	arc6805Run(&board.copied, &hw.copied, arcCycles(&board.copiedClock, ticks));
}

// --- Registers ---

static uint16_t registerRead(unsigned at, uint16_t mask) {
	if (at == hw.answers) {
		return nmkSideAnswered(nowTicks());
	}
	if (at == 3 && is(PUZZLES)) {
		// (These are all the words that the program waits for. It reads again at once when it isn't the right one, which is when the next has its turn.)
		enum { AT_ONCE = 100 };
		static const uint16_t answers[3] = { 0x9000, 0x548D, 0 };
		int64_t const since = arc68kNow() - board.asked;
		board.given = (uint8_t) ((board.given + (since > 0 && since < AT_ONCE)) % 3);
		board.asked = (int32_t) arc68kNow();
		return answers[board.given];
	}
	if (at < 2 && is(COPIED_CONTROL)) {
		copiedTo(nowTicks());
		return at ? (uint16_t) (board.tells[0] << 8 | board.tells[1]) : 0x8000;
	}
	if (at == 1 && is(CONTROLLED)) {  // a byte is the controller's, a word the players' switches
		return mask == 0xFF00 ? (uint16_t) (controllerRead() << 8) : (uint16_t) ~*hw.ports[1];
	}
	if (at < 8) {
		return hw.ports[at] ? (uint16_t) *hw.ports[at] : 0;
	}
	if (at == 9 && hw.machine->ports == older && hw.machine->mask != 0xFFFFFF) {
		return 0x0100;                // (Afega's boards: their test shows its text with it)
	}
	return at == 0x1F && hw.machine->sound->player == NMK_68000 ? sideOkiRead(nowTicks(), 0) : 0;
}

static void placesSet(void);

static void registerWrite(unsigned at, uint16_t data, uint16_t mask) {
	static const uint8_t places[8] = { 3, 2, 0xFF, 0xFF, 0xFF, 1, 0, 0xFF };
	bool const low = mask & 0xFF;
	if (is(LATCH_ALONE) && at != 0x0F) {
		return;
	}
	if (is(PLACES) && at >= 8 && at < 16 && places[at - 8] < 4) {
		uint16_t* const word = &board.scroll[0][places[at - 8]];
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
		placesSet();
		return;
	}
	if (is(COPIED_CONTROL) && (at == 8 || at == 9)) {
		copiedTo(nowTicks());
		if (low && at == 8) {
			arc6805Line(&board.copied, !(data & 1));
		} else if (low) {
			board.asks = (uint8_t) data;
		}
		return;
	}
	switch (at) {
	case 0x04:
		if (is(BANKED) && low) {
			nmkSidePart(nowTicks(), 0, (uint8_t) data);
		}
		break;
	case 0x09:
		if (is(CONTROLLED) && low) {
			controllerWrite((uint8_t) data);
		}
		break;
	case 0x0A:
		if (low) {
			picture.turnX = picture.turnY = (data ^ is(TURNS_LOW)) & 1;
		}
		break;
	case 0x0B:
		if (is(RESETS)) {
			nmkSideHold(nowTicks(), !data);
		} else {
			nmkSideKeep(nowTicks(), (data ^ is(KEEPS_LOW)) & 1);
		}
		break;
	case 0x0C: picture.bank = low ? (uint8_t) data : picture.bank; break;
	case 0x0F:
		if (is(BANKED)) {
			sideOkiWrite(nowTicks(), 0, (uint8_t) data);
		} else if (hw.machine->sound->player != NMK_68000) {
			nmkSideCommand(nowTicks(), data, mask);
		}
		break;
	case 0x18:
	case 0x1F:
		if (low && hw.machine->sound->parts == NMK_LAST) {
			if (at == 0x18) {
				nmkSidePart(nowTicks(), 0, (uint8_t) data);
			} else {
				sideOkiWrite(nowTicks(), 0, (uint8_t) data);
			}
		}
		break;
	default: break;
	}
}

// --- Where the maps are seen from ---

static void placesSet(void) {
	struct NmkPicture* const p = &picture;
	const uint16_t* const s = board.scroll[0];
	for (unsigned n = 0; n < 2; n++) {
		const uint16_t* const map = board.scroll[n];
		p->across[n] = (uint16_t) (map[0] << 8 | (map[1] & 0xFF)), p->down[n] = (uint16_t) (map[2] << 8 | (map[3] & 0xFF));
	}
	p->part = s[0] >> 4 & hw.parts;
	if (is(PLACES) || hw.machine->areas == vandyke) {
		p->across[0] = (uint16_t) (s[0] << 8 | s[1] >> 8), p->down[0] = (uint16_t) (s[2] << 8 | s[3] >> 8);
	} else if (hw.machine->areas == mustang || hw.machine->areas == tdragonb2) {
		p->across[0] = s[0], p->down[0] = s[2];
	} else if (hw.machine->areas == manybloc) {
		p->across[0] = board.more[0x41], p->down[0] = board.more[0x61];
	} else if (hw.machine->areas == bjtwin) {
		p->across[0] = 0, p->down[0] = (uint16_t) -s[2];
	} else if (hw.machine->areas == afega || hw.machine->areas == firehawk) {
		enum AfegaMaps const maps = hw.machine->afega;
		p->across[0] = maps == AFEGA_REDHAWKI ? s[2] & 0xFF : maps == AFEGA_LOWER ? s[1] : (uint16_t) (s[1] - 0x100);
		p->down[0] = maps == AFEGA_REDHAWKI ? s[3] & 0xFF : maps == AFEGA_FIREHAWK ? (uint16_t) (s[3] + 0x100) : (uint16_t) (s[0] + (maps == AFEGA_LOWER ? 0x100 : 0));
		p->textAcross = maps == AFEGA_FIREHAWK ? 0 : s[3], p->textDown = maps == AFEGA_FIREHAWK ? 0 : s[2];
	}
}

static void placeWrite(enum What what, unsigned at, uint16_t data, uint16_t mask) {
	bool const upper = what == SCROLL_UPPER || what == SCROLL_UPPER_SECOND;
	unsigned const n = what == SCROLL_SECOND || what == SCROLL_UPPER_SECOND;
	uint16_t* const place = &board.scroll[n][at & 3];
	switch (what) {
	case SCROLL_WORDS: *place = is(PLACES) ? *place : data; break;  // (nothing is there on the board that has the place in its registers)
	case SCROLL_AFEGA: *place = (uint16_t) ((*place & ~mask) | (data & mask)); break;
	case SCROLL_PLAIN: *place = data; break;
	case SCROLL_HALVES:
		if (data < 0x200) {  // (2 and 3: written as well, and nothing is known to come of it)
			*place = data & 0x100 ? (uint16_t) ((*place & 0xFF00) | (data & 0xFF)) : (uint16_t) ((*place & 0xFF) | data << 8);
		}
		break;
	default:
		if (mask & (upper ? 0xFF00 : 0xFF)) {
			*place = upper ? data >> 8 : data & 0xFF;
		}
		break;
	}
	placesSet();
}

// --- The 68000's bus ---

static const struct Area* areaOf(uint32_t address) {
	for (const struct Area* a = hw.machine->areas; a->what; a++) {
		if (address - a->start <= a->end - a->start) {
			return a;
		}
	}
	return NULL;
}

static uint16_t* memoryOf(const struct Area* a) {
	switch (a->what) {
	case WORK: case STRANGE: case SWAPPED: return board.ram;
	case MORE: case SCROLL_RAM: return board.more;
	case COLORS: return picture.color;
	case BACK: return picture.back;
	case SECOND: return picture.second;
	case TEXT: return picture.text;
	case LINES: return picture.rows;
	default: return NULL;
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	address &= hw.machine->mask;
	const struct Area* const a = areaOf(address);
	if (!a) {
		return 0;
	}
	unsigned const at = a->words ? (address - a->start) / 2 % a->words : (address - a->start) / 2;
	const uint16_t* const memory = memoryOf(a);
	if (memory) {
		return memory[at];
	}
	switch (a->what) {
	case REGISTERS: return registerRead(at, mask);
	case SCROLL_AFEGA: return board.scroll[0][at & 3];
	case THIRD: return (uint16_t) *hw.third;
	case VOICES: return at == 0 || at == 8 ? sideOkiRead(nowTicks(), at >> 3) : 0;
	case VOICE: return at == 1 ? sideOkiRead(nowTicks(), 0) : 0;
	case ALWAYS_3: return 3;
	case ALWAYS_EE: return 0xEE;
	case FIRST_PORT: return (uint16_t) *hw.first;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	address &= hw.machine->mask;
	const struct Area* const a = areaOf(address);
	if (!a) {
		return;
	}
	unsigned const at = a->words ? (address - a->start) / 2 % a->words : (address - a->start) / 2;
	uint16_t* const memory = memoryOf(a);
	if (memory) {
		if (a->what == STRANGE && mask != 0xFFFF) {
			uint8_t const byte = (uint8_t) (mask & 0xFF ? data : data >> 8);
			memory[at] = guardAsks && arcMameLike ? data & mask : (uint16_t) (byte * 0x101);  // (MAME's controller leaves the other half 0)
		} else {
			memory[at] = (uint16_t) ((memory[at] & ~mask) | (data & mask));
		}
		if (a->what == COLORS) {
			nmkColor(&picture, at);
		} else if (a->what == SCROLL_RAM) {
			placesSet();
		} else if (a->what == LINES && !at) {
			picture.part = picture.rows[0] >> 12 & hw.parts;
		}
		return;
	}
	bool const low = mask & 0xFF;
	switch (a->what) {
	case REGISTERS: registerWrite(at, data, mask); break;
	case MAP_PART: picture.fixedBank = low ? (uint8_t) data : picture.fixedBank; break;
	case VOICES:
		if (low && (at == 0 || at == 8)) {
			sideOkiWrite(nowTicks(), at >> 3, (uint8_t) data);
		} else if (low && at >= 0x10) {
			nmkSidePart(nowTicks(), at & 7, (uint8_t) data);
		}
		break;
	case VOICE:
		if (low && !at) {
			sideOkiWrite(nowTicks(), 0, (uint8_t) data);
		}
		break;
	case SCROLL_TWIN:
		if (low && at) {
			board.scroll[0][2] = data & 0xFF;
			placesSet();
		} else if (low) {
			picture.bank = (uint8_t) data;
		}
		break;
	case THIRD: case ALWAYS_3: case ALWAYS_EE: case FIRST_PORT: break;
	default: placeWrite(a->what, at, data, mask); break;
	}
}

// Memories that take up whole pages are read in place, and written so unless a write does more
static void busMap(void) {
	enum { PAGE = 0x1000 };
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	uint32_t const mask = hw.machine->mask;
	for (uint32_t base = 0; base < 0x1000000; base += mask + 1) {
		arc68kMap(&bus, base, base + hw.machine->program - 1, arcMemory("maincpu")->data, NULL);
		for (const struct Area* a = hw.machine->areas; a->what; a++) {
			uint16_t* const memory = memoryOf(a);
			uint32_t const size = a->words ? a->words * 2u : a->end + 1 - a->start;
			if (!memory || a->what == COLORS || a->what == LINES || a->what == SCROLL_RAM || (a->start | (a->end + 1) | size) % PAGE) {
				continue;
			}
			for (uint32_t at = a->start; at < a->end; at += PAGE) {
				uint16_t* const page = memory + (at - a->start) % size / 2;
				if (areaOf(at) == a && areaOf(at + PAGE - 1) == a) {  // (or part of it is another's, who comes first)
					arc68kMap(&bus, base + at, base + at + PAGE - 1, page, a->what == STRANGE ? NULL : page);
				}
			}
		}
	}
}

// --- The controller that guards a game ---

static uint8_t guardRead(uint32_t address) {
	guardAsks = true;
	uint8_t const data = arc68kByteRead(&bus, address);
	guardAsks = false;
	return data;
}

static void guardWrite(uint32_t address, uint8_t data) {
	guardAsks = true;
	arc68kByteWrite(&bus, address, data);
	guardAsks = false;
}

static unsigned lineAt(uint64_t ticks) {
	return (unsigned) (hw.screen.blank + ticks / hw.screen.line) % hw.screen.lines;
}

// The graphics as the NMK214s give them once they are told how
static void unscramble(void) {
	bool const told = guard.settings[0] & guard.settings[1] & 0x80;
	for (unsigned n = 0; n < 2; n++) {
		uint8_t const setting = told ? guard.settings[n] : 0;
		if (setting != hw.shown[n]) {
			struct ArcMemory* const m = arcMemory(n ? "bgtile" : "sprites");
			const uint8_t* const from = n ? hw.tiles : hw.sprites;
			hw.shown[n] = setting;
			if (setting) {
				nmkUnscramble(m->data, from, (uint32_t) m->size, n, setting & 7);
			} else {
				memcpy(m->data, from, m->size);
			}
		}
	}
}

// --- Time ---

static void holdsSet(void) {
	bool const reset = nmkSideHolds();
	if (board.reset && !reset) {
		arc68kReset(&board.m68, &bus);
	}
	board.reset = reset;
	board.m68.held = reset || (is(GUARDED) && guard.holds);
}

static void runTo(uint64_t ticks) {
	arc68kRun(&board.m68, &bus, arcCycles(&board.clock, ticks));
	if (is(COPIED_CONTROL)) {
		copiedTo(ticks);
	}
	if (is(GUARDED)) {
		nmkGuardTo(&guard, ticks);
		if (is(SCRAMBLED)) {
			unscramble();
		}
	}
	if (hw.machine->sound->player == NMK_004) {  // (which watches the 68000)
		nmkSideTo(ticks);
	}
	holdsSet();
}

static void copy(void) {
	uint16_t list[NMK_LIST];
	const uint16_t* from = board.ram + (is(UPPER_LIST) ? STRAHL_LIST : LIST);
	if (hw.machine->areas->what == SWAPPED) {
		for (unsigned i = 0; i < NMK_LIST; i++) {
			unsigned const at = LIST + i;
			list[i] = board.ram[(at & ~0x480u) | (at >> 3 & 0x80) | (at << 3 & 0x400)];
		}
		from = list;
	}
	nmkCopy(&picture, from);
	nmkSprites(&picture, &hw.look);
	if (is(WAITS) && !arcMameLike) {
		board.m68.clock += (int64_t) (board.clock.hertz * COPY_TIME / 1000000);
	}
}

static void lineShow(unsigned line) {
	unsigned const y = line - hw.look.top;
	if (y < hw.look.lines) {
		if (is(CONTROLLED) || is(COPIED_CONTROL)) {
			picture.across[0] = board.ram[0x9F00 / 2];  // (the controller may copy it to the place it belongs)
		}
		nmkLine(&picture, &hw.look, y);
	}
}

// --- Loading ---

static uint8_t orderedByte(uint8_t data, const uint8_t* order) {  // the first: where bit 7 comes from
	unsigned out = 0;
	for (unsigned i = 0; i < 8; i++) {
		out = out << 1 | (data >> order[i] & 1);
	}
	return (uint8_t) out;
}

static void bytesOrder(const char* tag, const uint8_t* order) {
	struct ArcMemory* const m = arcMemory(tag);
	for (size_t i = 0; m && i < m->size; i++) {
		m->data[i] = orderedByte(m->data[i], order);
	}
}

static void wordSet(uint32_t at, uint16_t data) {
	uint8_t* const program = arcMemory("maincpu")->data;
	program[at] = (uint8_t) (data >> 8), program[at + 1] = (uint8_t) data;
}

// Afega's programs, with lines 17 to 13 of their address exchanged
static bool linesOrder(const char* init) {
	static const struct { const char* name; uint8_t from[5]; } orders[] = {
		{ "redhawk", { 16, 15, 14, 17, 13 } }, { "redhawki", { 15, 16, 17, 14, 13 } }, { "redhawksa", { 16, 17, 15, 14, 13 } }, { "redhawkg", { 15, 14, 16, 17, 13 } },
		{ "grdnstrm", { 16, 17, 14, 15, 13 } }, { "grdnstrmg", { 13, 16, 15, 14, 17 } }, { "grdnstrmau", { 13, 16, 14, 15, 17 } },
		{ "redfoxwp2a", { 16, 17, 13, 14, 15 } }, { "bubl2000", { 13, 14, 15, 16, 17 } }, { "spec2k", { 17, 13, 14, 15, 16 } },
	};
	struct ArcMemory* const m = arcMemory("maincpu");
	for (unsigned n = 0; n < sizeof(orders) / sizeof(orders[0]); n++) {
		if (strcmp(init, orders[n].name)) {
			continue;
		}
		uint8_t* const old = malloc(m->size);
		if (!old) {
			return false;
		}
		memcpy(old, m->data, m->size);
		for (uint32_t at = 0; at < m->size; at++) {
			uint32_t from = at & ~0x3E000u;
			for (unsigned i = 0; i < 5; i++) {
				from |= (at >> orders[n].from[i] & 1) << (17 - i);
			}
			m->data[at] = old[from % m->size];
		}
		free(old);
	}
	return true;
}

// powerinsc's sprites, a dot's four bits in four ROMs: the lower half of the memory has bits 1 and 0 in the two bytes of a word, the upper one 3 and 2,
// all of them turned over; 16 lines of a tile's left half, then those of its right one. (Found by looking for powerins's sprites in them: all but
// 113 of the 65,536 tiles are the same, and those are what the copy has drawn anew. MAME doesn't show this set's.)
static bool planesJoin(void) {
	struct ArcMemory* const m = arcMemory("sprites");
	size_t const half = m->size / 2;
	uint8_t* const old = malloc(m->size);
	if (!old) {
		return false;
	}
	memcpy(old, m->data, m->size);
	for (size_t line = 0; line < half / 2; line++) {
		const uint8_t *const low = old + 2 * line, *const high = low + half;
		for (unsigned x = 0; x < 8; x += 2) {
			unsigned dots = 0;
			for (unsigned i = 0; i < 2; i++) {
				unsigned const bit = 7 - x - i;
				dots = dots << 4 | (high[0] >> bit & 1u) << 3 | (high[1] >> bit & 1u) << 2 | (low[0] >> bit & 1u) << 1 | (low[1] >> bit & 1u);
			}
			m->data[4 * line + x / 2] = (uint8_t) ~dots;
		}
	}
	free(old);
	return true;
}

static bool decode(void) {
	static const uint8_t pair[8] = { 7, 6, 5, 3, 4, 2, 1, 0 }, turned[8] = { 0, 1, 2, 3, 4, 5, 6, 7 }, nibbles[8] = { 3, 2, 1, 0, 7, 6, 5, 4 };
	static const uint8_t words[16] = { 14, 12, 10, 8, 7, 5, 3, 1, 15, 13, 11, 9, 6, 4, 2, 0 };
	const char* const init = arcGame.set->init;
	struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("bgtile"), *const sprites = arcMemory("sprites");
	if (!strcmp(init, "tdragonb")) {
		for (uint32_t at = 0; at < program->size; at += 2) {
			unsigned const from = (unsigned) (program->data[at] << 8 | program->data[at + 1]);
			unsigned to = 0;
			for (unsigned i = 0; i < 16; i++) {
				to = to << 1 | (from >> words[i] & 1);
			}
			wordSet(at, (uint16_t) to);
		}
	}
	if (!strcmp(init, "tdragonb") || !strcmp(init, "ssmissin")) {
		bytesOrder("bgtile", pair), bytesOrder("sprites", pair);
	} else if (!strcmp(init, "nmk") || !strcmp(init, "gunnailb")) {  // as NMK's controller would have it
		nmkUnscramble(sprites->data, sprites->data, (uint32_t) sprites->size, 0, 2);
		nmkUnscramble(tiles->data, tiles->data, (uint32_t) tiles->size, 1, 6);
	} else if (!strcmp(init, "tomagic")) {
		bytesOrder("sprites", turned);
	} else if (!strcmp(init, "acrobatmbl")) {  // two calls into RAM that a PIC writes, whose program hasn't been read out: MAME's stand-ins
		wordSet(0x6C8, 0x0000), wordSet(0x6CA, 0x2D84), wordSet(0x6D4, 0x0000), wordSet(0x6D6, 0x3510);
	} else if (!strcmp(init, "macrossbl")) {   // a sum over 98000 to 9BFFF, where something is that nobody knows
		wordSet(0x1C4, 0x0000);
	}
	if (!strcmp(hw.machine->name, "powerinsc")) {
		bytesOrder("bgtile", nibbles);
		return planesJoin();
	} else if (hw.machine->afega == AFEGA_LOWER) {
		bytesOrder("bgtile", nibbles), bytesOrder("sprites", nibbles);
	}
	return linesOrder(init);
}

// The lines that a frame's interrupts and the copy of the sprites' list begin with
static bool eventsLoad(void) {
	uint8_t* const events = hw.events;
	if (hw.machine->times == BLOCK) {
		events[248] = 1 << 4 | 1 << 1 | COPY, events[0] = 1 << 2;
	} else if (hw.machine->times == COPIED) {
		events[240] = 1 << 4 | COPY;
	} else if (!is(PROM)) {
		events[240] = 1 << 4, events[242] = COPY, events[16] = 1 << 2, events[68] = events[196] = 1 << 1;
	} else {
		const struct ArcMemory* const prom = arcMemory("nmk_irq:vtiming");
		uint8_t before = 0xFF;
		if (!prom || prom->size < 0x100) {
			return false;
		}
		bool const halved = prom->size > 0x100;  // (Comad's: twice as large, with line 5 of its address at 0)
		for (unsigned line = 0; line < hw.screen.lines; line += 2) {
			unsigned const at = (line / 2 + (arcMameLike ? TIMES_FROM : TIMES_AHEAD)) % TIMES + TIMES_FROM;
			uint8_t const now = prom->data[halved ? (at & 0x1F) | (at << 1 & 0x1C0) : at];
			uint8_t const rises = now & ~before;
			events[line] = (uint8_t) ((rises & 0x80 ? 1u << (now >> 4 & 7) & ~1u : 0) | (rises & 1 ? COPY : 0));
			before = now;
		}
	}
	return true;
}

static uint8_t* kept(const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	uint8_t* const copy = m ? malloc(m->size) : NULL;
	if (copy) {
		memcpy(copy, m->data, m->size);
	}
	return copy;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->clock * arcCpuPercent / 100, board.clock.base = hw.screen.hertz;
	board.copiedClock.hertz = 4915200 / 2 / 4, board.copiedClock.base = hw.screen.hertz;  // (MAME's guess)
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	board.clock.rest %= hw.screen.hertz, board.copiedClock.rest %= hw.screen.hertz;
	if (is(COPIED_CONTROL)) {
		arc6805Loaded(&board.copied);
	}
	clocksSet();
	board.late &= 1, board.reset &= 1;
	board.stage %= CLOSED + 1, board.given = board.given > sizeof(numbers) ? sizeof(numbers) : board.given;
	picture.part &= hw.parts, picture.turnX &= 1, picture.turnY &= 1;
	if (is(GUARDED)) {
		nmkGuardLoaded(&guard);
	}
	if (is(SCRAMBLED)) {
		unscramble();
	}
	nmkSideLoaded();
	nmkColors(&picture);
	nmkSprites(&picture, &hw.look);
}

static bool partsLoad(void) {
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct NmkGuardWiring with = { hw.screen.hertz, hw.machine->game ? hw.machine->game : 0xFF, guardRead, guardWrite, lineAt };
	if (!program || program->size < hw.machine->program || !arcMemory("bgtile") || !arcMemory("sprites") || !decode() || !eventsLoad() ||
		!nmkPictureLoad(&hw.look) || !nmkSideLoad(hw.machine->sound, hw.screen.hertz) || (is(GUARDED) && !nmkGuardLoad(&with))) {
		return false;
	}
	if (is(SCRAMBLED)) {
		hw.tiles = kept("bgtile"), hw.sprites = kept("sprites");
		if (!hw.tiles || !hw.sprites) {
			return false;
		}
	}
	arcWordsToHost(program->data, program->size);
	busMap();
	return true;
}

static void portsFind(void) {
	hw.answers = is(ANSWERS_LAST) ? 0x0F : 0xFF;
	for (unsigned i = 0; i < 8; i++) {
		const char* const tag = hw.machine->ports[i];
		if (tag == answer) {
			hw.answers = is(ANSWERS_LAST) ? hw.answers : (uint8_t) i;
		} else if (tag) {
			hw.ports[i] = arcPort(tag);
		}
	}
	hw.first = arcPort("IN1"), hw.third = arcPort("IN2");
}

static void unload(void) {
	nmkSideUnload();
	free(hw.tiles);
	free(hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(arcGame.set->machine, machines[i].name)) {
			hw.machine = &machines[i];
		}
	}
	if (hw.machine) {
		hw.screen = screens[hw.machine->times];
		hw.look = *hw.machine->look;
	}
	if (hw.machine && hw.machine->sound && nmkSideNeedsRom(hw.machine->sound)) {
		unload();
		snprintf(problem, size, "NMK's NMK004 needs its own ROM: nmk004.zip, with nmk004.bin, beside the set or in the system folder");
		return false;
	}
	if (!hw.machine || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	portsFind();
	if (is(COPIED_CONTROL)) {
		static const char* const tags[5] = { "DSW1", "DSW2", "BUTTONS", "P1", "P2" };
		const struct ArcMemory* const program = arcMemory("mcu");
		if (!program || program->size < 0x1000) {
			unload();
			snprintf(problem, size, "the program of this set's 68705 is missing");
			return false;
		}
		for (unsigned i = 0; i < 5; i++) {
			hw.switches[i] = arcPort(tags[i]);
		}
		hw.copied = (struct Arc6805Bus) { .program = program->data, .wide = true, .in = copiedIn, .out = copiedOut };
	}
	for (const struct Area* a = hw.machine->areas; a->what; a++) {
		hw.parts = a->what == BACK && a->end - a->start > 0x4000 ? 3 : hw.parts;
	}
	arcOutput.width = hw.look.width, arcOutput.height = hw.look.lines;
	arcOutput.frameRate = (double) hw.screen.hertz / hw.screen.line / hw.screen.lines;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), hw.machine->areas->start };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) picture.back, sizeof(picture.back), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) picture.second, sizeof(picture.second), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) picture.text, sizeof(picture.text), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) picture.color, sizeof(picture.color), 0 };
	arcStatePart(&picture, sizeof(picture), NULL);
	if (is(GUARDED)) {
		arcStatePart(&guard, sizeof(guard), NULL);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&picture, 0, sizeof(picture));
	clocksSet();
	controllerGive();
	if (is(COPIED_CONTROL)) {
		arc6805Power(&board.copied, &hw.copied);
	}
	nmkSidePower();
	if (is(GUARDED)) {
		nmkGuardPower(&guard);
	}
	if (is(SCRAMBLED)) {
		unscramble();
	}
	placesSet();
	nmkColors(&picture);
	nmkSprites(&picture, &hw.look);
	arc68kPower(&board.m68, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint32_t const end = (uint32_t) hw.screen.lines * hw.screen.line;
	clocksSet();
	for (unsigned n = 0; n < hw.screen.lines; n++) {
		unsigned const line = (hw.screen.blank + n) % hw.screen.lines;
		uint8_t const events = board.late && line >= hw.screen.blank ? 0 : hw.events[line];
		if (events & ~COPY) {
			board.pending |= events & ~COPY;
			asksSet();
		}
		if (events & COPY) {
			copy();
		}
		if (!arcMameLike) {
			lineShow(line);
		}
		runTo((uint64_t) (n + 1) * hw.screen.line);
	}
	board.late = 0;
	if (is(SWITCHED)) {
		picture.turnX = ~*hw.ports[2] >> 8 & 1, picture.turnY = ~*hw.ports[2] >> 9 & 1;
	}
	for (unsigned line = 0; arcMameLike && line < hw.screen.blank; line++) {
		lineShow(line);
	}
	unsigned const n = nmkSideFrame(end, sums);
	arcSoundFinish(sums, n);
	if (is(GUARDED)) {
		nmkGuardFrame(&guard, end);
	}
	if (is(COPIED_CONTROL)) {
		board.copied.clock -= arcClockFrame(&board.copiedClock, end);
	}
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, end));
}

static void mode(void) {
}

const struct ArcBoard nmk16Board = { "NMK's 16-bit boards and those made after them", load, unload, power, frame, mode };
