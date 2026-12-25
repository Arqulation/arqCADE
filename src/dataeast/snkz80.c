/* Copyright (c) Ernesto Corvi, Tim Lindquist, Carlos A. Lozano, Bryan McPhail, Jarek Parchanski, Nicola Salmoria, Tomasz Slanina, Phil Stroffolino, Acho A. Tang, Victor Trucco
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/snk.cpp and snk_v.cpp, and sound/snkwave.cpp (BSD-3-Clause). */

// SNK's boards of 1983 to 1988 with three Z80s: two that share the picture's memories and wake each other, and one for the sound. The picture is a map
// that scrolls, on the first boards two, with sprites of 16 or 32 dots a side and letters over them. The highest number of a sprite's dots is
// clear, and on most boards the one below it makes what is under it darker.

#include "snkz80.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../psg.h"
#include "../tiles.h"
#include "../ym3526.h"
#include "../ym3812.h"
#include "../y8950.h"
#include "../slices.h"

enum {
	RATE = 60, BASE = 48000000, TICKS = BASE / RATE, TALL_TOP = 8, MOST_WIDE = 400, MOST_HIGH = 232, HUES = 0x400, PENS = 16, GROUPS = HUES / PENS,
	SOUND_HERTZ = 4000000, PSG_HERTZ = SOUND_HERTZ / 2, PSG_STEPS = 5, WAVE_CLOCKS = 256, WAVE_HERTZ = 2 * SOUND_HERTZ, WAVE_STEPS = 16,
	SOUND_RAM = 0x1000,
};
// Where each memory is in the one that has them all
enum Area { OBJECTS, LETTERS = 0x1800, FIELD = 0x2000, FRONT = 0x4000, SHARED = 0x4800, SHARED_2 = 0x5000, OWN = 0x5800, RAM = 0x6000, LARGE_FIRST = 0, SMALL_FIRST = 0x800 };
enum Layer { BACK, FORE, SMALL, LARGE, NEAR_SMALL, NEAR_LARGE, LAYERS };  // the last two: where the players are, for the board to say who is near them
enum { X, Y };
#define SCROLL_OF(layer, axis) (2 * (layer) + (axis))

// What the two main Z80s find beside memories
enum Read { NOTHING, WAKE_OTHER, PORT, NEAR = PORT + 16, NEAR_LAST = NEAR + 6, SMALLS = NEAR + 8, LARGES = SMALLS + 8 };
enum Write { UNUSED, WOKEN, LATCH, SPLIT, FORE_HUES, FLIP, FLIP_HUES, FLIP_BANK, BACK_BANK, LETTER_HUES, LETTER_BANK, BALL, SCROLL, UPPER = SCROLL + 2 * LAYERS };
// The writes that have the ninth bits of several scroll registers, and which bit is whose
enum Uppers { UPPER_MARVINS, UPPER_JCROSS, UPPER_SGLADIAT, UPPER_ASO, UPPER_TNK3, UPPER_IKARI, UPPER_IKARI_OBJECTS, UPPER_NEAR, UPPER_GWAR, UPPER_GWARA, UPPER_TDFEVER };
#define TO(layer, axis) (uint8_t) (SCROLL_OF(layer, axis) + 1)
static const struct {
	uint8_t flip, bank;          // the bits that turn the picture and choose the letters' second half, or 0
	uint8_t to[8];               // by the bit: a scroll register and 1, or 0
} uppers[] = {
	[UPPER_MARVINS] = { 0, 0, { TO(SMALL, X), TO(FORE, X), TO(BACK, X) } },
	[UPPER_JCROSS] = { 0, 0, { TO(SMALL, X), TO(BACK, X), 0, TO(SMALL, Y), TO(BACK, Y) } },
	[UPPER_SGLADIAT] = { 0, 0, { TO(SMALL, X), TO(BACK, X) } },
	[UPPER_ASO] = { 0x20, 0, { TO(SMALL, X), TO(BACK, X), 0, TO(SMALL, Y), TO(BACK, Y) } },
	[UPPER_TNK3] = { 0x80, 0x40, { TO(SMALL, X), TO(BACK, X), 0, TO(SMALL, Y), TO(BACK, Y) } },
	[UPPER_IKARI] = { 0, 0, { TO(BACK, Y), TO(BACK, X) } },
	[UPPER_IKARI_OBJECTS] = { 0, 0, { 0, 0, TO(SMALL, Y), TO(LARGE, Y), TO(SMALL, X), TO(LARGE, X) } },
	[UPPER_NEAR] = { 0, 0, { [6] = TO(NEAR_SMALL, Y), [7] = TO(NEAR_SMALL, X) } },
	[UPPER_GWAR] = { 0x04, 0, { TO(BACK, Y), TO(BACK, X), 0, 0, TO(SMALL, Y), TO(LARGE, Y), TO(SMALL, X), TO(LARGE, X) } },
	[UPPER_GWARA] = { 0x10, 0, { TO(BACK, Y), TO(BACK, X) } },
	[UPPER_TDFEVER] = { 0, 0, { [6] = TO(LARGE, X), [7] = TO(LARGE, Y) } },
};

struct Block {                       // a memory at whole pages of 256 bytes
	uint8_t from, to;
	uint16_t at;
};
struct Place {
	uint16_t at;
	uint8_t read, write;
};
struct Side {                        // what one of the two Z80s sees
	uint8_t romTo;               // the ROM's last page
	bool wide;                   // a place is at all of its page's addresses
	struct Block blocks[10];
	const struct Place *own, *also;
};
#define IN(n) (PORT + (n))
enum { SWITCHES_1 = 10, SWITCHES_2, PORTS };
#define SCROLLS(y0, x0, layer) { y0, 0, SCROLL + SCROLL_OF(layer, Y) }, { x0, 0, SCROLL + SCROLL_OF(layer, X) }

static const struct Place marvinsCommon[] = {
	SCROLLS(0xF800, 0xF900, SMALL), SCROLLS(0xFA00, 0xFB00, FORE), SCROLLS(0xFC00, 0xFD00, BACK), { 0xFE00, 0, SPLIT }, { 0xFF00, 0, UPPER + UPPER_MARVINS }, { 0 }
};
static const struct Place marvinsMain[] = {
	{ 0x6000, 0, FORE_HUES }, { 0x8000, IN(0), 0 }, { 0x8100, IN(1), 0 }, { 0x8200, IN(2), 0 }, { 0x8300, 0, LATCH }, { 0x8400, IN(SWITCHES_1), 0 },
	{ 0x8500, IN(SWITCHES_2), 0 }, { 0x8600, 0, FLIP }, { 0x8700, WAKE_OTHER, WOKEN }, { 0 }
};
static const struct Place marvinsSub[] = { { 0x8700, WAKE_OTHER, WOKEN }, { 0 } };
static const struct Place madcrashMain[] = {
	{ 0xC800, 0, FORE_HUES }, SCROLLS(0xF800, 0xF900, BACK), { 0xFA00, 0, SPLIT }, { 0xFB00, 0, UPPER + UPPER_MARVINS }, SCROLLS(0xFC00, 0xFD00, SMALL),
	SCROLLS(0xFE00, 0xFF00, FORE), { 0 }
};
static const struct Place madcrashSub[] = {
	{ 0x8700, 0, WOKEN }, { 0xA000, 0, WOKEN }, SCROLLS(0xD800, 0xD900, BACK), { 0xDA00, 0, SPLIT }, { 0xDB00, 0, UPPER + UPPER_MARVINS },
	SCROLLS(0xDC00, 0xDD00, SMALL), SCROLLS(0xDE00, 0xDF00, FORE), { 0 }
};
static const struct Place madcrushPictures[] = {
	{ 0xC800, 0, FORE_HUES }, SCROLLS(0xF800, 0xF900, SMALL), SCROLLS(0xFA00, 0xFB00, FORE), SCROLLS(0xFC00, 0xFD00, BACK), { 0xFE00, 0, SPLIT },
	{ 0xFF00, 0, UPPER + UPPER_MARVINS }, { 0 }
};
static const struct Place wokenAtA000[] = { { 0xA000, 0, WOKEN }, { 0 } };
#define PLACES_JCROSS(base) { (base), IN(0), 0 }, { (base) + 0x100, IN(1), 0 }, { (base) + 0x200, IN(2), 0 }, { (base) + 0x300, 0, LATCH }, \
	{ (base) + 0x400, IN(SWITCHES_1), 0 }, { (base) + 0x500, IN(SWITCHES_2), 0 }, { (base) + 0x700, WAKE_OTHER, WOKEN }
