/* Copyright (c) David Graves, Bryan McPhail, Brad Oliver, Andrew Prime, Brian Troha, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_f2.cpp and slapshot.cpp (BSD-3-Clause). */

// Taito's F2 boards: a 68000, Taito's sound side (taitosound.c), and one or another of its picture chips (f2video.c). Every game has
// its chips at addresses of its own, so what is where is a list for each.

#include "f2.h"
#include "../rp5c01.h"
#include "cchip.h"
#include "f2video.h"
#include "../adc0808.h"
#include "../m48t35.h"
#include "taitosound.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, FRAMES_SECOND = 60, TICKS_FRAME = BASE_HERTZ / FRAMES_SECOND,  // a tick: a clock of the board's one crystal
	TICKS_SECOND_ASK = 1000,  // from the blank's interrupt to the other: 500 of the 68000's clocks
	LEVEL_BLANK = 5, LEVEL_LATER = 6,
	LEVEL_GUNS = 3, ADC_TICKS = ADC0808_CLOCKS * (BASE_HERTZ / 500000),
	RAM = 0x20000, AREAS = 24,
};
enum Kind {
	END, ROM, EXTRA, WORK, WORK_MORE, COLORS, SPRITES, EXTENSION, EXTENSION_RAM, BANKS, BANK_PAIRS,
	TILES, TILES_REGS, TILES2, TILES2_REGS, TILE_BANK, BIG, BIG_REGS, TURNING, TURNING_REGS, PRIORITY,
	PALETTE,                        // the TC0110PCR
	SOUND, LATCH,                   // Taito's chip to the sound side, or a copy's latch
	IO, IO_EITHER, IO_SWAPPED,      // the TC0220IOC; the TC0510NIO, which takes a byte on either half; and wired with each two registers swapped
	IO_BIG,                         // the TE7750
	COIN_LOCKS,                     // a latch for them, where there is no such chip
	IO_UPPER, IO_SERVICE,           // the TC0640FIO, on the upper half; and again with the service switch in
	CLOCK_RAM, GUNS,                // an MK48T08, and an ADC0809, on the upper half
	PORT, PADDLES, KEYS_DIPS, KEYS, KEYS_ROW, CLOCK,
	CHIP,                           // the C-Chip
};
enum Lane { BOTH, HIGH, LOW };          // the half of the bus a chip is on
enum Port { DSWA, DSWB, IN0, IN1, IN2, IN3, IN4, PADDLE1, PADDLE2, KEY0, KEY1, KEY2, KEY3, KEY4,
	COINS, BUTTONS, SYSTEM, JOY, SERVICE, GUN1X, GUN1Y, GUN2X, GUN2Y, PORTS };
struct Place {
	uint8_t kind, lane, port;
	uint32_t first, last;
};
struct Look {
	enum F2Mix mix;
	enum F2Delay delay;
	enum F2Codes codes;
	enum F2Colors format;
	int8_t edge, edgeTurned;
	int8_t x, y, turnedX, textX, textY;  // the tiles': of the TC0100SCN's text, only turned over
	int8_t turnedY;
	int8_t turningX, turningY, turningScale;
	bool oneBit;
	uint32_t hertz, later;               // the 68000's, and from the blank's interrupt to the other in ticks; 0 for what most have
};
struct Machine {
	const char* name;
	struct Look look;
	struct Place places[AREAS];
};

#define PLACES_FINALB(sound) { ROM, 0, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF }, { PALETTE, 0, 0, 0x200000, 0x200007 }, \
	{ IO, LOW, 0, 0x300000, 0x30000F }, { SOUND, sound, 0, 0x320000, 0x320003 }, { TILES, 0, 0, 0x800000, 0x80FFFF }, \
	{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }
#define PLACES_CAMELTRY { WORK, 0, 0, 0x100000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x201FFF }, { IO, LOW, 0, 0x300000, 0x30000F }, \
	{ SOUND, HIGH, 0, 0x320000, 0x320003 }, { TILES, 0, 0, 0x800000, 0x813FFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F }, \
	{ SPRITES, 0, 0, 0x900000, 0x90FFFF }, { TURNING, 0, 0, 0xA00000, 0xA01FFF }, { TURNING_REGS, 0, 0, 0xA02000, 0xA0200F }, \
	{ PRIORITY, LOW, 0, 0xD00000, 0xD0001F }