static const struct Place jcrossMain[] = { PLACES_JCROSS(0xA000), { 0xA600, 0, FLIP_HUES }, { 0xD300, 0, UPPER + UPPER_JCROSS }, SCROLLS(0xD400, 0xD500, SMALL), SCROLLS(0xD600, 0xD700, BACK), { 0 } };
static const struct Place jcrossSub[] = { { 0xA700, WAKE_OTHER, WOKEN }, { 0 } };
static const struct Place sgladiatMain[] = { PLACES_JCROSS(0xA000), { 0xA600, 0, FLIP_HUES }, { 0xD300, 0, UPPER + UPPER_SGLADIAT }, SCROLLS(0xD400, 0xD500, SMALL), SCROLLS(0xD600, 0xD700, BACK), { 0 } };
static const struct Place sgladiatSub[] = {
	{ 0xA000, WAKE_OTHER, WOKEN }, { 0xA600, 0, FLIP_HUES }, { 0xDB00, 0, UPPER + UPPER_SGLADIAT }, SCROLLS(0xDC00, 0xDD00, SMALL), SCROLLS(0xDE00, 0xDF00, BACK), { 0 }
};
static const struct Place hal21Main[] = { PLACES_JCROSS(0xC000), { 0xC600, 0, FLIP_BANK }, { 0xD300, 0, UPPER + UPPER_JCROSS }, SCROLLS(0xD400, 0xD500, SMALL), SCROLLS(0xD600, 0xD700, BACK), { 0 } };
#define PLACES_ASO { 0xC000, IN(0), 0 }, { 0xC100, IN(1), 0 }, { 0xC200, IN(2), 0 }, { 0xC400, 0, LATCH }, { 0xC500, IN(SWITCHES_1), 0 }, { 0xC600, IN(SWITCHES_2), 0 }, \
	{ 0xC700, WAKE_OTHER, WOKEN }
static const struct Place asoMain[] = {
	PLACES_ASO, { 0xC800, 0, UPPER + UPPER_ASO }, SCROLLS(0xC900, 0xCA00, SMALL), SCROLLS(0xCB00, 0xCC00, BACK), { 0xCF00, 0, BACK_BANK }, { 0 }
};
static const struct Place wakeAtC000[] = { { 0xC000, WAKE_OTHER, WOKEN }, { 0xC700, WAKE_OTHER, WOKEN }, { 0 } };
static const struct Place wakeAtC700[] = { { 0xC700, WAKE_OTHER, WOKEN }, { 0 } };
static const struct Place tnk3Main[] = {
	PLACES_ASO, { 0xC300, IN(3), BALL }, { 0xC800, 0, UPPER + UPPER_TNK3 }, SCROLLS(0xC900, 0xCA00, SMALL), SCROLLS(0xCB00, 0xCC00, BACK), { 0 }
};
static const struct Place ikariCommon[] = {
	{ 0xC980, 0, LETTER_HUES }, SCROLLS(0xCC00, 0xCC80, NEAR_SMALL), { 0xCD80, 0, UPPER + UPPER_NEAR }, { 0xCE00, NEAR, 0 }, { 0xCE20, NEAR + 1, 0 }, { 0xCE40, NEAR + 2, 0 },
	{ 0xCE60, NEAR + 3, 0 }, { 0xCE80, NEAR + 4, 0 }, { 0xCEA0, NEAR + 5, 0 }, { 0xCEE0, NEAR_LAST, 0 }, { 0 }
};
static const struct Place ikariMain[] = {
	PLACES_ASO, { 0xC300, IN(3), 0 }, SCROLLS(0xC800, 0xC880, BACK), { 0xC900, 0, UPPER + UPPER_IKARI }, SCROLLS(0xCA00, 0xCA80, SMALL), SCROLLS(0xCB00, 0xCB80, LARGE),
	{ 0xCD00, 0, UPPER + UPPER_IKARI_OBJECTS }, { 0 }
};
static const struct Place bermudatCommon[] = {
	SCROLLS(0xC800, 0xC840, BACK), { 0xC880, 0, UPPER + UPPER_GWARA }, { 0xC8C0, 0, LETTER_BANK }, SCROLLS(0xC900, 0xC940, SMALL), SCROLLS(0xC980, 0xC9C0, LARGE),
	{ 0xCA80, 0, UPPER + UPPER_IKARI_OBJECTS }, { 0 }
};
static const struct Place bermudatMain[] = {
	PLACES_ASO, { 0xC300, IN(3), 0 }, SCROLLS(0xCA00, 0xCA40, NEAR_SMALL), { 0xCAC0, 0, SPLIT }, { 0xCB00, SMALLS, 0 }, { 0xCB10, SMALLS + 1, 0 }, { 0xCB20, SMALLS + 2, 0 },
	{ 0xCB30, SMALLS + 3, 0 }, { 0xCB40, SMALLS + 4, 0 }, { 0xCB50, SMALLS + 5, 0 }, { 0xCB60, SMALLS + 6, 0 }, { 0xCB70, SMALLS + 7, 0 }, SCROLLS(0xCC00, 0xCC40, NEAR_LARGE),
	{ 0xCC80, 0, UPPER + UPPER_NEAR }, { 0xCCC0, LARGES, 0 }, { 0xCCD0, LARGES + 1, 0 }, { 0xCCE0, LARGES + 2, 0 }, { 0xCCF0, LARGES + 3, 0 }, { 0 }
};
static const struct Place gwarCommon[] = { { 0xC8C0, 0, LETTER_BANK }, { 0 } };
static const struct Place gwarMain[] = {
	PLACES_ASO, { 0xC300, IN(3), 0 }, SCROLLS(0xC800, 0xC840, BACK), { 0xC880, 0, UPPER + UPPER_GWAR }, SCROLLS(0xC900, 0xC940, SMALL), SCROLLS(0xC980, 0xC9C0, LARGE),
	{ 0xCAC0, 0, SPLIT }, { 0 }
};
static const struct Place gwaraCommon[] = { { 0xF8C0, 0, LETTER_BANK }, { 0 } };
static const struct Place gwaraMain[] = {
	PLACES_ASO, { 0xC300, IN(3), 0 }, SCROLLS(0xF800, 0xF840, BACK), { 0xF880, 0, UPPER + UPPER_GWARA }, SCROLLS(0xF900, 0xF940, SMALL), SCROLLS(0xF980, 0xF9C0, LARGE),
	{ 0xFA80, 0, UPPER + UPPER_IKARI_OBJECTS }, { 0xFAC0, 0, SPLIT }, { 0 }
};
static const struct Place tdfeverMain[] = {
	{ 0xC000, IN(0), 0 }, { 0xC080, IN(1), 0 }, { 0xC100, IN(2), 0 }, { 0xC180, IN(3), 0 }, { 0xC200, IN(4), 0 }, { 0xC280, IN(5), 0 }, { 0xC300, IN(6), 0 }, { 0xC380, IN(7), 0 },
	{ 0xC400, IN(8), 0 }, { 0xC480, IN(9), 0 }, { 0xC500, 0, LATCH }, { 0xC580, IN(SWITCHES_1), 0 }, { 0xC600, IN(SWITCHES_2), 0 }, { 0xC700, WAKE_OTHER, WOKEN },
	SCROLLS(0xC800, 0xC840, BACK), { 0xC880, 0, UPPER + UPPER_GWARA }, { 0xC900, 0, UPPER + UPPER_TDFEVER }, SCROLLS(0xC980, 0xC9C0, LARGE), { 0 }
};
#define PICTURES { 0xD0, 0xD7, FIELD }, { 0xD8, 0xDF, SHARED }, { 0xE0, 0xF7, OBJECTS }
#define BLOCKS_MARVINS { { 0xC0, 0xCF, OBJECTS }, { 0xD0, 0xD7, FRONT }, { 0xD8, 0xDF, SHARED }, { 0xE0, 0xE7, FIELD }, { 0xE8, 0xEF, SHARED_2 }, { 0xF0, 0xF7, LETTERS } }

// The sound part's Z80
enum SoundRead { TAKE = 1, BEAT_TAKEN, COMMAND_TAKEN, FREE, FM_TAKEN, STATE, CHIP };
enum SoundWrite { NOTES = 1, WAVES = 5, ANSWER = 11, CHIPS };
struct SoundSide {
	uint16_t romTo, ramFrom, ramTo;
	struct Place places[16];
};
enum Commands { BY_LATCH, BY_NMI, BY_STATE };  // how a command asks for its attention
enum Chip { NONE, OPL, OPL_2, OPL_SAMPLES };
struct Sound {
	const struct SoundSide* side;
	enum Commands commands;
	uint32_t beatHertz, beatBase;        // how often it is woken by a counter: a rate over a number
	bool beatIsNmi, beatStays;           // by its NMI; until it answers, or until the interrupt is taken
	enum Chip chips[2];                  // none: two PSGs, and a wave of its own on the first board
	bool wave;
	double gains[2];
};
#define CHIP_PLACES(a, b, n) { a, CHIP + (n), CHIPS + 2 * (n) }, { b, 0, CHIPS + 2 * (n) + 1 }
static const struct SoundSide marvinsSound = { 0x3FFF, 0xE000, 0xE7FF, {
	{ 0x4000, TAKE, 0 }, { 0x8000, 0, NOTES }, { 0x8001, 0, NOTES + 1 }, { 0x8002, 0, WAVES }, { 0x8003, 0, WAVES + 1 }, { 0x8004, 0, WAVES + 2 }, { 0x8005, 0, WAVES + 3 },
	{ 0x8006, 0, WAVES + 4 }, { 0x8007, 0, WAVES + 5 }, { 0x8008, 0, NOTES + 2 }, { 0x8009, 0, NOTES + 3 }, { 0xA000, BEAT_TAKEN, 0 } } };
static const struct SoundSide jcrossSound = { 0x3FFF, 0x8000, 0x87FF, {
	{ 0xA000, TAKE, 0 }, { 0xC000, COMMAND_TAKEN, 0 }, { 0xE000, 0, NOTES }, { 0xE001, 0, NOTES + 1 }, { 0xE004, 0, NOTES + 2 }, { 0xE005, 0, NOTES + 3 } } };
static const struct SoundSide hal21Sound = { 0x3FFF, 0x8000, 0x87FF, {
	{ 0xA000, TAKE, 0 }, { 0xC000, COMMAND_TAKEN, 0 }, { 0xE000, 0, NOTES }, { 0xE001, 0, NOTES + 1 }, { 0xE008, 0, NOTES + 2 }, { 0xE009, 0, NOTES + 3 } } };
static const struct SoundSide tnk3Sound = { 0x7FFF, 0x8000, 0x87FF, {
	{ 0xA000, TAKE, 0 }, { 0xC000, FREE, 0 }, CHIP_PLACES(0xE000, 0xE001, 0), { 0xE004, COMMAND_TAKEN, 0 }, { 0xE006, FM_TAKEN, 0 } } };
static const struct SoundSide asoSound = { 0xBFFF, 0xC000, 0xC7FF, {
	{ 0xD000, TAKE, 0 }, { 0xE000, FREE, 0 }, CHIP_PLACES(0xF000, 0xF001, 0), { 0xF004, COMMAND_TAKEN, 0 }, { 0xF006, FM_TAKEN, 0 } } };
static const struct SoundSide laterSound = { 0xBFFF, 0xC000, 0xCFFF, {
	{ 0xE000, TAKE, 0 }, { 0xF800, STATE, ANSWER }, CHIP_PLACES(0xE800, 0xEC00, 0), CHIP_PLACES(0xF000, 0xF400, 1) } };
static const struct Sound sounds[] = {
	{ &marvinsSound, BY_LATCH, SOUND_HERTZ, 0x4000, true, true, { NONE }, true, { 0 } }, { &jcrossSound, BY_NMI, 244, 1, false, true, { NONE }, false, { 0 } },
	{ &hal21Sound, BY_NMI, 220, 1, false, false, { NONE }, false, { 0 } }, { &tnk3Sound, BY_STATE, 0, 0, false, false, { OPL, NONE }, false, { 2, 0 } },
	{ &asoSound, BY_STATE, 0, 0, false, false, { OPL, NONE }, false, { 2, 0 } }, { &laterSound, BY_STATE, 0, 0, false, false, { OPL, OPL }, false, { 2, 2 } },
	{ &laterSound, BY_STATE, 0, 0, false, false, { OPL_2, NONE }, false, { 2, 0 } }, { &laterSound, BY_STATE, 0, 0, false, false, { OPL, OPL_SAMPLES }, false, { 2, 2 } },
	{ &laterSound, BY_STATE, 0, 0, false, false, { OPL_2, OPL_SAMPLES }, false, { 1, 2 } }, { &laterSound, BY_STATE, 0, 0, false, false, { OPL, OPL_SAMPLES }, false, { 1, 1 } },
	{ &laterSound, BY_STATE, 0, 0, false, false, { NONE, OPL_SAMPLES }, false, { 0, 1 } },
};
enum { SOUND_MARVINS, SOUND_JCROSS, SOUND_HAL21, SOUND_TNK3, SOUND_ASO, SOUND_ATHENA, SOUND_FITEGOLF, SOUND_VICTROAD, SOUND_CHOPPER, SOUND_TDFEVER, SOUND_TDFEVER2 };

enum Look { TWO_FIELDS, ONE_FIELD, ONE_BANKED, ONE_COLORED, LARGE_FIELD, WIDE_FIELD, WIDE_LARGE };  // what the picture is made of, see below
struct Machine {
	const char* name;
	uint32_t hertz;
	uint16_t slices;                     // to a frame: how often the Z80s take turns
	enum Look look;
	uint8_t sound, objects;              // how many of the sprites count
	uint16_t objectsHigh, moved[2];      // how high the sprites' plane is, and where the map starts beside others (its lines: when it is turned)
	struct Side sides[2];
};
#define MARVINS_HERTZ 3360000
#define TNK3_HERTZ 3350000
#define BLOCKS_BERMUDAT { PICTURES, { 0xF8, 0xFF, LETTERS } }
#define SIDES_TNK3 { { 0xBF, false, { { 0xD0, 0xD7, OBJECTS }, { 0xD8, 0xF7, FIELD }, { 0xF8, 0xFF, LETTERS } }, tnk3Main, NULL }, \
	{ 0xBF, false, { { 0xC8, 0xCF, OBJECTS }, { 0xD0, 0xEF, FIELD }, { 0xF0, 0xF7, OWN }, { 0xF8, 0xFF, LETTERS } }, wakeAtC000, NULL } }
#define SIDES_IKARI { { 0xBF, false, { { 0xD0, 0xD7, FIELD }, { 0xD8, 0xDF, FIELD }, { 0xE0, 0xF7, OBJECTS }, { 0xF8, 0xFF, LETTERS } }, ikariMain, ikariCommon }, \
	{ 0xBF, false, { { 0xD0, 0xD7, FIELD }, { 0xD8, 0xDF, FIELD }, { 0xE0, 0xF7, OBJECTS }, { 0xF8, 0xFF, LETTERS } }, wakeAtC000, ikariCommon } }
#define SIDE_GWAR(places) { 0xBF, false, BLOCKS_BERMUDAT, places, gwarCommon }
#define SIDES_TDFEVER { SIDE_GWAR(tdfeverMain), SIDE_GWAR(wakeAtC000) }
static const struct Machine machines[] = {
	{ "marvins", MARVINS_HERTZ, 100, TWO_FIELDS, SOUND_MARVINS, 25, 256, { 0, 0 },
		{ { 0x5F, false, BLOCKS_MARVINS, marvinsMain, marvinsCommon }, { 0x5F, false, BLOCKS_MARVINS, marvinsSub, marvinsCommon } } },
	{ "vangrd2", MARVINS_HERTZ, 100, TWO_FIELDS, SOUND_MARVINS, 25, 256, { 0, 0 }, {
		{ 0x7F, true, { { 0xC0, 0xC7, OBJECTS }, { 0xD0, 0xD7, FIELD }, { 0xD8, 0xDF, SHARED }, { 0xE0, 0xE7, FRONT }, { 0xE8, 0xEF, SHARED_2 }, { 0xF0, 0xF7, LETTERS } },
			madcrashMain, marvinsMain + 1 },
		{ 0x9F, false, { { 0xC0, 0xC7, FRONT }, { 0xC8, 0xCF, SHARED_2 }, { 0xD0, 0xD7, LETTERS }, { 0xE0, 0xE7, OBJECTS }, { 0xF0, 0xF7, FIELD }, { 0xF8, 0xFF, SHARED } },
			madcrashSub, NULL } } },
	{ "madcrush", MARVINS_HERTZ, 100, TWO_FIELDS, SOUND_MARVINS, 25, 256, { 0, 0 }, {
		{ 0x7F, true, { { 0xC0, 0xC7, OBJECTS }, { 0xD0, 0xD7, FRONT }, { 0xD8, 0xDF, SHARED_2 }, { 0xE0, 0xE7, FIELD }, { 0xE8, 0xEF, SHARED }, { 0xF0, 0xF7, LETTERS } },
			madcrushPictures, marvinsMain + 1 },
		{ 0x9F, true, { { 0xC0, 0xC7, OBJECTS }, { 0xC8, 0xCF, SHARED_2 }, { 0xD0, 0xD7, FRONT }, { 0xE0, 0xE7, FIELD }, { 0xE8, 0xEF, SHARED }, { 0xF0, 0xF7, LETTERS } },
			madcrushPictures, wokenAtA000 } } },
	{ "jcross", TNK3_HERTZ, 100, ONE_BANKED, SOUND_JCROSS, 25, 512, { 0, 0 }, {
		{ 0x9F, false, { { 0xD8, 0xDF, OBJECTS }, { 0xE0, 0xEF, FIELD }, { 0xF0, 0xF7, LETTERS } }, jcrossMain, NULL },
		{ 0x7F, false, { { 0xC0, 0xC7, OBJECTS }, { 0xC8, 0xD7, FIELD }, { 0xE0, 0xE7, LETTERS } }, jcrossSub, NULL } } },
	{ "sgladiat", TNK3_HERTZ, 100, ONE_FIELD, SOUND_JCROSS, 25, 256, { 0, 0 }, {
		{ 0x9F, false, { { 0xD8, 0xDF, OBJECTS }, { 0xE0, 0xE7, FIELD }, { 0xE8, 0xEF, OWN }, { 0xF0, 0xF7, LETTERS } }, sgladiatMain, NULL },
		{ 0x7F, false, { { 0xC0, 0xC7, OBJECTS }, { 0xC8, 0xCF, FIELD }, { 0xE0, 0xE7, LETTERS } }, sgladiatSub, NULL } } },
	{ "hal21", TNK3_HERTZ, 100, ONE_BANKED, SOUND_HAL21, 50, 512, { 0, 256 }, {
		{ 0x7F, false, { { 0xE0, 0xE7, OBJECTS }, { 0xE8, 0xF7, FIELD }, { 0xF8, 0xFF, LETTERS } }, hal21Main, NULL },
		{ 0x9F, false, { { 0xC0, 0xC7, OBJECTS }, { 0xD0, 0xDF, FIELD }, { 0xE8, 0xEF, LETTERS } }, wokenAtA000, NULL } } },
	{ "aso", TNK3_HERTZ, 100, ONE_BANKED, SOUND_ASO, 50, 512, { 256, 0 }, {
		{ 0xBF, false, { { 0xD8, 0xDF, SHARED }, { 0xE0, 0xE7, OBJECTS }, { 0xE8, 0xF7, FIELD }, { 0xF8, 0xFF, LETTERS } }, asoMain, NULL },
		{ 0xBF, false, { { 0xC8, 0xCF, SHARED }, { 0xD0, 0xD7, OBJECTS }, { 0xD8, 0xE7, FIELD }, { 0xF8, 0xFF, LETTERS } }, wakeAtC000, NULL } } },
	{ "tnk3", TNK3_HERTZ, 100, ONE_COLORED, SOUND_TNK3, 50, 512, { 0, 0 }, SIDES_TNK3 },
	{ "athena", TNK3_HERTZ, 100, ONE_COLORED, SOUND_ATHENA, 50, 512, { 0, 0 }, SIDES_TNK3 },
	{ "fitegolf", TNK3_HERTZ, 100, ONE_COLORED, SOUND_FITEGOLF, 50, 512, { 0, 0 }, SIDES_TNK3 },
	{ "fitegolf2", TNK3_HERTZ, 100, ONE_COLORED, SOUND_FITEGOLF, 50, 512, { 0, 0 }, SIDES_TNK3 },
	{ "countryc", TNK3_HERTZ, 100, ONE_COLORED, SOUND_FITEGOLF, 50, 512, { 0, 0 }, SIDES_TNK3 },
	{ "ikari", TNK3_HERTZ, 100, LARGE_FIELD, SOUND_ATHENA, 50, 512, { 0, 0 }, SIDES_IKARI },
	{ "victroad", TNK3_HERTZ, 100, LARGE_FIELD, SOUND_VICTROAD, 50, 512, { 0, 0 }, SIDES_IKARI },
	{ "bermudat", SOUND_HERTZ, 400, WIDE_FIELD, SOUND_VICTROAD, 64, 512, { 0, 0 },
		{ { 0xBF, false, BLOCKS_BERMUDAT, bermudatMain, bermudatCommon }, { 0xBF, false, BLOCKS_BERMUDAT, wakeAtC700, bermudatCommon } } },
	{ "psychos", SOUND_HERTZ, 400, WIDE_FIELD, SOUND_VICTROAD, 64, 512, { 0, 0 },
		{ { 0xBF, false, BLOCKS_BERMUDAT, bermudatMain, bermudatCommon }, { 0xBF, false, BLOCKS_BERMUDAT, wakeAtC700, bermudatCommon } } },
	{ "gwar", SOUND_HERTZ, 400, WIDE_FIELD, SOUND_VICTROAD, 64, 512, { 0, 0 }, { SIDE_GWAR(gwarMain), SIDE_GWAR(wakeAtC000) } },
	{ "gwara", SOUND_HERTZ, 400, WIDE_FIELD, SOUND_VICTROAD, 64, 512, { 0, 0 },
		{ { 0xBF, false, { { 0xC8, 0xCF, LETTERS }, PICTURES }, gwaraMain, gwaraCommon }, { 0xBF, false, { { 0xC8, 0xCF, LETTERS }, PICTURES }, wakeAtC000, gwaraCommon } } },
	{ "chopper1", SOUND_HERTZ, 400, WIDE_FIELD, SOUND_CHOPPER, 64, 512, { 0, 0 },
		{ { 0xBF, false, BLOCKS_BERMUDAT, bermudatMain, bermudatCommon }, SIDE_GWAR(wakeAtC000) } },
	{ "choppera", SOUND_HERTZ, 400, WIDE_FIELD, SOUND_CHOPPER, 64, 512, { 0, 0 }, { SIDE_GWAR(gwarMain), SIDE_GWAR(wakeAtC000) } },
	{ "tdfever", SOUND_HERTZ, 100, WIDE_LARGE, SOUND_TDFEVER, 32, 512, { 0, 0 }, SIDES_TDFEVER },
	{ "tdfever2", SOUND_HERTZ, 100, WIDE_LARGE, SOUND_TDFEVER2, 32, 512, { 0, 0 }, SIDES_TDFEVER },
};