#define PLACES_GROWL { WORK, 0, 0, 0x100000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x201FFF }, { PORT, 0, DSWA, 0x300000, 0x300001 }, \
	{ PORT, 0, DSWB, 0x300002, 0x300003 }, { COIN_LOCKS, LOW, 0, 0x300004, 0x300005 }, { PORT, 0, IN0, 0x320000, 0x320001 }, { PORT, 0, IN1, 0x320002, 0x320003 }, \
	{ PORT, 0, IN2, 0x320004, 0x320005 }, { SOUND, HIGH, 0, 0x400000, 0x400003 }, { BANKS, 0, 0, 0x500000, 0x50000F }, \
	{ TILES, 0, 0, 0x800000, 0x80FFFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, \
	{ PRIORITY, LOW, 0, 0xB00000, 0xB0001F }
#define PLACES_FOOTCHMP(sound) { WORK, 0, 0, 0x100000, 0x10FFFF }, { SPRITES, 0, 0, 0x200000, 0x20FFFF }, { BANKS, 0, 0, 0x300000, 0x30000F }, \
	{ BIG, 0, 0, 0x400000, 0x40FFFF }, { BIG_REGS, 0, 0, 0x430000, 0x43002F }, { PRIORITY, LOW, 0, 0x500000, 0x50001F }, \
	{ COLORS, 0, 0, 0x600000, 0x601FFF }, { IO_BIG, LOW, 0, 0x700000, 0x70001F }, { SOUND, sound, 0, 0xA00000, 0xA00003 }
#define PLACES_QZQUEST { ROM, 0, 0, 0x000000, 0x17FFFF }, { IO_EITHER, 0, 0, 0x200000, 0x20000F }, { SOUND, LOW, 0, 0x300000, 0x300003 }, \
	{ COLORS, 0, 0, 0x400000, 0x401FFF }, { WORK, 0, 0, 0x500000, 0x50FFFF }, { SPRITES, 0, 0, 0x600000, 0x60FFFF }, \
	{ TILES, 0, 0, 0x700000, 0x70FFFF }, { TILES_REGS, 0, 0, 0x720000, 0x72000F }
#define PLACES_DRIFTOUT { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x300000, 0x30FFFF }, { TURNING, 0, 0, 0x400000, 0x401FFF }, \
	{ TURNING_REGS, 0, 0, 0x402000, 0x40200F }, { COLORS, 0, 0, 0x700000, 0x701FFF }, { TILES, 0, 0, 0x800000, 0x80FFFF }, \
	{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { PRIORITY, HIGH, 0, 0xA00000, 0xA0001F }, \
	{ IO_EITHER, 0, 0, 0xB00000, 0xB0000F }, { PORT, 0, PADDLE1, 0xB00018, 0xB00019 }, { PORT, 0, PADDLE2, 0xB0001A, 0xB0001B }

#define PLACES_SLAPSHOT(rom) { ROM, 0, 0, 0x000000, rom }, { WORK, 0, 0, 0x500000, 0x50FFFF }, { SPRITES, 0, 0, 0x600000, 0x60FFFF }, \
	{ EXTENSION_RAM, 0, 0, 0x700000, 0x701FFF }, { BIG, 0, 0, 0x800000, 0x80FFFF }, { BIG_REGS, 0, 0, 0x830000, 0x83002F }, \
	{ COLORS, 0, 0, 0x900000, 0x907FFF }, { CLOCK_RAM, HIGH, 0, 0xA00000, 0xA03FFF }, { PRIORITY, HIGH, 0, 0xB00000, 0xB0001F }, \
	{ IO_UPPER, 0, 0, 0xC00000, 0xC0000F }, { IO_SERVICE, HIGH, 0, 0xC00020, 0xC0002F }, { SOUND, HIGH, 0, 0xD00000, 0xD00003 }

#define LOOK_FINALB { F2_MIX_PLAIN, F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_BGR, .edge = 1, .edgeTurned = 1, .x = 1 }
#define LOOK_DONDOKOD { F2_MIX_TURNING, F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_444, .edge = 3, .edgeTurned = 3, .x = 3, .turningX = -16, .turningScale = 2 }
#define LOOK_QTORIMON { F2_MIX_PLAIN, F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_BGR, .oneBit = true }
#define LOOK_PRIORITY(delay, codes, format) { F2_MIX_PRIORITY, delay, codes, format, .edge = 3, .edgeTurned = 3, .x = 3 }
#define LOOK_FOOTCHMP(a, b) { F2_MIX_480, F2_DELAY_ALL, F2_CODES_BANKS, F2_COLORS_444, .edge = 3, .edgeTurned = 3, .x = (a) + 3, .y = b, .turnedX = -1, .textX = -1 }
#define LOOK_DEADCONX(a, b) { F2_MIX_480, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_4441, .edge = 3, .edgeTurned = 3, .x = (a) + 3, .y = b, .turnedX = -1, .textX = -1 }
#define LOOK_DRIFTOUT(clock) { F2_MIX_TURNING, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_555, .edge = 3, .edgeTurned = 3, .x = 3, .turningX = -16, .turningY = 16, .turningScale = 1, .hertz = clock }

#define LOOK_SLAPSHOT { F2_MIX_480_FRONT, F2_DELAY_NONE, F2_CODES_UPPER, F2_COLORS_888, .edge = 3, .edgeTurned = 4, .x = 30 + 3, .y = 9, .textX = -1, .textY = -1, .turnedY = 2, \
	.hertz = 16000000, .later = 199500 * 3 / 2 }  // (199,500 of the 68000's clocks)

static const struct Machine machines[] = {
	{ "finalb", LOOK_FINALB, { PLACES_FINALB(LOW) } },
	{ "dondokod", LOOK_DONDOKOD, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x201FFF },
		{ IO, LOW, 0, 0x300000, 0x30000F }, { SOUND, HIGH, 0, 0x320000, 0x320003 }, { TILES, 0, 0, 0x800000, 0x80FFFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F },
		{ SPRITES, 0, 0, 0x900000, 0x90FFFF }, { TURNING, 0, 0, 0xA00000, 0xA01FFF }, { TURNING_REGS, 0, 0, 0xA02000, 0xA0200F },
		{ PRIORITY, LOW, 0, 0xB00000, 0xB0001F } } },
	{ "megab", LOOK_PRIORITY(F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_444), { { ROM, 0, 0, 0x000000, 0x07FFFF }, { SOUND, HIGH, 0, 0x100000, 0x100003 },
		{ IO, LOW, 0, 0x120000, 0x12000F }, { CHIP, LOW, 0, 0x180000, 0x180FFF }, { WORK, 0, 0, 0x200000, 0x20FFFF }, { COLORS, 0, 0, 0x300000, 0x301FFF },
		{ PRIORITY, LOW, 0, 0x400000, 0x40001F }, { TILES, 0, 0, 0x600000, 0x60FFFF }, { WORK_MORE, 0, 0, 0x610000, 0x61FFFF }, { TILES_REGS, 0, 0, 0x620000, 0x62000F },
		{ SPRITES, 0, 0, 0x800000, 0x80FFFF } } },
	{ "thundfox", { F2_MIX_TWO, F2_DELAY_PLACES_NOT_SIZES, F2_CODES_BANKS, F2_COLORS_444, .edge = 3, .edgeTurned = -3, .x = 3, .turnedX = 5, .textX = 4, .textY = 1 },
		{ { ROM, 0, 0, 0x000000, 0x07FFFF }, { COLORS, 0, 0, 0x100000, 0x101FFF }, { IO, LOW, 0, 0x200000, 0x20000F }, { SOUND, HIGH, 0, 0x220000, 0x220003 },
		{ WORK, 0, 0, 0x300000, 0x30FFFF }, { TILES, 0, 0, 0x400000, 0x40FFFF }, { TILES_REGS, 0, 0, 0x420000, 0x42000F }, { TILES2, 0, 0, 0x500000, 0x50FFFF },
		{ TILES2_REGS, 0, 0, 0x520000, 0x52000F }, { SPRITES, 0, 0, 0x600000, 0x60FFFF }, { PRIORITY, HIGH, 0, 0x800000, 0x80001F } } },
	{ "cameltry", LOOK_DONDOKOD, { { ROM, 0, 0, 0x000000, 0x03FFFF }, PLACES_CAMELTRY, { PADDLES, 0, 0, 0x300018, 0x30001F } } },
	{ "cameltrya", LOOK_DONDOKOD, { { ROM, 0, 0, 0x000000, 0x03FFFF }, PLACES_CAMELTRY, { PADDLES, 0, 0, 0x300018, 0x30001F } } },
	{ "driftoutct", LOOK_DONDOKOD, { { ROM, 0, 0, 0x000000, 0x07FFFF }, PLACES_CAMELTRY, { PORT, 0, PADDLE1, 0x300018, 0x300019 }, { PORT, 0, PADDLE2, 0x30001A, 0x30001B } } },
	{ "qtorimon", LOOK_QTORIMON, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF }, { PALETTE, 0, 0, 0x200000, 0x200007 },
		{ IO, LOW, 0, 0x500000, 0x50000F }, { SOUND, HIGH, 0, 0x600000, 0x600003 }, { TILES, 0, 0, 0x800000, 0x80FFFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F },
		{ SPRITES, 0, 0, 0x900000, 0x90FFFF } } },
	{ "liquidk", LOOK_PRIORITY(F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_444), { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF },
		{ COLORS, 0, 0, 0x200000, 0x201FFF }, { IO, LOW, 0, 0x300000, 0x30000F }, { SOUND, LOW, 0, 0x320000, 0x320003 }, { TILES, 0, 0, 0x800000, 0x80FFFF },
		{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { PRIORITY, LOW, 0, 0xB00000, 0xB0001F } } },
	{ "quizhq", LOOK_QTORIMON, { { ROM, 0, 0, 0x000000, 0x0BFFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF }, { PALETTE, 0, 0, 0x200000, 0x200007 },
		{ PORT, 0, DSWB, 0x500000, 0x500001 }, { PORT, 0, IN0, 0x500002, 0x500003 }, { COIN_LOCKS, LOW, 0, 0x500004, 0x500005 }, { PORT, 0, DSWA, 0x580000, 0x580001 }, { PORT, 0, IN1, 0x580002, 0x580003 },
		{ PORT, 0, IN2, 0x580004, 0x580005 }, { SOUND, LOW, 0, 0x600000, 0x600003 }, { TILES, 0, 0, 0x800000, 0x80FFFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F },
		{ SPRITES, 0, 0, 0x900000, 0x90FFFF } } },
	{ "ssi", { F2_MIX_SPRITES, F2_DELAY_PLACES_NOT_SIZES, F2_CODES_BANKS, F2_COLORS_444, .edge = 3, .edgeTurned = 3, .x = 3 },
		{ { ROM, 0, 0, 0x000000, 0x07FFFF }, { IO_EITHER, 0, 0, 0x100000, 0x10000F }, { WORK, 0, 0, 0x200000, 0x20FFFF }, { COLORS, 0, 0, 0x300000, 0x301FFF },
		{ SOUND, HIGH, 0, 0x400000, 0x400003 }, { TILES, 0, 0, 0x600000, 0x60FFFF }, { TILES_REGS, 0, 0, 0x620000, 0x62000F }, { SPRITES, 0, 0, 0x800000, 0x80FFFF } } },
	{ "gunfront", LOOK_PRIORITY(F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_444), { { ROM, 0, 0, 0x000000, 0x0BFFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF },
		{ COLORS, 0, 0, 0x200000, 0x201FFF }, { IO_SWAPPED, 0, 0, 0x300000, 0x30000F }, { SOUND, HIGH, 0, 0x320000, 0x320003 }, { TILES, 0, 0, 0x800000, 0x80FFFF },
		{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { PRIORITY, LOW, 0, 0xB00000, 0xB0001F } } },
	{ "growl", LOOK_PRIORITY(F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_4441), { { ROM, 0, 0, 0x000000, 0x0FFFFF }, PLACES_GROWL,
		{ PORT, 0, IN3, 0x508000, 0x50800F }, { PORT, 0, IN4, 0x50C000, 0x50C00F } } },
	{ "mjnquest", { F2_MIX_PLAIN, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_BGR, .x = 0 }, { { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x110000, 0x12FFFF },
		{ PALETTE, 0, 0, 0x200000, 0x200007 }, { KEYS_DIPS, 0, 0, 0x300000, 0x30000F }, { KEYS, 0, 0, 0x310000, 0x310001 }, { KEYS_ROW, 0, 0, 0x320000, 0x320001 },
		{ SOUND, HIGH, 0, 0x360000, 0x360003 }, { TILE_BANK, LOW, 0, 0x380000, 0x380001 }, { TILES, 0, 0, 0x400000, 0x40FFFF }, { TILES_REGS, 0, 0, 0x420000, 0x42000F },
		{ SPRITES, 0, 0, 0x500000, 0x50FFFF } } },
	{ "footchmp", LOOK_FOOTCHMP(0x1D, 8), { { ROM, 0, 0, 0x000000, 0x07FFFF }, PLACES_FOOTCHMP(LOW) } },
	{ "hthero", LOOK_FOOTCHMP(0x33, -4), { { ROM, 0, 0, 0x000000, 0x07FFFF }, PLACES_FOOTCHMP(LOW) } },
	{ "koshien", { F2_MIX_PRIORITY, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_4441, .edge = 1, .edgeTurned = -1, .x = 1, .turnedX = 2 },
		{ { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x201FFF }, { IO_EITHER, 0, 0, 0x300000, 0x30000F },
		{ SOUND, HIGH, 0, 0x320000, 0x320003 }, { TILES, 0, 0, 0x800000, 0x80FFFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF },
		{ BANK_PAIRS, 0, 0, 0xA20000, 0xA20001 }, { PRIORITY, HIGH, 0, 0xB00000, 0xB0001F } } },
	{ "yuyugogo", { F2_MIX_BEHIND, F2_DELAY_NONE, F2_CODES_SIX_BITS, F2_COLORS_444, .edge = 3, .edgeTurned = 3, .x = 3, .oneBit = true },
		{ { ROM, 0, 0, 0x000000, 0x03FFFF }, { IO_EITHER, 0, 0, 0x200000, 0x20000F }, { SOUND, HIGH, 0, 0x400000, 0x400003 }, { TILES, 0, 0, 0x800000, 0x80FFFF },
		{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { COLORS, 0, 0, 0xA00000, 0xA01FFF }, { WORK, 0, 0, 0xB00000, 0xB10FFF },
		{ EXTENSION, 0, 0, 0xC00000, 0xC01FFF }, { EXTRA, 0, 0, 0xD00000, 0xDFFFFF } } },
	{ "ninjak", { F2_MIX_PRIORITY, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_444, .x = 1 }, { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF },
		{ COLORS, 0, 0, 0x200000, 0x201FFF }, { IO_BIG, HIGH, 0, 0x300000, 0x30001F }, { SOUND, HIGH, 0, 0x400000, 0x400003 }, { BANKS, 0, 0, 0x600000, 0x60000F },
		{ TILES, 0, 0, 0x800000, 0x80FFFF }, { TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { PRIORITY, LOW, 0, 0xB00000, 0xB0001F } } },
	{ "solfigtr", { F2_MIX_PRIORITY, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_444, .edge = 3, .edgeTurned = -3, .x = 3, .turnedX = 6, .textX = 6 },
		{ { ROM, 0, 0, 0x000000, 0x07FFFF }, PLACES_GROWL } },
	{ "qzquest", { F2_MIX_PLAIN, F2_DELAY_PLACES, F2_CODES_BANKS, F2_COLORS_555, .x = 0 }, { PLACES_QZQUEST } },
	{ "pulirula", { F2_MIX_TURNING, F2_DELAY_NONE, F2_CODES_UPPER, F2_COLORS_555, .edge = 3, .edgeTurned = 3, .x = 3, .turningX = -10, .turningY = 16, .turningScale = 1 },
		{ { ROM, 0, 0, 0x000000, 0x0BFFFF }, { SOUND, HIGH, 0, 0x200000, 0x200003 }, { WORK, 0, 0, 0x300000, 0x30FFFF }, { TURNING, 0, 0, 0x400000, 0x401FFF },
		{ TURNING_REGS, 0, 0, 0x402000, 0x40200F }, { EXTENSION, 0, 0, 0x600000, 0x603FFF }, { COLORS, 0, 0, 0x700000, 0x701FFF }, { TILES, 0, 0, 0x800000, 0x80FFFF },
		{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { PRIORITY, HIGH, 0, 0xA00000, 0xA0001F }, { IO_EITHER, 0, 0, 0xB00000, 0xB0000F } } },
	{ "metalb", { F2_MIX_480_BLEND, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_4441, .edge = 3, .edgeTurned = 3, .x = 0x32 + 3, .y = -4, .turnedX = -1, .textX = 1 },
		{ { ROM, 0, 0, 0x000000, 0x0BFFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF }, { SPRITES, 0, 0, 0x300000, 0x30FFFF }, { BIG, 0, 0, 0x500000, 0x50FFFF },
		{ BIG_REGS, 0, 0, 0x530000, 0x53002F }, { PRIORITY, LOW, 0, 0x600000, 0x60001F }, { COLORS, 0, 0, 0x700000, 0x703FFF }, { IO_SWAPPED, 0, 0, 0x800000, 0x80000F },
		{ SOUND, HIGH, 0, 0x900000, 0x900003 } } },
	{ "qzchikyu", { F2_MIX_PLAIN, F2_DELAY_TWO_WORDS, F2_CODES_BANKS, F2_COLORS_555, .edgeTurned = 4, .turnedX = -4, .textX = -11 }, { PLACES_QZQUEST } },
	{ "yesnoj", { F2_MIX_BEHIND, F2_DELAY_NONE, F2_CODES_BANKS, F2_COLORS_4441, .edge = 3, .edgeTurned = 3, .x = 3, .oneBit = true },
		{ { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x200000, 0x20FFFF }, { SPRITES, 0, 0, 0x400000, 0x40FFFF }, { TILES, 0, 0, 0x500000, 0x50FFFF },
		{ TILES_REGS, 0, 0, 0x520000, 0x52000F }, { COLORS, 0, 0, 0x600000, 0x601FFF }, { CLOCK, LOW, 0, 0x700000, 0x70001F }, { SOUND, HIGH, 0, 0x800000, 0x800003 },
		{ PORT, 0, IN0, 0xA00000, 0xA00001 }, { PORT, 0, IN1, 0xA00002, 0xA00003 }, { PORT, 0, IN2, 0xA00004, 0xA00005 }, { PORT, 0, DSWA, 0xB00000, 0xB00001 } } },
	{ "deadconx", LOOK_DEADCONX(0x1E, 8), { { ROM, 0, 0, 0x000000, 0x0FFFFF }, PLACES_FOOTCHMP(HIGH) } },
	{ "deadconxj", LOOK_DEADCONX(0x34, -5), { { ROM, 0, 0, 0x000000, 0x0FFFFF }, PLACES_FOOTCHMP(HIGH) } },
	{ "dinorex", LOOK_PRIORITY(F2_DELAY_NONE, F2_CODES_LOWER, F2_COLORS_4441), { { ROM, 0, 0, 0x000000, 0x2FFFFF }, { IO_EITHER, 0, 0, 0x300000, 0x30000F },
		{ EXTENSION, 0, 0, 0x400000, 0x400FFF }, { COLORS, 0, 0, 0x500000, 0x501FFF }, { WORK, 0, 0, 0x600000, 0x60FFFF }, { PRIORITY, LOW, 0, 0x700000, 0x70001F },
		{ SPRITES, 0, 0, 0x800000, 0x80FFFF }, { TILES, 0, 0, 0x900000, 0x90FFFF }, { TILES_REGS, 0, 0, 0x920000, 0x92000F }, { SOUND, HIGH, 0, 0xA00000, 0xA00003 } } },
	{ "qjinsei", LOOK_PRIORITY(F2_DELAY_NONE, F2_CODES_LOWER, F2_COLORS_4441), { { ROM, 0, 0, 0x000000, 0x1FFFFF }, { SOUND, HIGH, 0, 0x200000, 0x200003 },
		{ WORK, 0, 0, 0x300000, 0x30FFFF }, { EXTENSION, 0, 0, 0x600000, 0x603FFF }, { COLORS, 0, 0, 0x700000, 0x701FFF }, { TILES, 0, 0, 0x800000, 0x80FFFF },
		{ TILES_REGS, 0, 0, 0x820000, 0x82000F }, { SPRITES, 0, 0, 0x900000, 0x90FFFF }, { PRIORITY, LOW, 0, 0xA00000, 0xA0001F }, { IO_EITHER, 0, 0, 0xB00000, 0xB0000F } } },
	{ "qcrayon", LOOK_PRIORITY(F2_DELAY_NONE, F2_CODES_LOWER, F2_COLORS_4441), { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x100000, 0x10FFFF },
		{ EXTRA, 0, 0, 0x300000, 0x3FFFFF }, { SOUND, HIGH, 0, 0x500000, 0x500003 }, { EXTENSION, 0, 0, 0x600000, 0x603FFF }, { COLORS, 0, 0, 0x700000, 0x701FFF },
		{ SPRITES, 0, 0, 0x800000, 0x80FFFF }, { TILES, 0, 0, 0x900000, 0x90FFFF }, { TILES_REGS, 0, 0, 0x920000, 0x92000F }, { IO_EITHER, 0, 0, 0xA00000, 0xA0000F },
		{ PRIORITY, LOW, 0, 0xB00000, 0xB0001F } } },
	{ "qcrayon2", LOOK_PRIORITY(F2_DELAY_NONE, F2_CODES_LOWER, F2_COLORS_4441), { { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x200000, 0x20FFFF },
		{ COLORS, 0, 0, 0x300000, 0x301FFF }, { SPRITES, 0, 0, 0x400000, 0x40FFFF }, { TILES, 0, 0, 0x500000, 0x50FFFF }, { TILES_REGS, 0, 0, 0x520000, 0x52000F },
		{ EXTRA, 0, 0, 0x600000, 0x67FFFF }, { IO_EITHER, 0, 0, 0x700000, 0x70000F }, { PRIORITY, LOW, 0, 0x900000, 0x90001F }, { SOUND, HIGH, 0, 0xA00000, 0xA00003 },
		{ EXTENSION, 0, 0, 0xB00000, 0xB017FF } } },
	{ "driftout", LOOK_DRIFTOUT(12000000), { PLACES_DRIFTOUT, { SOUND, HIGH, 0, 0x200000, 0x200003 } } },
	{ "driveout", LOOK_DRIFTOUT(14000000), { PLACES_DRIFTOUT, { LATCH, HIGH, 0, 0x200000, 0x200003 } } },
	{ "slapshot", LOOK_SLAPSHOT, { PLACES_SLAPSHOT(0x0FFFFF) } },
	{ "opwolf3", LOOK_SLAPSHOT, { PLACES_SLAPSHOT(0x1FFFFF), { GUNS, HIGH, 0, 0xE00000, 0xE0000F } } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct F2Video video;
	uint16_t ram[RAM / 2];
	struct Rp5c01 calendar;
	uint16_t paddleLast[2];
	uint16_t colorAt;          // the TC0110PCR's
	uint8_t asks;              // for level 5 (1), and for level 6 (2)
	struct Adc0808 guns;
	uint8_t late;              // power came on at this frame's start, and its blank goes unnoticed
	uint8_t keysRow;
	uint8_t coins;             // what the I/O chip was last told of the coin slots
	uint8_t latch[9], inward[9];  // the TE7750's
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct F2Rom rom;
	bool chip, clockRam;
} hw;
static struct Arc68kBus bus;
static struct M48t35 clockChip;
static uint8_t clockRam[MK48T08_SIZE];

// --- The 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint8_t ioRead(unsigned n) {
	static const uint8_t wires[8] = { DSWA, DSWB, IN0, IN1, PORTS, PORTS, PORTS, IN2 };
	return n == 4 ? board.coins : wires[n] == PORTS ? 0xFF : (uint8_t) *hw.port[wires[n]];
}

static uint8_t upperIoRead(unsigned n) {
	static const uint8_t wires[8] = { PORTS, COINS, BUTTONS, SYSTEM, PORTS, PORTS, PORTS, JOY };
	return n == 4 ? board.coins : wires[n] == PORTS ? 0 : (uint8_t) *hw.port[wires[n]];
}

static uint8_t bigIoRead(unsigned n) {
	static const uint8_t wires[2][9] = {
		{ DSWA, DSWB, IN2, PORTS, PORTS, IN0, IN1, IN3, IN4 },
		{ DSWA, DSWB, IN0, IN1, IN3, IN4, IN2, PORTS, PORTS },
	};
	if (n >= 9) {
		return 0xFF;
	}
	unsigned const port = wires[!strcmp(hw.machine->name, "ninjak")][n];
	uint8_t const in = port == PORTS ? 0xFF : (uint8_t) *hw.port[port];
	return (uint8_t) ((board.latch[n] & ~board.inward[n]) | (in & board.inward[n]));
}

static void coinsWrite(uint8_t data) {
	board.coins = data;
	arcCoinLocks(3, ~data);  // (and two coin counters)
}

static void bigIoWrite(unsigned n, uint8_t data) {
	unsigned const coins = strcmp(hw.machine->name, "ninjak") ? 3 : 7;
	if (n < 9) {
		board.latch[n] = data;
	} else if (n == 9) {
		board.inward[7] = data;
	} else if (n < 12) {
		uint8_t* const inward = board.inward + (n - 10) * 3;
		inward[0] = data & 0x10 ? 0xFF : 0;
		inward[1] = (uint8_t) ((data & 8 ? 0xF0 : 0) | (data & 1 ? 0x0F : 0));
		inward[2] = data & 2 ? 0xFF : 0;
	}
	arcCoinLocks(15, ~(unsigned) (board.latch[coins] | board.inward[coins]));
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks & 2 ? LEVEL_LATER : board.asks & 1 ? LEVEL_BLANK : board.guns.asks ? LEVEL_GUNS : 0);
}