enum { SAID_FM_1 = 1, SAID_FM_2 = 2, SAID_BUSY = 4, SAID_COMMAND = 8 };  // the sound part's state, as its program reads it
static struct {
	struct ArcZ80 cpus[2], sound;
	struct ArcClock clock, soundClock, beatClock;
	struct Psg notes[2];
	struct Ym3526 opl[2];
	struct Ym3812 opl2;
	struct Y8950 y8950;
	int64_t beats;                       // of the counter in this frame
	int64_t waveAt;                      // of the wave's samples
	uint16_t waveStep, waveCount;
	int16_t wave[WAVE_STEPS];
	uint16_t scroll[2 * LAYERS];
	uint16_t backHues, foreHues, letterHues, backBank, letterBank;
	uint8_t wavePlace;
	uint8_t split, flip, ball;
	uint8_t woken[2];                    // the lines that wake each main Z80, until it has seen it
	uint8_t latch, pending, said, chipAsked[2], beatLine;
	uint8_t turned[2], turnedWhere[2];   // gwar: how often a player's lever has stood between two places, and where it was
	uint8_t notesRest;                   // cycles of the sound's Z80 that made no step of its PSGs yet when the frame began
	uint8_t late, spare;
	uint8_t ram[RAM], soundRam[SOUND_RAM];
} board;

enum Answerer { BY_BUSY, BY_PENDING, BY_BONUS, BY_BALL_X, BY_BALL_Y, BY_LEVER, BY_CHOSEN_LEVER };
enum { ANSWERS = 4 };
static struct {
	const struct Machine* machine;
	const struct Sound* sound;
	const uint32_t *port[PORTS], *bonus, *balls[2][2], *levers[2], *leverKind;
	struct { uint8_t mask, who, which; } answers[PORTS][ANSWERS];
	const uint8_t *rom[2], *soundRom;
	struct ArcTiles letters, fields[2], small, large;
	uint32_t hues[HUES];
	bool psychos, shifted;
	int left;                            // of the sprites' plane beside the picture's
} hw;
static struct ArcZ80Bus buses[2], soundBus;
static uint16_t clearPens[GROUPS][PENS], solidPens[GROUPS][PENS];
static uint16_t dots[MOST_WIDE * MOST_HIGH];
static uint8_t recorded[Y8950_MEMORY];       // the Y8950's sounds, which repeat in what it reaches
static struct ArcCanvas canvas = { .dots = dots };
static unsigned drawn;                       // the first line of the picture that isn't there yet
static const struct PsgWiring wiring = { .steps = PSG_STEPS };
static struct ArcStream notes[2], waves, fm[2];

// --- The sound ---

static void waveTo(int64_t clock) {          // SNK's own voice: 16 steps of a wave
	enum { LAST = 0x1000, SILENT = 0xFFF };
	for (; board.waveAt + WAVE_CLOCKS <= clock; board.waveAt += WAVE_CLOCKS) {
		int32_t sum = 0;
		for (int left = board.waveStep == SILENT ? 0 : WAVE_CLOCKS; left > 0;) {
			int const until = LAST - board.waveCount, steps = until < left ? until : left;
			sum += board.wave[board.wavePlace] * steps;
			board.waveCount = (uint16_t) (board.waveCount + steps);
			if (steps == until) {
				board.waveCount = board.waveStep, board.wavePlace = (board.wavePlace + 1) & (WAVE_STEPS - 1);
			}
			left -= steps;
		}
		arcStreamAdd(&waves, (int16_t) sum, (int16_t) sum);
	}
}

static void waveWrite(unsigned at, uint8_t data) {
	enum { LEVEL = 16 };
	if (at == 0) {
		board.waveStep = (uint16_t) ((board.waveStep & 0x03F) | (data & 0xFC) << 4);
	} else if (at == 1) {
		board.waveStep = (uint16_t) ((board.waveStep & 0xFC0) | (data & 0x3F));
	} else {
		unsigned const n = 2 * (at - 2);                 // it goes up through them, and down again through what they lack
		board.wave[n] = (int16_t) ((data >> 4 & 7) * LEVEL), board.wave[n + 1] = (int16_t) ((data & 7) * LEVEL);
		board.wave[WAVE_STEPS - 1 - n] = (int16_t) ~board.wave[n], board.wave[WAVE_STEPS - 2 - n] = (int16_t) ~board.wave[n + 1];
	}
}

static void chipTo(unsigned n, int64_t now) {
	switch (hw.sound->chips[n]) {
	case OPL: ym3526To(&board.opl[n], now, &fm[n]); break;
	case OPL_2: ym3812To(&board.opl2, now, &fm[n]); break;
	case OPL_SAMPLES: y8950To(&board.y8950, recorded, now, &fm[n]); break;
	default: break;
	}
}
static void chipWrite(unsigned n, unsigned port, uint8_t data) {
	switch (hw.sound->chips[n]) {
	case OPL: ym3526Write(&board.opl[n], port, data); break;
	case OPL_2: ym3812Write(&board.opl2, port, data); break;
	case OPL_SAMPLES: y8950Write(&board.y8950, recorded, port, data); break;
	default: break;
	}
}
static uint8_t chipRead(unsigned n) {
	switch (hw.sound->chips[n]) {
	case OPL: return ym3526Read(&board.opl[n], 0);
	case OPL_2: return ym3812Read(&board.opl2, 0);
	case OPL_SAMPLES: return y8950Read(&board.y8950, recorded, 0);
	default: return 0;
	}
}
static bool chipAsks(unsigned n) {
	enum Chip const chip = hw.sound->chips[n];
	return chip == OPL ? ym3526Irq(&board.opl[n]) : chip == OPL_2 ? ym3812Irq(&board.opl2) : chip == OPL_SAMPLES && y8950Irq(&board.y8950);
}
static int64_t chipNext(unsigned n) {
	enum Chip const chip = hw.sound->chips[n];
	return chip == OPL ? ym3526Next(&board.opl[n]) : chip == OPL_2 ? ym3812Next(&board.opl2) : chip == OPL_SAMPLES ? y8950Next(&board.y8950) : INT64_MAX;
}

static void soundAsk(void) {  // what follows for the Z80 from the board's flip-flops
	switch (hw.sound->commands) {
	case BY_STATE:
		for (unsigned n = 0; n < 2; n++) {
			bool const asks = chipAsks(n);
			board.said |= asks && !board.chipAsked[n] ? 1 << n : 0;
			board.chipAsked[n] = asks;
		}
		board.sound.irq = board.said & (SAID_FM_1 | SAID_FM_2 | SAID_COMMAND) ? 1 : 0;
		break;
	default: break;
	}
	int64_t next = hw.sound->beatHertz ? arcCycles(&board.soundClock, arcTicks(&board.beatClock, board.beats + 1)) + 1 : INT64_MAX;
	for (unsigned n = 0; n < 2; n++) {
		int64_t const own = chipNext(n);
		next = own < next ? own : next;
	}
	board.sound.event = next;
}

// On a board where a command asks by the NMI. One flip-flop is both the NMI's line and the busy bit that the main program waits for: its next command comes
// so soon after that bit goes that it would else be lost.
static void commandAsk(void) {
	board.sound.nmi |= !(board.said & SAID_COMMAND);
	board.said |= SAID_COMMAND | SAID_BUSY;
}

static void soundEvent(int64_t now) {
	if (hw.sound->beatHertz && now >= arcCycles(&board.soundClock, arcTicks(&board.beatClock, board.beats + 1))) {
		board.beats++;
		if (hw.sound->beatIsNmi) {
			board.sound.nmi |= !board.beatLine, board.beatLine = 1;
		} else {
			board.sound.irq = 1;
		}
	}
	chipTo(0, now);
	chipTo(1, now);
	soundAsk();
	board.sound.event = board.sound.event <= now ? now + 1 : board.sound.event;
}

static void soundTaken(void) {
	if (hw.sound->commands == BY_LATCH || (hw.sound->commands == BY_NMI && !hw.sound->beatStays)) {
		board.sound.irq = 0;
	}
}

enum { NOTES_EVERY = PSG_CLOCKS * SOUND_HERTZ / PSG_HERTZ };
static int64_t notesStep(int64_t cycles) {           // the PSGs' steps up to then, from the frame's start
	return (cycles + board.notesRest) / NOTES_EVERY;
}

static const struct Place* soundPlace(uint16_t a) {
	for (const struct Place* p = hw.sound->side->places; p->at; p++) {
		if (p->at == a) {
			return p;
		}
	}
	return NULL;
}

static uint8_t soundRead(uint16_t a) {
	const struct Place* const p = soundPlace(a);
	unsigned const what = p ? p->read : 0;
	uint8_t data = 0xFF;
	switch (what) {
	case 0: return 0;
	case TAKE:
		board.pending = 0;
		board.sound.irq = hw.sound->commands == BY_LATCH ? 0 : board.sound.irq;
		return board.latch;
	case BEAT_TAKEN: board.beatLine = 0; break;
	case COMMAND_TAKEN:
		board.said &= (uint8_t) ~(hw.sound->commands == BY_NMI ? SAID_COMMAND | SAID_BUSY : SAID_COMMAND);
		soundAsk();
		break;
	case FREE:
		board.latch = 0;
		board.said &= (uint8_t) ~SAID_BUSY;
		break;
	case FM_TAKEN:
		board.said &= (uint8_t) ~SAID_FM_1;
		soundAsk();
		break;
	case STATE: return board.said;
	default:
		chipTo(what - CHIP, arcZ80Now());
		data = chipRead(what - CHIP);
		soundAsk();
		break;
	}
	return data;
}

static void soundWrite(uint16_t a, uint8_t data) {
	const struct Place* const p = soundPlace(a);
	unsigned const what = p ? p->write : 0;
	int64_t const now = arcZ80Now();
	if (what >= CHIPS) {
		unsigned const n = (what - CHIPS) / 2;
		chipTo(n, now);
		chipWrite(n, (what - CHIPS) & 1, data);
		soundAsk();
	} else if (what == ANSWER) {
		board.said &= (uint8_t) ((data >> 4 & 3) | (data >> 4 & 4) | (data >> 4 & 8) | 0xF0);
		soundAsk();
	} else if (what >= WAVES) {
		waveTo(2 * now);
		waveWrite(what - WAVES, data);
	} else if (what >= NOTES) {
		unsigned const n = (what - NOTES) / 2;
		if ((what - NOTES) & 1) {
			psgTo(&board.notes[n], &wiring, notesStep(now), &notes[n]);
			psgWrite(&board.notes[n], &wiring, data);
		} else {
			psgAddress(&board.notes[n], data);
		}
	}
}

static uint8_t soundIn(uint16_t port) {
	if (hw.sound->commands == BY_NMI && hw.sound->beatStays && !(port & 0xFF)) {
		board.sound.irq = 0;
		return 0xFF;
	}
	return 0;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void latchWrite(uint64_t ticks, uint8_t data) {
	soundTo(ticks);
	board.latch = data, board.pending = 1;
	switch (hw.sound->commands) {
	case BY_LATCH: board.sound.irq = 1; break;
	case BY_NMI: commandAsk(); break;
	default:
		board.said |= SAID_COMMAND | SAID_BUSY;
		soundAsk();
		break;
	}
}

// --- The picture ---

static const uint16_t* pensOf(uint16_t (*pens)[PENS], unsigned hue) {
	return pens[hue / PENS % GROUPS];
}

// The letters' map has its columns 2 to 33 in one half of their memory. The two on either side are in the other half, and hide all under them.
static struct ArcCell letterCell(unsigned column, unsigned row) {
	enum { HUE = 0x180, ASIDE = 0x20 };
	unsigned const c = column - 2;
	bool const aside = c & ASIDE;
	unsigned const code = board.ram[LETTERS + (aside ? 0x400 : 0) + (c & 0x1F) * 32 + row];
	unsigned const group = hw.machine->look == LARGE_FIELD ? 0 : code >> 5;
	return (struct ArcCell) { .tile = board.letterBank + code, .pens = pensOf(aside ? solidPens : clearPens, HUE + board.letterHues + group * PENS) };
}
static struct ArcCell wideLetterCell(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = (uint32_t) board.letterBank + board.ram[LETTERS + column * 32 + row], .pens = pensOf(clearPens, board.letterHues) };
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = board.ram[FRONT + column * 32 + row], .pens = pensOf(clearPens, 0x080u + board.foreHues) };
}
static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = board.ram[FIELD + column * 32 + row], .pens = pensOf(solidPens, 0x100u + board.backHues) };
}
static struct ArcCell bankedCell(unsigned column, unsigned row) {
	unsigned const rows = hw.machine->look == ONE_FIELD ? 32 : 64;
	return (struct ArcCell) { .tile = (uint32_t) board.backBank + board.ram[FIELD + column * rows + row], .pens = pensOf(solidPens, 0x080u + board.backHues) };
}
static struct ArcCell coloredCell(unsigned column, unsigned row) {
	const uint8_t* const cell = board.ram + FIELD + 2 * (column * 64 + row);
	return (struct ArcCell) { .tile = cell[0] | (cell[1] & 0x30u) << 4, .pens = pensOf(solidPens, 0x080u + ((cell[1] & 15u) ^ 8) * PENS) };
}
static struct ArcCell largeCell(unsigned column, unsigned row) {
	const uint8_t* const cell = board.ram + FIELD + 2 * (column * 32 + row);
	return (struct ArcCell) { .tile = cell[0] | (cell[1] & 3u) << 8, .pens = pensOf(solidPens, 0x100u + (cell[1] >> 4 & 7) * PENS) };
}
static struct ArcCell wideCell(unsigned column, unsigned row) {
	static uint16_t empty[GROUPS][PENS];  // where there is no such tile, all of it has the last color
	const uint8_t* const cell = board.ram + FIELD + 2 * (column * 32 + row);
	unsigned const code = cell[0] | (cell[1] & 15u) << 8, base = hw.machine->look == WIDE_LARGE ? 0x200 : 0x300;
	unsigned const hue = base + board.backHues + (cell[1] >> 4 & (hw.psychos ? 7 : 15)) * PENS, group = hue / PENS % GROUPS;
	if (code < hw.fields[0].count) {
		return (struct ArcCell) { .tile = code, .pens = solidPens[group] };
	}
	for (unsigned i = 0; i < PENS; i++) {
		empty[group][i] = (uint16_t) (group * PENS + PENS - 1);
	}
	return (struct ArcCell) { .tile = 0, .pens = empty[group] };
}

struct Plane {                                       // how a machine's sprites are read
	const struct ArcTiles* tiles;
	uint16_t hue;
	uint8_t planes;
	bool shades;                                 // the number below the last one darkens
};