static const struct Place* placeAt(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

static uint16_t onLane(const struct Place* p, uint8_t data) {
	return p->lane == HIGH ? (uint16_t) (data << 8) : data;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return 0;
	}
	unsigned const n = (address - p->first) >> 1;
	bool const heard = p->lane == BOTH || (mask & (p->lane == HIGH ? 0xFF00 : 0xFF));
	switch (p->kind) {
	case TILES_REGS:
		return board.video.tiles[0].control[n];
	case TILES2_REGS:
		return board.video.tiles[1].control[n];
	case BIG_REGS:
		return board.video.big.control[n];
	case PALETTE:
		return n == 1 ? board.video.color[board.colorAt] : 0xFF;
	case SOUND:
		if (n == 1 && heard) {
			taitoSoundTo(nowTicks());
			return onLane(p, taitoSoundRead());
		}
		return 0;
	case IO:
		return heard ? onLane(p, ioRead(n)) : 0;
	case IO_EITHER:
		return ioRead(n);
	case IO_SWAPPED:
		return ioRead(n ^ 1);
	case IO_BIG:
		return heard ? onLane(p, bigIoRead(n)) : 0;
	case IO_UPPER:
		return (uint16_t) (upperIoRead(n) << 8);
	case IO_SERVICE:
		return (uint16_t) ((n == 3 ? (*hw.port[SYSTEM] & 0xEF) | (*hw.port[SERVICE] & 0x10) : upperIoRead(n)) << 8);
	case CLOCK_RAM:
		return heard ? onLane(p, m48t35Read(&clockChip, clockRam, MK48T08_SIZE, (uint16_t) n)) : 0;
	case GUNS: {
		if (!heard) {
			return 0;
		}
		uint8_t const level = adc0808Read(&board.guns);
		interrupts();
		return onLane(p, level);
	}
	case PORT:
		return (uint16_t) *hw.port[p->port];
	case PADDLES: {
		if (n & 1) {
			return 0;
		}
		uint16_t const at = (uint16_t) *hw.port[PADDLE1 + (n >> 1)], moved = (uint16_t) (at - board.paddleLast[n >> 1]);
		board.paddleLast[n >> 1] = at;
		return moved;
	}
	case KEYS_DIPS:
		return n < 2 ? (uint16_t) (*hw.port[IN0 + n] << 8 | (*hw.port[DSWA + n] & 0xFF)) : 0xFF;
	case KEYS: {
		unsigned keys = 0x3F;
		for (unsigned i = 0; i < 5; i++) {
			keys &= board.keysRow >> i & 1 ? *hw.port[KEY0 + i] : 0x3F;
		}
		return (uint16_t) (0xFFC0 | keys);
	}
	case CLOCK:
		return heard ? onLane(p, rp5c01Read(&board.calendar, n)) : 0;
	case CHIP:
		if (!heard) {
			return 0;
		}
		cchipTo(nowTicks());
		return onLane(p, cchipRead(n));
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p || !(mask & (p->lane == HIGH ? 0xFF00 : p->lane == LOW ? 0xFF : 0xFFFF))) {
		return;
	}
	unsigned const n = (address - p->first) >> 1;
	uint8_t const byte = (uint8_t) (p->lane == HIGH ? data >> 8 : data);
	switch (p->kind) {
	case TILES_REGS:
		tc0100Write(&board.video.tiles[0], n, data, mask);
		break;
	case TILES2_REGS:
		tc0100Write(&board.video.tiles[1], n, data, mask);
		break;
	case TILE_BANK:
		board.video.tiles[0].bank = byte & 1;
		break;
	case BIG_REGS:
		tc0480Write(&board.video.big, n, data, mask);
		break;
	case TURNING_REGS:
		board.video.turningControl[n] = (uint16_t) ((board.video.turningControl[n] & ~mask) | (data & mask));
		break;
	case PRIORITY:
		board.video.priority[n] = byte;
		break;
	case PALETTE:
		if (n == 0) {
			board.colorAt = data >> 1 & 0xFFF;
		} else if (n == 1) {
			board.video.color[board.colorAt] = data;
		}
		break;
	case EXTENSION:
		if (n < sizeof(board.video.extension) / 2) {
			board.video.extension[n] = (uint16_t) ((board.video.extension[n] & ~mask) | (data & mask));
		}
		break;
	case BANKS:
		f2BankWrite(&board.video, n, data);
		break;
	case BANK_PAIRS:
		f2BankPairsWrite(&board.video, data);
		break;
	case SOUND:
		taitoSoundTo(nowTicks());
		if (n == 0) {
			taitoSoundPort(byte);
		} else {
			taitoSoundWrite(byte);
		}
		break;
	case LATCH:
		taitoSoundTo(nowTicks());
		taitoSoundHalf(n, byte);
		break;
	case IO:
		if (n == 4) {
			coinsWrite(byte);
		}
		break;
	case COIN_LOCKS:
		coinsWrite(byte);
		break;
	case IO_EITHER: case IO_SWAPPED:
		if ((p->kind == IO_SWAPPED ? n ^ 1 : n) == 4) {
			coinsWrite((uint8_t) (mask & 0xFF ? data : data >> 8));
		}
		break;
	case IO_BIG:
		bigIoWrite(n, byte);
		break;
	case IO_UPPER:
		if (n == 4) {
			coinsWrite((uint8_t) (mask & 0xFF00 ? data >> 8 : data));
		}
		break;
	case CLOCK_RAM:
		m48t35Write(&clockChip, clockRam, MK48T08_SIZE, (uint16_t) n, byte);
		break;
	case GUNS:
		adc0808Start(&board.guns, n, (int64_t) nowTicks(), ADC_TICKS);
		arc68kStop();  // (for its end to be waited for)
		break;
	case KEYS_ROW:
		board.keysRow = data >> 6 & 0x1F;
		break;
	case CLOCK:
		rp5c01Write(&board.calendar, n, byte);
		break;
	case CHIP:
		cchipTo(nowTicks());
		cchipWrite(n, byte);
		break;
	default:
		break;
	}
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(level == LEVEL_LATER ? 2 : level == LEVEL_BLANK ? 1 : 0);
	interrupts();
}