static void objectDraw(const struct Plane* p, uint32_t tile, unsigned group, bool flipX, bool flipY, int x, int y) {
	int const size = p->tiles->width, last = (1 << p->planes) - 1;
	const uint8_t* const from = p->tiles->dots + (size_t) (tile % p->tiles->count) * (size_t) (size * size);
	unsigned const hue = p->hue + (group << p->planes);
	for (int row = y < canvas.top ? canvas.top - y : 0; row < size && y + row < canvas.bottom; row++) {
		const uint8_t* const line = from + (flipY ? size - 1 - row : row) * size;
		uint16_t* const to = dots + (y + row) * canvas.width;
		for (int i = x < 0 ? -x : 0; i < size && x + i < canvas.width; i++) {
			int const pen = line[flipX ? size - 1 - i : i];
			if (pen == last - 1 && p->shades) {
				uint16_t const under = to[x + i];
				to[x + i] = p->planes == 3 ? under | 0x200 : under >= 0x200 && under < 0x300 ? under + 0x100 : under;
			} else if (pen != last) {
				to[x + i] = (uint16_t) (hue + (unsigned) pen);
			}
		}
	}
}

static int wrapped(int at, int around, int size) {
	at &= around - 1;
	return at > around - size ? at - around : at;
}

static void objectsDraw(const struct Plane* p, enum Layer layer, unsigned first, unsigned from, unsigned to) {
	const struct Machine* const m = hw.machine;
	bool const wide = m->look >= WIDE_FIELD, large = p->tiles == &hw.large;
	int const size = p->tiles->width, scrollX = board.scroll[SCROLL_OF(layer, X)], scrollY = board.scroll[SCROLL_OF(layer, Y)];
	for (unsigned n = from; n < to; n++) {
		const uint8_t* const o = board.ram + OBJECTS + first + 4 * n;
		unsigned const how = o[3];
		uint32_t tile = o[1];
		unsigned group = how & 15;
		bool flipX = false, flipY = false;
		int x, y;
		if (wide) {
			x = -scrollX - 9 + o[2], y = -scrollY + 1 - size + o[0];
			tile |= large ? (how & 0x60) << 3 : (how & 0x08) << 5 | (how & 0x60) << 4;
			group = large ? group : (group & 7) | (from ? 0 : 8);  // (those behind the large ones have colors of their own)
		} else {
			x = scrollX + hw.left - size - o[2], y = -scrollY + 7 - size + o[0];
			tile |= m->look == LARGE_FIELD ? large ? (how & 0x40) << 2 : (how & 0x60) << 3 : p->tiles->count > 256 ? (how & 0x40) << 2 : 0;
			tile |= m->look != LARGE_FIELD && p->tiles->count > 512 ? (how & 0x20) << 4 : 0;
			flipY = m->look != LARGE_FIELD && p->tiles->count <= 512 && how & 0x20;
		}
		x += (how & 0x80) << 1, y += m->look == TWO_FIELDS ? 1 : (how & 0x10) << 4;
		if (m->look == WIDE_LARGE) {                 // (they are the other way round on that board)
			x = 495 - size - x, flipX = true;
		}
		if (board.flip && m->look != LARGE_FIELD) {
			x = (wide ? 495 : 89) - size - x, y = (wide ? 258 : 262) - size - y;
			flipX = !flipX, flipY = !flipY;
		}
		objectDraw(p, tile, group, flipX, flipY, wrapped(x, 512, size), wrapped(y, m->objectsHigh, size));
	}
}

static void mapDraw(const struct ArcTiles* tiles, unsigned columns, unsigned rows, enum Layer layer, struct ArcCell (*cell)(unsigned, unsigned)) {
	const struct Machine* const m = hw.machine;
	bool const flip = board.flip, wide = m->look >= WIDE_FIELD;
	int const movedX = wide ? flip ? 143 : 16 : m->look == TWO_FIELDS ? flip ? 31 : 15 : flip ? 24 : 15, movedY = flip ? -32 : wide ? 0 : 8;
	unsigned const x = (unsigned) (board.scroll[SCROLL_OF(layer, X)] - movedX - m->moved[X]) & (columns * tiles->width - 1);
	unsigned const y = (unsigned) (board.scroll[SCROLL_OF(layer, Y)] - movedY - (flip ? m->moved[Y] : 0)) & (rows * tiles->height - 1);
	arcMap(&canvas, tiles, columns, rows, x, y, flip, flip, cell);
}

static void drawTo(unsigned line) {
	const struct Machine* const m = hw.machine;
	if (line <= drawn) {
		return;
	}
	canvas.left = 0, canvas.right = canvas.width, canvas.top = (int) drawn, canvas.bottom = (int) line;
	struct Plane const three = { &hw.small, 0, 3, true }, large = { &hw.large, 0x080, 3, true };
	struct Plane const four = { &hw.small, 0x100, 4, false }, fourLarge = { &hw.large, m->look == WIDE_LARGE ? 0x100 : 0x200, 4, m->look == WIDE_LARGE };
	unsigned const all = m->objects;
	switch (m->look) {
	case TWO_FIELDS: {
		unsigned const split = board.split >> 2;
		mapDraw(&hw.fields[1], 64, 32, BACK, backCell);
		objectsDraw(&three, SMALL, 0, 0, split);
		mapDraw(&hw.fields[0], 64, 32, FORE, frontCell);
		objectsDraw(&three, SMALL, 0, split, all);
		break;
	}
	case ONE_FIELD: case ONE_BANKED: case ONE_COLORED:
		mapDraw(&hw.fields[0], 64, m->look == ONE_FIELD ? 32 : 64, BACK, m->look == ONE_COLORED ? coloredCell : bankedCell);
		objectsDraw(&three, SMALL, 0, 0, all);
		break;
	case LARGE_FIELD:
		mapDraw(&hw.fields[0], 32, 32, BACK, largeCell);
		objectsDraw(&three, SMALL, SMALL_FIRST, 0, all / 2);
		objectsDraw(&large, LARGE, LARGE_FIRST, 0, all / 2);
		objectsDraw(&three, SMALL, SMALL_FIRST, all / 2, all);
		break;
	case WIDE_FIELD:
		mapDraw(&hw.fields[0], 32, 32, BACK, wideCell);
		objectsDraw(&four, SMALL, SMALL_FIRST, 0, board.split);
		objectsDraw(&fourLarge, LARGE, LARGE_FIRST, 0, all / 2);
		objectsDraw(&four, SMALL, SMALL_FIRST, board.split, all);
		break;
	case WIDE_LARGE:
		mapDraw(&hw.fields[0], 32, 32, BACK, wideCell);
		objectsDraw(&fourLarge, LARGE, LARGE_FIRST, 0, all);
		break;
	}
	if (m->look >= WIDE_FIELD) {
		arcMap(&canvas, &hw.letters, 50, 32, 0, 0, board.flip, board.flip, wideLetterCell);
	} else {
		enum { HIGH = 28 * 8 };
		arcMap(&canvas, &hw.letters, 36, 28, 0, HIGH - TALL_TOP, board.flip, board.flip, letterCell);
	}
	drawn = line;
}

// --- The two main Z80s ---

static unsigned running;                             // which one runs

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void otherWake(void) {
	unsigned const other = running ^ 1;
	uint64_t const now = nowTicks();
	arcZ80Stop();                                // so that the other one doesn't see it much later
	if (other) {
		running = other;
		arcZ80Run(&board.cpus[other], &buses[other], arcCycles(&board.clock, now));
		running = other ^ 1;
	}
	board.cpus[other].nmi |= !board.woken[other], board.woken[other] = 1;
}

// Whether a sprite is near a place, which the board tells for eight of them at a time.
static uint8_t nearRead(unsigned first, unsigned n, enum Layer layer) {
	enum { FAR = 0x20, AROUND = 0x1FF };
	uint8_t bits = 0;
	for (unsigned i = 0; i < 8; i++) {
		const uint8_t* const o = board.ram + OBJECTS + first + 4 * (8 * n + i);
		int const across = (o[2] + ((o[3] & 0x80) << 1) - board.scroll[SCROLL_OF(layer, X)]) & AROUND;
		int const down = (o[0] + ((o[3] & 0x10) << 4) - board.scroll[SCROLL_OF(layer, Y)]) & AROUND;
		bool const far = across > FAR && across <= AROUND + 1 - FAR && down > FAR && down <= AROUND + 1 - FAR;
		bits |= (uint8_t) (!far << i);
	}
	return bits;
}

// gwar's levers skip a place now and then while they are between two of the twelve, as real ones do: the program counts on it.
static uint8_t leverRead(unsigned n) {
	enum { BETWEEN = 15 };
	uint8_t place = (uint8_t) (*hw.levers[n] & 15);
	if ((board.turnedWhere[n] == 5 && place == 6) || (board.turnedWhere[n] == 6 && place == 5)) {
		place = board.turned[n] ? place : BETWEEN;
		board.turned[n] = (board.turned[n] + 1) & 7;
	}
	board.turnedWhere[n] = place;
	return place;
}

static uint8_t portRead(unsigned n) {
	unsigned data = *hw.port[n];
	for (unsigned i = 0; i < ANSWERS && hw.answers[n][i].mask; i++) {
		unsigned const mask = hw.answers[n][i].mask, which = hw.answers[n][i].which;
		unsigned value = 0;
		switch ((enum Answerer) hw.answers[n][i].who) {
		case BY_BUSY:
			soundTo(nowTicks());
			value = board.said & SAID_BUSY ? mask : 0;
			break;
		case BY_PENDING:
			soundTo(nowTicks());
			value = board.pending ? mask : 0;
			break;
		case BY_BONUS: value = *hw.bonus; break;
		case BY_BALL_X: value = *hw.balls[0][board.ball]; break;
		case BY_BALL_Y: value = *hw.balls[1][board.ball]; break;
		case BY_LEVER: value = (unsigned) leverRead(which) << 4; break;
		case BY_CHOSEN_LEVER: value = (*hw.leverKind == 1 ? leverRead(which) : 15u) << 4; break;
		}
		data = (data & ~mask) | (value & mask);
	}
	return (uint8_t) data;
}