static void mapAll(void) {
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const extra = arcMemory("extra");
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		uint32_t const size = p->last - p->first + 1;
		void* memory = NULL;
		switch (p->kind) {
		case ROM: case EXTRA: {
			const struct ArcMemory* const from = p->kind == ROM ? program : extra;
			uint32_t const there = !from ? 0 : from->size < size ? from->size : size;
			if (there) {
				arc68kMap(&bus, p->first, p->first + there - 1, from->data, NULL);
			}
			continue;
		}
		case WORK:
			memory = board.ram;
			break;
		case WORK_MORE:
			memory = board.ram + 0x10000 / 2;
			break;
		case COLORS:
			memory = board.video.color;
			break;
		case SPRITES:
			memory = board.video.sprite;
			break;
		case EXTENSION_RAM:
			memory = board.video.extension;
			break;
		case TILES:
			memory = board.video.tiles[0].ram;
			break;
		case TILES2:
			memory = board.video.tiles[1].ram;
			break;
		case BIG:
			memory = board.video.big.ram;
			break;
		case TURNING:
			memory = board.video.turning;
			break;
		default:
			continue;
		}
		arc68kMap(&bus, p->first, p->last, memory, memory);
	}
}

// --- The board ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	f2VideoLoaded(&board.video);
	board.video.tiles[0].banked = !strcmp(hw.machine->name, "mjnquest");
	rp5c01Loaded(&board.calendar);
	taitoSoundLoaded();
	if (hw.chip) {
		cchipLoaded();
	}
	board.colorAt &= 0xFFF;
	board.asks &= 3, board.late &= 1;
	board.guns.done = board.guns.done < 0 || board.guns.done > TICKS_FRAME + ADC_TICKS ? 0 : board.guns.done;
	interrupts();
}

static bool pictures(const struct Look* look, char* problem, size_t size) {
	struct F2Rom* const rom = &hw.rom;
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const high = arcMemory("sprites_hi");
	struct ArcMemory* const small = arcMemory("tc0100scn_1");
	struct ArcMemory* const second = arcMemory("tc0100scn_2");
	struct ArcMemory* const big = arcMemory("tc0480scp");
	struct ArcMemory* const turning = arcMemory(look->turningScale == 2 ? "tc0280grd" : "tc0430grw");
	bool const wide = look->mix == F2_MIX_480 || look->mix == F2_MIX_480_BLEND || look->mix == F2_MIX_480_FRONT;
	if (!sprites || (look->mix == F2_MIX_TURNING && !turning) || (look->mix == F2_MIX_TWO && !second) || (wide && !big)) {
		snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
		return false;
	}
	rom->mix = look->mix, rom->delay = look->delay, rom->codes = look->codes, rom->format = look->format;
	rom->marksInY = look->delay == F2_DELAY_ALL;
	rom->edge = look->edge, rom->edgeTurned = look->edgeTurned;
	rom->sprites = sprites->data, rom->spriteCount = (uint32_t) sprites->size / 128;
	rom->spritesHigh = high ? high->data : NULL;
	const struct ArcMemory* const each[2] = { small, second };
	for (unsigned i = 0; i < 2; i++) {
		struct Tc0100Rom* const t = &rom->tiles[i];
		if (each[i]) {
			tc0100RomSet(t, each[i]->data, (uint32_t) each[i]->size, look->oneBit);
		}
		t->second = i == 1, t->x = look->x, t->y = 0;
		t->turnedX = look->turnedX, t->turnedTextX = look->textX, t->turnedTextY = look->textY;
	}
	if (wide) {
		tc0480RomSet(&rom->big, big->data, (uint32_t) big->size);
		rom->big.colors = look->mix == F2_MIX_480 ? 0 : 4096;
		rom->big.x = look->x, rom->big.y = look->y;
		rom->big.textX = look->textX, rom->big.textY = look->textY, rom->big.turnedX = look->turnedX, rom->big.turnedY = look->turnedY;
	}
	if (look->mix == F2_MIX_TURNING) {
		rom->turning = turning->data, rom->turningCount = (uint32_t) turning->size / 32;
		rom->turningX = look->turningX, rom->turningY = look->turningY, rom->turningScale = look->turningScale;
	}
	return true;
}