static const struct Place* mainPlace(uint16_t a) {
	const struct Side* const side = &hw.machine->sides[running];
	unsigned const mask = side->wide ? 0xFF00 : 0xFFFF;
	for (unsigned list = 0; list < 2; list++) {
		for (const struct Place* p = list ? side->also : side->own; p && p->at; p++) {
			if (p->at == (a & mask)) {
				return p;
			}
		}
	}
	return NULL;
}

static uint8_t mainRead(uint16_t a) {
	const struct Place* const p = mainPlace(a);
	unsigned const what = p ? p->read : NOTHING;
	if (what >= LARGES) {
		return nearRead(LARGE_FIRST, what - LARGES, NEAR_LARGE);
	} else if (what >= SMALLS) {
		return nearRead(SMALL_FIRST, what - SMALLS, NEAR_SMALL);
	} else if (what == NEAR_LAST) {              // two sprites, of which each has two bits
		unsigned const two = nearRead(SMALL_FIRST, what - NEAR, NEAR_SMALL) & 3u;
		return (uint8_t) (two | two << 4);
	} else if (what >= NEAR) {
		return nearRead(SMALL_FIRST, what - NEAR, NEAR_SMALL);
	} else if (what >= PORT) {
		return portRead(what - PORT);
	} else if (what == WAKE_OTHER) {
		otherWake();
		return 0xFF;
	}
	return 0;
}

static void scrollSet(unsigned n, unsigned upper) {
	board.scroll[n] = (uint16_t) ((board.scroll[n] & 0xFF) | (upper ? 0x100 : 0));
}

static void upperWrite(unsigned kind, uint8_t data) {
	board.flip = uppers[kind].flip ? !!(data & uppers[kind].flip) : board.flip;
	board.letterBank = uppers[kind].bank ? data & uppers[kind].bank ? 0x100 : 0 : board.letterBank;
	for (unsigned bit = 0; bit < 8; bit++) {
		unsigned const to = uppers[kind].to[bit];
		if (to) {
			scrollSet(to - 1, data >> bit & 1);
			if (kind == UPPER_NEAR) {
				scrollSet(to - 1 + 2 * (NEAR_LARGE - NEAR_SMALL), data >> bit & 1);
			}
		}
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	const struct Place* const p = mainPlace(a);
	unsigned const what = p ? p->write : UNUSED;
	if (what >= UPPER) {
		upperWrite(what - UPPER, data);
		return;
	} else if (what >= SCROLL) {
		board.scroll[what - SCROLL] = (uint16_t) ((board.scroll[what - SCROLL] & 0x100) | data);
		return;
	}
	switch (what) {
	case WOKEN: board.woken[running] = 0; break;
	case LATCH: latchWrite(nowTicks(), data); break;
	case SPLIT: board.split = data; break;
	case FORE_HUES: board.backHues = data & 0x70, board.foreHues = (uint16_t) ((data & 7) << 4); break;
	case FLIP: board.flip = data >> 7; break;
	case FLIP_BANK:
		board.backBank = (uint16_t) ((data & 0x20) << 3);
		board.flip = data >> 7, board.backHues = (uint16_t) (((data & 15) ^ 8) << 4);
		break;
	case FLIP_HUES: board.flip = data >> 7, board.backHues = (uint16_t) (((data & 15) ^ 8) << 4); break;
	case BACK_BANK: board.backHues = (uint16_t) (((data & 15) ^ 8) << 4), board.backBank = (uint16_t) ((data & 0x30) << 4); break;
	case LETTER_HUES: board.letterHues = (uint16_t) ((data & 1) << 4), board.letterBank = (uint16_t) ((data & 0x10) << 4); break;
	case LETTER_BANK:
		board.letterHues = (uint16_t) ((data & 15) << 4), board.letterBank = (uint16_t) ((data & 0x30) << 4);
		board.backHues = hw.psychos ? data & 0x80 : board.backHues;
		break;
	case BALL: board.ball = data & 1; break;
	default: break;
	}
}

// The boards with large sprites alone show those as they are when the beam is there; one's small map is made so.
static void shownWrite(uint16_t a, uint8_t data) {
	enum { FROM = 0xE000, LAST = 0xE0FF, SHOWN = 0x80, HIGH = 224 };
	if (a >= FROM && a <= LAST) {
		uint8_t* const to = board.ram + OBJECTS + (a - FROM);
		if (*to != data && a < FROM + SHOWN) {
			unsigned const line = (unsigned) (nowTicks() * HIGH / TICKS);
			drawTo(line < HIGH ? line : HIGH);
		}
		*to = data;
	} else {
		mainWrite(a, data);
	}
}

static void mainTaken(void) {
	board.cpus[running].irq = 0;
}

// --- Loading ---

static bool packedLoad(struct ArcTiles* t, const char* tag, unsigned size) {  // two dots to a byte, its lower half on the left
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = 4, .step = size * size * 4, .plane = { 0, 1, 2, 3 } };
	l.count = from ? (uint32_t) (from->size * 2 / (size * size)) : 0;
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * size * 4;
	}
	return from && arcTilesLoad(t, from, &l);
}

static bool objectsLoad(struct ArcTiles* t, const char* tag, unsigned size, unsigned planes) {  // a part of the memory for each plane, the last one first
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = (uint8_t) planes, .step = size * size };
	uint32_t const part = from ? (uint32_t) (from->size / planes) : 0;
	l.count = part * 8 / (size * size);
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = planes == 3 ? i ^ 7 : (size / 8 - 1 - i / 8) * 8 + i % 8, l.y[i] = i * size;
		l.plane[i % 8] = i < planes ? (planes - 1 - i) * part * 8 : l.plane[i % 8];
	}
	return from && arcTilesLoad(t, from, &l);
}

static bool tilesLoad(void) {
	enum Look const look = hw.machine->look;
	bool const wide = look >= WIDE_FIELD, plain = look < LARGE_FIELD;
	unsigned const planes = wide ? 4 : 3;
	return packedLoad(&hw.letters, "tx_tiles", 8) && packedLoad(&hw.fields[look == TWO_FIELDS], "bg_tiles", plain ? 8 : 16)
		&& (look != TWO_FIELDS || packedLoad(&hw.fields[0], "fg_tiles", 8)) && (look == WIDE_LARGE || objectsLoad(&hw.small, "sp16_tiles", 16, planes))
		&& (plain || objectsLoad(&hw.large, "sp32_tiles", 32, planes));
}

static void colorsMake(const struct ArcMemory* proms) {
	static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	bool const crossed = hw.machine->look < LARGE_FIELD;             // each color's four bits come from three chips there
	for (unsigned i = 0; i < HUES; i++) {
		unsigned const a = proms->data[i], b = proms->data[i + HUES], c = proms->data[i + 2 * HUES];
		unsigned const red = crossed ? (c >> 3 & 1) | (a & 0x0E) : a & 15, green = crossed ? (c >> 2 & 1) | (b >> 1 & 6) | (a & 1) << 3 : b & 15;
		unsigned const blue = crossed ? (c & 3) | (b & 3) << 2 : c & 15;
		unsigned levels[3] = { 0, 0, 0 };
		for (unsigned bit = 0; bit < 4; bit++) {
			levels[0] += red >> bit & 1 ? weights[bit] : 0, levels[1] += green >> bit & 1 ? weights[bit] : 0, levels[2] += blue >> bit & 1 ? weights[bit] : 0;
		}
		hw.hues[i] = levels[0] << 16 | levels[1] << 8 | levels[2];
		solidPens[i / PENS][i % PENS] = (uint16_t) i, clearPens[i / PENS][i % PENS] = i % PENS == PENS - 1 ? ARC_CLEAR : (uint16_t) i;
	}
}

static bool portsLoad(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "IN4", "IN5", "IN6", "IN7", "IN8", "IN9", "DSW1", "DSW2" };
	static const struct { const char* name; enum Answerer who; } sources[] = {
		{ "sound_busy_r", BY_BUSY }, { "pending_r", BY_PENDING }, { "snk_bonus_r", BY_BONUS }, { "countryc_trackball_x", BY_BALL_X }, { "countryc_trackball_y", BY_BALL_Y },
		{ "gwar_rotary", BY_LEVER }, { "gwarb_rotary", BY_CHOSEN_LEVER },
	};
	for (unsigned n = 0; n < PORTS; n++) {
		struct ArcPortLine lines[ANSWERS];
		unsigned const count = arcPortLines(tags[n], lines, ANSWERS);
		hw.port[n] = arcPort(tags[n]);
		for (unsigned i = 0; i < count && i < ANSWERS; i++) {
			unsigned k = 0;
			while (k < sizeof(sources) / sizeof(sources[0]) && !strstr(lines[i].name, sources[k].name)) {
				k++;
			}
			if (k == sizeof(sources) / sizeof(sources[0])) {
				snprintf(problem, size, "arqCADE doesn't know what is on a wire of this set's (%s)", lines[i].name);
				return false;
			}
			const char* const which = strchr(lines[i].name, '<');
			hw.answers[n][i].mask = (uint8_t) lines[i].mask, hw.answers[n][i].who = (uint8_t) sources[k].who;
			hw.answers[n][i].which = which ? strtoul(which + 1, NULL, 0) & 1 : 0;
		}
	}
	hw.bonus = arcPort("BONUS"), hw.leverKind = arcPort("JOYSTICK_MODE");
	hw.levers[0] = arcPort("P1ROT"), hw.levers[1] = arcPort("P2ROT");
	hw.balls[0][0] = arcPort("TRACKBALLX1"), hw.balls[0][1] = arcPort("TRACKBALLX2");
	hw.balls[1][0] = arcPort("TRACKBALLY1"), hw.balls[1][1] = arcPort("TRACKBALLY2");
	return true;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.clock.base = board.soundClock.base = BASE;
	board.beatClock.hertz = hw.sound->beatHertz, board.beatClock.base = (uint64_t) BASE * (hw.sound->beatBase ? hw.sound->beatBase : 1);
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.beatClock.rest %= board.beatClock.base;
	for (unsigned i = 0; i < 2; i++) {
		arcZ80Loaded(&board.cpus[i]);
		psgLoaded(&board.notes[i]);
		ym3526Loaded(&board.opl[i]);
		board.turned[i] &= 7;
	}
	arcZ80Loaded(&board.sound);
	board.notesRest %= NOTES_EVERY;
	ym3812Loaded(&board.opl2);
	y8950Loaded(&board.y8950);
	struct ArcStream* const all[] = { &notes[0], &notes[1], &waves, &fm[0], &fm[1] };
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		arcStreamLoaded(all[i]);
	}
	board.wavePlace &= WAVE_STEPS - 1, board.waveCount &= 0xFFF, board.waveStep &= 0xFFF;
	board.waveAt = board.waveAt < -200000 || board.waveAt > 200000 ? 0 : board.waveAt;
	board.flip = board.flip != 0, board.ball &= 1;
	board.split = hw.machine->look == WIDE_FIELD && board.split > hw.machine->objects ? (uint8_t) hw.machine->objects : board.split;
}

static void unload(void) {
	struct ArcTiles* const all[] = { &hw.letters, &hw.fields[0], &hw.fields[1], &hw.small, &hw.large };
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		arcTilesFree(all[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void busesMake(void) {
	const struct Machine* const m = hw.machine;
	for (unsigned i = 0; i < 2; i++) {
		const struct Side* const side = &m->sides[i];
		struct ArcZ80Bus* const bus = &buses[i];
		memset(bus, 0, sizeof(*bus));
		arcZ80Map(bus, 0, (uint16_t) (side->romTo << 8 | 0xFF), hw.rom[i], NULL);
		for (const struct Block* b = side->blocks; b->to; b++) {
			arcZ80Map(bus, (uint16_t) (b->from << 8), (uint16_t) (b->to << 8 | 0xFF), board.ram + b->at, board.ram + b->at);
		}
		bus->readOther = mainRead, bus->writeOther = mainWrite, bus->acknowledge = mainTaken;
	}
	if (!strcmp(m->name, "madcrush")) {          // what goes into this page of its second Z80's memory goes to the colors
		buses[1].write[0xC8] = NULL;
	}
	if (m->look == WIDE_LARGE) {
		buses[0].write[0xE0] = buses[1].write[0xE0] = NULL;
		buses[0].writeOther = buses[1].writeOther = shownWrite;
	}
	const struct SoundSide* const s = hw.sound->side;
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&soundBus, 0, s->romTo, hw.soundRom, NULL);
	arcZ80Map(&soundBus, s->ramFrom, s->ramTo, board.soundRam, board.soundRam);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.event = soundEvent, soundBus.acknowledge = soundTaken;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(machines[i].name, arcGame.set->machine) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory *const a = arcMemory("maincpu"), *const b = arcMemory("sub"), *const c = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	bool const whole = m && a && a->size >= 0x10000 && b && b->size >= 0x10000 && c && c->size >= 0x10000 && proms && proms->size >= 3 * HUES;
	if (!whole || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!portsLoad(problem, size)) {
		unload();
		return false;
	}
	bool const wide = m->look >= WIDE_FIELD;
	hw.sound = &sounds[m->sound], hw.rom[0] = a->data, hw.rom[1] = b->data, hw.soundRom = c->data;
	hw.psychos = !strcmp(m->name, "psychos");
	hw.left = m->look == LARGE_FIELD ? 300 : m->look == TWO_FIELDS ? 302 : 301;
	hw.left += !strcmp(m->name, "fitegolf2");
	canvas.width = wide ? MOST_WIDE : 288, canvas.height = wide ? 224 : MOST_HIGH;
	colorsMake(proms);
	busesMake();
	const struct ArcMemory* const recordings = arcMemory("ym2");
	for (size_t i = 0; i < Y8950_MEMORY; i++) {
		recorded[i] = recordings ? recordings->data[i % recordings->size] : 0;
	}
	arcOutput.width = canvas.width, arcOutput.height = wide ? 224 : 216, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = RATE;
	bool const plain = hw.sound->commands != BY_STATE;
	arcOutput.soundRate = plain ? (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS : (double) SOUND_HERTZ / YM3526_SAMPLE;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(plain ? &notes[0] : &fm[0]);
	arcStreamPart(plain ? &notes[1] : &fm[1]);
	if (hw.sound->wave) {
		arcStreamPart(&waves);
	}
	arcWatched[0] = (struct ArcWork) { board.ram + OBJECTS, LETTERS - OBJECTS, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + LETTERS, FIELD - LETTERS, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + FIELD, FRONT - FIELD, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + FRONT, SHARED - FRONT, 0 };
	arcWork = arcWatched[0];
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	clocksSet();
	drawn = 0;
	for (unsigned i = 0; i < 2; i++) {
		arcZ80Power(&board.cpus[i]);
		psgPower(&board.notes[i]);
		ym3526Power(&board.opl[i]);
		arcStreamSet(&notes[i], rate, rate, 0.35 / 2);
		arcStreamSet(&fm[i], rate, rate, hw.sound->gains[i]);
	}
	arcStreamSet(&waves, (double) WAVE_HERTZ / WAVE_CLOCKS, rate, 0.30);
	arcZ80Power(&board.sound);
	ym3812Power(&board.opl2);
	y8950Power(&board.y8950);
	soundAsk();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void soundFinish(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	bool const plain = hw.sound->commands != BY_STATE;
	int64_t const end = arcCycles(&board.soundClock, TICKS);
	soundTo(TICKS);
	unsigned n = ARC_SOUND_MAX;
	for (unsigned i = 0; i < 2; i++) {
		if (plain) {
			psgTo(&board.notes[i], &wiring, notesStep(end), &notes[i]);
			n = notes[i].count < n ? notes[i].count : n;
		} else if (hw.sound->chips[i]) {
			chipTo(i, end);
			n = fm[i].count < n ? fm[i].count : n;
		}
	}
	n--;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < 2; i++) {
		if (plain || hw.sound->chips[i]) {
			arcStreamMix(plain ? &notes[i] : &fm[i], sums, n);
		}
	}
	if (hw.sound->wave) {
		waveTo(2 * end);
		arcStreamMix(&waves, sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS);
	arcZ80Frame(&board.sound, passed);
	int64_t const steps = notesStep(passed);
	board.notesRest = (uint8_t) ((passed + board.notesRest) % NOTES_EVERY);
	for (unsigned i = 0; i < 2 && plain; i++) {
		psgFrame(&board.notes[i], steps);
	}
	board.waveAt -= hw.sound->wave ? 2 * passed : 0;
	for (unsigned i = 0; i < 2; i++) {
		switch (hw.sound->chips[i]) {
		case OPL: ym3526Frame(&board.opl[i], passed); break;
		case OPL_2: ym3812Frame(&board.opl2, passed); break;
		case OPL_SAMPLES: y8950Frame(&board.y8950, passed); break;
		default: break;
		}
	}
	board.beats -= hw.sound->beatHertz ? arcClockFrame(&board.beatClock, TICKS) : 0;
	soundAsk();
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	bool const wide = m->look >= WIDE_FIELD;
	clocksSet();
	board.cpus[0].irq |= !board.late, board.cpus[1].irq |= !board.late;
	board.late = 0;
	for (unsigned slice = 1; slice <= m->slices; slice++) {
		uint64_t const ticks = (uint64_t) slice * (TICKS / m->slices);
		int64_t const until = cyclesBefore(&board.clock, ticks, RATE);
		while (board.cpus[0].clock < until || board.cpus[1].clock < until) {  // (each stops where it has woken the other)
			for (running = 0; running < 2; running++) {
				arcZ80Run(&board.cpus[running], &buses[running], until);
			}
		}
		soundTo(ticks);
	}
	running = 0;
	drawTo((unsigned) canvas.height);
	drawn = 0;
	arcCanvasShow(&canvas, 0, wide ? 0 : TALL_TOP, hw.hues);
	soundFinish();
	int64_t const passed = arcClockFrame(&board.clock, TICKS);
	arcZ80Frame(&board.cpus[0], passed);
	arcZ80Frame(&board.cpus[1], passed);
}

static void mode(void) {
}

const struct ArcBoard snkz80Board = { "SNK's boards with three Z80s", load, unload, power, frame, mode };