static bool sounds(char* problem, size_t size) {
	struct ArcMemory* const program = arcMemory("audiocpu");
	struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	struct ArcMemory* const oki = arcMemory("oki");
	struct TaitoSoundRom rom = {
		.kind = TAITO_2610, .banks = 8, .z80Hertz = 4000000, .fmHertz = 8000000, .fmGain = 1.0, .psgGain = 0.75 * 2 / 3,  // (a PSG channel's most is half the whole here, and a third on MAME)
	};
	if (!strcmp(hw.machine->name, "cameltrya")) {
		rom.kind = TAITO_2203, rom.banks = 0, rom.z80Hertz = 6000000, rom.fmHertz = 3000000, rom.okiHertz = 1056000, rom.okiFast = true;
		rom.fmGain = 0.60, rom.psgGain = 0.20 * 2 / 3, rom.okiGain = 0.10;
	} else if (!strcmp(hw.machine->name, "driveout")) {
		rom.kind = TAITO_OKI, rom.banks = 0, rom.fmHertz = 0, rom.okiHertz = 1000000, rom.okiGain = 1.0;
	}
	rom.six = hw.clockRam;  // (the two later boards')
	if (!program || program->size < 0x8000 || (rom.kind == TAITO_2610 ? !a : !oki || (rom.kind == TAITO_OKI && oki->size < 0xA0000))) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	rom.program = program->data, rom.programSize = (uint32_t) program->size;
	if (a) {
		const struct ArcMemory* const other = b ? b : a;
		rom.samples = (struct Ym2610Rom) { .a = a->data, .b = other->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) other->size };
	}
	if (oki && rom.kind != TAITO_2610) {
		rom.oki = oki->data, rom.okiSize = (uint32_t) oki->size;
	}
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const extra = arcMemory("extra");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "IN0", "IN1", "IN2", "IN3", "IN4", "PADDLE1", "PADDLE2", "KEY0", "KEY1", "KEY2", "KEY3", "KEY4",
		"COINS", "BUTTONS", "SYSTEM", "JOY", "SERVICE", "GUN1X", "GUN1Y", "GUN2X", "GUN2Y" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		hw.chip |= p->kind == CHIP;
		hw.clockRam |= p->kind == CLOCK_RAM;
	}
	if (!pictures(&hw.machine->look, problem, size) || !sounds(problem, size)) {
		return false;
	}
	if (hw.clockRam) {
		memset(clockRam, 0xFF, sizeof(clockRam));
		arcKept = (struct ArcKept) { clockRam, sizeof(clockRam) };
		arcStatePart(&clockChip, sizeof(clockChip), NULL);
	}
	if (hw.chip && !cchipLoad(12000000, BASE_HERTZ, NULL, problem, size)) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	if (extra) {
		arcWordsToHost(extra->data, extra->size);
	}
	if (!strcmp(set->init, "mjnquest")) {  // (its sprites' dots are the other way round, four by four)
		struct ArcMemory* const sprites = arcMemory("sprites");
		for (size_t i = 0; i + 1 < sprites->size; i += 2) {
			uint8_t const a = sprites->data[i], b = sprites->data[i + 1];
			sprites->data[i] = (uint8_t) (b >> 4 | b << 4), sprites->data[i + 1] = (uint8_t) (a >> 4 | a << 4);
		}
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	mapAll();

	arcOutput.width = F2_WIDTH, arcOutput.height = F2_HEIGHT;
	arcOutput.frameRate = FRAMES_SECOND;
	arcOutput.aspect = 4.0 / 3.0;
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {  // (watched: as much of each as every game has)
		if (p->kind == WORK) {
			arcWork = (struct ArcWork) { (uint8_t*) board.ram, p->last - p->first + 1, p->first };
			arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x10000, p->first };
		} else if (p->kind == TILES || p->kind == BIG) {
			arcWatched[1] = (struct ArcWork) { p->kind == TILES ? (uint8_t*) board.video.tiles[0].ram : (uint8_t*) board.video.big.ram, 0x10000, p->first };
		} else if (p->kind == COLORS || p->kind == PALETTE) {
			arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.color, 0x2000, p->first };
		} else if (p->kind == SPRITES) {
			arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.sprite, 0x10000, p->first };
		}
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	cchipUnload();
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	uint64_t const hertz = hw.machine->look.hertz ? hw.machine->look.hertz : 12000000;
	board.clock.hertz = hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	f2VideoPower(&board.video);
	board.video.tiles[0].banked = !strcmp(hw.machine->name, "mjnquest");
	memset(board.inward, 0xFF, sizeof(board.inward));
	rp5c01Power(&board.calendar, arcTime());
	m48t35Set(&clockChip, arcTime());
	hw.rom.older = arcMameLike && hw.clockRam;
	taitoSoundPower();
	if (hw.chip) {
		cchipPower();
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static void mainTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.clock, ticks);
	do {
		uint64_t const next = board.guns.busy && board.guns.done < (int64_t) ticks ? (uint64_t) board.guns.done : ticks;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, next));
		if (board.guns.busy && board.cpu.clock >= arcCycles(&board.clock, (uint64_t) board.guns.done)) {
			adc0808Done(&board.guns, board.guns.input < 4 ? (uint8_t) *hw.port[GUN1X + board.guns.input] : 0);
			interrupts();
		}
	} while (board.cpu.clock < until);
}

static void frame(void) {
	uint32_t const later = hw.machine->look.later ? hw.machine->look.later : TICKS_SECOND_ASK;
	clockSet();
	if (!board.late) {
		f2Blank(&board.video, &hw.rom);
		board.asks |= 1;
		interrupts();
		if (hw.chip) {
			cchipInterrupt();
		}
		mainTo(later);
		board.asks |= 2;
		interrupts();
	}
	board.late = 0;
	mainTo(TICKS_FRAME);
	board.guns.done -= board.guns.busy ? TICKS_FRAME : board.guns.done;
	f2Draw(&board.video, &hw.rom, arcPicture);
	rp5c01Run(&board.calendar, 1, FRAMES_SECOND);
	m48t35Run(&clockChip, 1, FRAMES_SECOND);

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	if (hw.chip) {
		cchipFrame(TICKS_FRAME);
	}
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard f2Board = { "Taito F2", load, unload, power, frame, mode };
