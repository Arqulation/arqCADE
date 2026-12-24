/* Copyright (c) David Graves, Jarek Burczynski, Brian Troha
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_z.cpp, taito/taito_z_v.cpp, taito/othunder.cpp, taito/othunder_v.cpp, taito/topspeed.cpp and
 * taito/wgp.cpp (BSD-3-Clause). */

// Taito's Z boards: two 68000s that share a RAM, a road (tc0150rod.c), backgrounds (the TC0100SCN's or the TC0480SCP's) and sprites
// of many sizes, each put together from small pieces that a ROM lists. Every game has them at addresses of its own. One board of
// 1988 has the same sprites with one 68000, and no road. The first board, of 1987, draws its road with two PC080SNs instead, and
// has the sprites' lists in a RAM. And one of 1989 is as these are but for its road and its sprites, which are piv.c's.

#include "z.h"
#include "../adc0808.h"
#include "../eeprom.h"
#include "taitosound.h"
#include "pc080sn.h"
#include "piv.h"
#include "tc0100scn.h"
#include "tc0150rod.h"
#include "tc0480scp.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 26686000, DOT_TICKS = 4, LINE_TICKS = 424 * DOT_TICKS, LINES_ALL = 262, TICKS_FRAME = LINES_ALL * LINE_TICKS,
	ADC_HERTZ = 500000,          // (MAME's authors' guess)
	SECOND_ASK = 199500,         // the 68000's clocks from the blank to the other interrupt of the boards that have one
	START = 512, START_TURN = 16,  // clocks in which the two keep close after the second is let go: it starts with writes to RAM that the first tests
	RAM = 0x10000, SMALL_RAM = 0x4000, COLORS_ALL = 0x2000, CHIP_COLORS = 0x1000, WIDTH = TC0150_WIDTH, LINES = 256, AREAS = 20, SIDES = 2,
	SPRITE_WORDS = 0x4000 / 2,
};
enum Kind {
	END, ROM, WORK, WORK_LATER, SHARED, LINK,  // (WORK_LATER: from 0xC000 in it on; LINK: where another cabinet's would be)
	COLORS, PALETTE,             // a RAM, or the TC0110PCR's
	TILES, TILES_REGS, BIG, BIG_REGS, ROAD, SPRITES, SPRITES_HALF,
	SOUND, FM, LEVELS,           // Taito's chip to the Z80; or the YM2610 itself, and what sets how loud its sides are
	IO, IO_SWAPPED, IO_EITHER, IO_PAIR,  // the TC0220IOC; the TC0510NIO with each two registers swapped, or on both halves; the TC0040IOC
	WHEEL, WHEEL_SWAPPED, ADC,
	CONTROL, CONTROL_FIRST,      // holds the second 68000; and the first boards' register, with the road's colors
	MOTOR, ONES,
	BACKS, BACKS_DOWN, BACKS_ACROSS, BACKS_LOOK,  // the first PC080SN's; and the second's, in the same order
	BACKS2, BACKS2_DOWN, BACKS2_ACROSS, BACKS2_LOOK,
	LINES_LOOK, LISTS,           // what color each line of the road is; and the sprites' lists
	ANSWER,                      // takes an interrupt back: the blank's, and the converter's
	PIV, PIV_OBJECTS_ALL, PIV_REGS, PIV_TURN,  // piv.c's RAMs, registers and what turns its picture
	LAN,                         // what the link to the other cabinets says of itself
};
enum Lane { BOTH, HIGH, LOW };   // the half of the bus a chip is on
struct Place {
	uint8_t kind, lane;
	uint32_t first, last;
};
enum Port { DSWA, DSWB, IN0, IN1, IN2, GAS, BRAKE, STEER, ANALOG, PORTS = ANALOG + 4 };
enum Pedals { PEDALS_NONE, PEDALS_GAS_FIRST, PEDALS_BRAKE_FIRST, PEDALS_TWO_SWITCHES, PEDALS_STICK };  // which of them is on the three upper bits of IN0
enum Sprites { PIECES_128, PIECES_CHASE, PIECES_64, PIECES_64_HALVES, PIECES_64_OLD, PIECES_64_OLD_WIDE, PIECES_64_OLD_ALL, PIECES_FIRST };
enum Mix { MIX_ROAD, MIX_NO_ROAD, MIX_BIG, MIX_BIG_ROAD_TOP, MIX_FIRST, MIX_PIV };
enum Second { SECOND_NONE, SECOND_ODD, SECOND_OTHER };  // an interrupt well after the blank's: in every other frame, or to the second 68000 in each
struct Machine {
	const char* name;
	uint32_t hertz;
	uint8_t top, height, level;  // of the picture; and of the blank's interrupt
	uint16_t turns;              // how often in a frame the two processors take turns
	uint8_t mix, sprites;
	int8_t spritesY, x;          // where the sprites and the TC0100SCN's picture start
	uint8_t roadLook;            // 1: early; 2: always; 4: clear (tc0150rod.h)
	int8_t roadY;
	uint8_t roadColors;
	bool redHigh;                // red is in the colors' upper bits
	bool mirrored;               // the picture is seen in a mirror
	uint8_t secondAsk;
	bool save;
	uint8_t pedals, wheelAt;     // wheelAt: the TC0040IOC's port for the wheel, 0 for none
	uint8_t adcSide, adcLevel;   // which 68000 it interrupts
	bool z80, cabinet;           // cabinet: the sound's sides are its front and back
	bool alone;                  // there is one 68000, and it takes its interrupts back itself
	float fmGain, psgGain;
	struct Place places[SIDES][AREAS];
	uint8_t secondLevel;         // the blank's interrupt of the second 68000, or 0 when it's the same
	uint32_t frame;              // how long one is when it isn't the others' (none of its counters start in the picture on MAME)
};

#define PLACES_SCI_SUB { ROM, 0, 0x000000, 0x01FFFF }, { WORK, 0, 0x200000, 0x203FFF }, { SHARED, 0, 0x208000, 0x20BFFF }, { ROAD, 0, 0xA00000, 0xA01FFF }
#define PLACES_BSHARK { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { SHARED, 0, 0x110000, 0x113FFF }, { IO, LOW, 0x400000, 0x40000F }, \
	{ CONTROL, 0, 0x600000, 0x600001 }, { COLORS, 0, 0xA00000, 0xA01FFF }, { SPRITES, 0, 0xC00000, 0xC00FFF }, { TILES, 0, 0xD00000, 0xD0FFFF }, { TILES_REGS, 0, 0xD20000, 0xD2000F }
#define PLACES_BSHARK_SUB { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x108000, 0x10BFFF }, { SHARED, 0, 0x110000, 0x113FFF }, { LEVELS, LOW, 0x400000, 0x400007 }, \
	{ FM, LOW, 0x600000, 0x600007 }, { ROAD, 0, 0x800000, 0x801FFF }

static const struct Machine machines[] = {
	{ "contcirc", 12000000, 24, 224, 6, 10, MIX_ROAD, PIECES_128, 5, 0, 1, -3, 0, true, false, false, false, PEDALS_GAS_FIRST, 8, 0, 0, true, true, false, 2.0f, 0.60f, {
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x080000, 0x083FFF }, { SHARED, 0, 0x084000, 0x087FFF }, { CONTROL_FIRST, LOW, 0x090000, 0x090001 },
		{ PALETTE, 0, 0x100000, 0x100007 }, { TILES, 0, 0x200000, 0x20FFFF }, { TILES_REGS, 0, 0x220000, 0x22000F }, { ROAD, 0, 0x300000, 0x301FFF }, { SPRITES, 0, 0x400000, 0x4006FF } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x080000, 0x083FFF }, { SHARED, 0, 0x084000, 0x087FFF }, { IO_PAIR, LOW, 0x100000, 0x100003 }, { SOUND, LOW, 0x200000, 0x200003 } } }, 0, 0 },
	{ "chasehq", 12000000, 16, 240, 4, 10, MIX_ROAD, PIECES_CHASE, 7, 0, 0, -1, 0xC0, false, false, false, false, PEDALS_BRAKE_FIRST, 12, 0, 0, true, true, false, 1.0f, 0.60f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x107FFF }, { SHARED, 0, 0x108000, 0x10BFFF }, { WORK_LATER, 0, 0x10C000, 0x10FFFF }, { IO_PAIR, LOW, 0x400000, 0x400003 },
		{ CONTROL, 0, 0x800000, 0x800001 }, { SOUND, LOW, 0x820000, 0x820003 }, { PALETTE, 0, 0xA00000, 0xA00007 }, { TILES, 0, 0xC00000, 0xC0FFFF }, { TILES_REGS, 0, 0xC20000, 0xC2000F },
		{ SPRITES, 0, 0xD00000, 0xD007FF }, { MOTOR, 0, 0xE00000, 0xE003FF } },
		{ { ROM, 0, 0x000000, 0x01FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x108000, 0x10BFFF }, { ROAD, 0, 0x800000, 0x801FFF } } }, 0, 0 },
	{ "enforce", 12000000, 24, 224, 6, 10, MIX_ROAD, PIECES_128, 5, 0, 1, -3, 0, true, false, false, false, PEDALS_STICK, 0, 0, 0, true, false, false, 20.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x104000, 0x107FFF }, { CONTROL_FIRST, LOW, 0x200000, 0x200001 }, { SPRITES, 0, 0x300000, 0x3006FF },
		{ ROAD, 0, 0x400000, 0x401FFF }, { PALETTE, 0, 0x500000, 0x500007 }, { TILES, 0, 0x600000, 0x60FFFF }, { TILES_REGS, 0, 0x620000, 0x62000F } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x104000, 0x107FFF }, { SOUND, LOW, 0x200000, 0x200003 }, { IO_PAIR, LOW, 0x300000, 0x300003 } } }, 0, 0 },
	{ "bshark", 12000000, 16, 240, 4, 100, MIX_ROAD, PIECES_64, 8, 0, 4, -1, 0xC0, false, true, false, false, PEDALS_NONE, 0, 0, 6, false, false, false, 28.0f, 0.75f, {
		{ PLACES_BSHARK, { ADC, LOW, 0x800000, 0x80000F } }, { PLACES_BSHARK_SUB } }, 0, 0 },
	{ "bsharkjjs", 12000000, 16, 240, 4, 100, MIX_ROAD, PIECES_64, 8, 0, 4, -1, 0xC0, false, true, false, false, PEDALS_NONE, 0, 0, 0, false, false, false, 28.0f, 0.75f, {
		{ PLACES_BSHARK }, { PLACES_BSHARK_SUB } }, 0, 0 },
	{ "sci", 16000000, 16, 240, 4, 50, MIX_ROAD, PIECES_64_HALVES, 6, 0, 0, -1, 0xC0, false, false, true, false, PEDALS_NONE, 0, 0, 0, true, false, false, 2.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x107FFF }, { SHARED, 0, 0x108000, 0x10BFFF }, { WORK_LATER, 0, 0x10C000, 0x10FFFF }, { IO, LOW, 0x200000, 0x20000F },
		{ WHEEL, 0, 0x200010, 0x20001F }, { CONTROL, 0, 0x400000, 0x400001 }, { SOUND, LOW, 0x420000, 0x420003 }, { COLORS, 0, 0x800000, 0x801FFF }, { TILES, 0, 0xA00000, 0xA0FFFF },
		{ TILES_REGS, 0, 0xA20000, 0xA2000F }, { SPRITES, 0, 0xC00000, 0xC03FFF }, { SPRITES_HALF, 0, 0xC08000, 0xC08001 } },
		{ PLACES_SCI_SUB } }, 0, 0 },
	{ "nightstr", 12000000, 16, 240, 4, 100, MIX_ROAD, PIECES_CHASE, 7, 0, 0, -1, 0xC0, false, false, false, false, PEDALS_NONE, 0, 0, 6, true, true, false, 2.0f, 0.60f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { SHARED, 0, 0x110000, 0x113FFF }, { IO, LOW, 0x400000, 0x40000F }, { CONTROL, 0, 0x800000, 0x800001 },
		{ SOUND, LOW, 0x820000, 0x820003 }, { PALETTE, 0, 0xA00000, 0xA00007 }, { TILES, 0, 0xC00000, 0xC0FFFF }, { TILES_REGS, 0, 0xC20000, 0xC2000F }, { SPRITES, 0, 0xD00000, 0xD007FF },
		{ ADC, LOW, 0xE40000, 0xE4000F } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x104000, 0x107FFF }, { ROAD, 0, 0x800000, 0x801FFF } } }, 0, 0 },
	{ "aquajack", 12000000, 16, 240, 4, 500, MIX_ROAD, PIECES_64_OLD, 3, 0, 6, -1, 0, false, false, false, false, PEDALS_NONE, 0, 0, 0, true, false, false, 2.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x104000, 0x107FFF }, { CONTROL, 0, 0x200000, 0x200001 }, { PALETTE, 0, 0x300000, 0x300007 },
		{ ROAD, 0, 0x800000, 0x801FFF }, { TILES, 0, 0xA00000, 0xA0FFFF }, { TILES_REGS, 0, 0xA20000, 0xA2000F }, { SPRITES, 0, 0xC40000, 0xC403FF } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x104000, 0x107FFF }, { IO, LOW, 0x200000, 0x20000F }, { SOUND, LOW, 0x300000, 0x300003 },
		{ ONES, LOW, 0x800800, 0x80083F } } }, 0, 0 },
	{ "spacegun", 12000000, 16, 240, 4, 100, MIX_NO_ROAD, PIECES_64_OLD_WIDE, 4, 4, 0, 0, 0, true, true, false, true, PEDALS_NONE, 0, 1, 5, false, false, false, 8.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x30C000, 0x30FFFF }, { SHARED, 0, 0x310000, 0x31FFFF }, { SPRITES, 0, 0x500000, 0x5005FF }, { TILES, 0, 0x900000, 0x90FFFF },
		{ TILES_REGS, 0, 0x920000, 0x92000F }, { PALETTE, 0, 0xB00000, 0xB00007 } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x20C000, 0x20FFFF }, { SHARED, 0, 0x210000, 0x21FFFF }, { IO_EITHER, 0, 0x800000, 0x80000F }, { FM, LOW, 0xC00000, 0xC00007 },
		{ LEVELS, LOW, 0xC20000, 0xC20007 }, { ADC, LOW, 0xF00000, 0xF0000F } } }, 0, 0 },
	{ "dblaxle", 16000000, 16, 240, 4, 521, MIX_BIG, PIECES_64, 7, 0, 0, -1, 0xC0, false, false, false, false, PEDALS_NONE, 0, 0, 0, true, false, false, 8.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x200000, 0x203FFF }, { SHARED, 0, 0x210000, 0x21FFFF }, { IO_SWAPPED, 0, 0x400000, 0x40000F }, { WHEEL_SWAPPED, 0, 0x400010, 0x40001F },
		{ CONTROL, 0, 0x600000, 0x600001 }, { SOUND, LOW, 0x620000, 0x620003 }, { COLORS, 0, 0x800000, 0x801FFF }, { BIG, 0, 0x900000, 0x90FFFF }, { BIG, 0, 0xA00000, 0xA0FFFF },
		{ BIG_REGS, 0, 0xA30000, 0xA3002F }, { SPRITES, 0, 0xC00000, 0xC03FFF } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x110000, 0x11FFFF }, { ROAD, 0, 0x300000, 0x301FFF }, { LINK, 0, 0x500000, 0x503FFF } } }, 0, 0 },
	{ "racingb", 16000000, 16, 240, 4, 521, MIX_BIG_ROAD_TOP, PIECES_64_HALVES, 7, 0, 0, -1, 0xC0, false, false, true, false, PEDALS_NONE, 0, 0, 0, true, false, false, 8.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x110000, 0x11FFFF }, { IO_SWAPPED, 0, 0x300000, 0x30000F }, { WHEEL_SWAPPED, 0, 0x300010, 0x30001F },
		{ CONTROL, 0, 0x500002, 0x500003 }, { SOUND, LOW, 0x520000, 0x520003 }, { COLORS, 0, 0x700000, 0x701FFF }, { BIG, 0, 0x900000, 0x90FFFF }, { BIG_REGS, 0, 0x930000, 0x93002F },
		{ SPRITES, 0, 0xB00000, 0xB03FFF }, { SPRITES_HALF, 0, 0xB08000, 0xB08001 } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x400000, 0x403FFF }, { SHARED, 0, 0x410000, 0x41FFFF }, { ROAD, 0, 0xA00000, 0xA01FFF }, { LINK, 0, 0xD00000, 0xD03FFF } } }, 0, 0 },
	{ "topspeed", 8000000, 16, 240, 6, 133, MIX_FIRST, PIECES_FIRST, 3, 0, 0, 0, 0, false, false, false, false, PEDALS_TWO_SWITCHES, 12, 0, 0, true, false, false, 1.0f, 1.0f, {
		{ { ROM, 0, 0x000000, 0x0FFFFF }, { SHARED, 0, 0x400000, 0x40FFFF }, { COLORS, 0, 0x500000, 0x503FFF }, { SOUND, LOW, 0x7E0000, 0x7E0003 }, { LINES_LOOK, 0, 0x800000, 0x80FFFF },
		{ BACKS, 0, 0xA00000, 0xA0FFFF }, { BACKS_DOWN, 0, 0xA20000, 0xA20003 }, { BACKS_ACROSS, 0, 0xA40000, 0xA40003 }, { BACKS_LOOK, 0, 0xA50000, 0xA50003 },
		{ BACKS2, 0, 0xB00000, 0xB0FFFF }, { BACKS2_DOWN, 0, 0xB20000, 0xB20003 }, { BACKS2_ACROSS, 0, 0xB40000, 0xB40003 }, { BACKS2_LOOK, 0, 0xB50000, 0xB50003 },
		{ SPRITES, 0, 0xD00000, 0xD00FFF }, { LISTS, 0, 0xE00000, 0xE0FFFF } },
		{ { ROM, 0, 0x000000, 0x01FFFF }, { SHARED, 0, 0x400000, 0x40FFFF }, { IO_PAIR, LOW, 0x880000, 0x880003 }, { MOTOR, 0, 0x900000, 0x9003FF } } }, 5, 444373 },
	{ "othunder", 12000000, 16, 240, 5, 10, MIX_NO_ROAD, PIECES_64_OLD_ALL, 3, 4, 0, 0, 0, true, true, false, true, PEDALS_NONE, 0, 0, 6, true, false, true, 1.0f, 0.75f, {
		{ { ROM, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0x080000, 0x08FFFF }, { IO, LOW, 0x090000, 0x09000F }, { PALETTE, 0, 0x100000, 0x100007 }, { TILES, 0, 0x200000, 0x20FFFF },
		{ TILES_REGS, 0, 0x220000, 0x22000F }, { SOUND, LOW, 0x300000, 0x300003 }, { SPRITES, 0, 0x400000, 0x4005FF }, { ADC, LOW, 0x500000, 0x500007 }, { ANSWER, 0, 0x600000, 0x600003 } } }, 0, 0 },
#define PLACES_WGP { { ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { SHARED, 0, 0x140000, 0x143FFF }, { IO, HIGH, 0x180000, 0x18000F }, { CONTROL, 0, 0x1C0000, 0x1C0001 }, \
	{ ADC, LOW, 0x200000, 0x20000F }, { TILES, 0, 0x300000, 0x30FFFF }, { TILES_REGS, 0, 0x320000, 0x32000F }, { PIV_OBJECTS_ALL, 0, 0x400000, 0x40DFFF }, { PIV, 0, 0x500000, 0x517FFF }, \
	{ PIV_REGS, 0, 0x520000, 0x52001F }, { PIV_TURN, 0, 0x600000, 0x600003 }, { COLORS, 0, 0x700000, 0x701FFF } }, \
	{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x100000, 0x103FFF }, { SHARED, 0, 0x140000, 0x143FFF }, { SOUND, LOW, 0x200000, 0x200003 }, { LAN, 0, 0x380000, 0x380001 } }
	{ "wgp", 16000000, 16, 240, 4, 500, MIX_PIV, PIECES_128, 0, 0, 0, 0, 0, true, false, SECOND_OTHER, false, PEDALS_NONE, 0, 0, 6, true, false, false, 1.0f, 0.75f, { PLACES_WGP }, 0, 0 },
	{ "wgp2", 16000000, 16, 240, 4, 200, MIX_PIV, PIECES_128, 2, 4, 0, 0, 0, true, false, SECOND_OTHER, false, PEDALS_NONE, 0, 0, 6, true, false, false, 1.0f, 0.75f, { PLACES_WGP }, 0, 0 },
};

static struct {
	struct Arc68k cpu[SIDES];
	struct ArcClock clock;
	struct Adc0808 adc;
	uint16_t ram[RAM / 2], ram2[SMALL_RAM / 2], shared[RAM / 2], link[SMALL_RAM / 2];
	uint16_t color[COLORS_ALL];
	uint16_t road[TC0150_RAM / 2];
	uint16_t sprites[SPRITE_WORDS];
	uint16_t colorAt;            // the TC0110PCR's next one
	uint16_t half;               // which of the sprites' two lists the picture isn't from
	uint8_t asks[SIDES];         // for the blank's interrupt (1) and the other (2)
	uint8_t odd;                 // this blank has the other one after it
	uint8_t second;              // it is still to come
	uint8_t late;                // power came on at the blank's start, and nobody is told of that blank, as MAME has it
	uint8_t coins;               // what the I/O chip was last told of the coin slots
	uint8_t ioPort;              // the TC0040IOC's next register
	uint8_t roadBank;
	uint32_t motor;              // what answers for the motors' own processor
	uint32_t close;              // until when the two keep close, in ticks from the frame's start
} board;
static struct Tc0100 tiles;
static struct Tc0480 big;
static struct {
	struct Pc080 backs[2];
	uint16_t look[RAM / 2], lists[RAM / 2];
} first;
static struct Piv piv;
static struct Eeprom eeprom;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct Tc0100Rom tiles;
	struct Tc0480Rom big;
	struct Pc080Rom backs;
	struct Tc0150Rom road;
	struct PivRom piv;
	const uint8_t* pieces[2];    // sixteen dots in eight bytes, the left one in the lowest half byte
	uint32_t pieceCount[2];
	unsigned pieceLines;
	const uint16_t* lists;       // what each sprite is put together from
	uint32_t listWords;
	uint32_t spriteWords;
	unsigned colors;             // how many
	uint32_t frame;
	bool cut;                    // the processor that runs has done something the other has to see before it goes on
	bool hold, holdChanged;      // the second 68000's reset
} hw;
static struct Arc68kBus bus[SIDES];
static unsigned running;         // which 68000 is

// --- The 68000s' buses ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() * 1000000 / BASE_HERTZ);
}

static int blankLevel(unsigned side) {
	return side && hw.machine->secondLevel ? hw.machine->secondLevel : hw.machine->level;
}

static void interrupts(void) {
	const struct Machine* const m = hw.machine;
	for (unsigned s = 0; s < SIDES; s++) {
		int level = board.asks[s] & 2 ? 6 : board.asks[s] & 1 ? blankLevel(s) : 0;
		if (board.adc.asks && m->adcLevel && m->adcSide == s && m->adcLevel > level) {
			level = m->adcLevel;
		}
		arc68kIrq(&board.cpu[s], level);
	}
}

static void acknowledge(int level) {
	if (!hw.machine->alone) {
		board.asks[running] &= (uint8_t) ~(level == blankLevel(running) ? 1 : level == 6 ? 2 : 0);
		interrupts();
	}
}

static uint8_t pedal(uint32_t value) {  // three switches, one of which changes from each place to the next
	static const uint8_t codes[8] = { 0, 1, 3, 2, 6, 7, 5, 4 };
	return (uint8_t) (codes[value & 7] << 5);
}

static uint8_t portRead(enum Port p) {
	uint8_t const value = (uint8_t) *hw.port[p], pedals = hw.machine->pedals;
	bool const driven = hw.port[GAS] != arcPort("");
	if ((p != IN0 && p != IN1) || pedals == PEDALS_NONE || !driven) {
		return value;
	} else if (pedals == PEDALS_STICK) {
		return (value & 0x1F) | pedal(*hw.port[p == IN0 ? GAS : BRAKE] >> 5);
	} else if (pedals == PEDALS_BRAKE_FIRST ? *hw.port[DSWA] & 2 : pedals == PEDALS_GAS_FIRST ? !(*hw.port[DSWA] & 1) : (*hw.port[DSWA] & 3) == 2) {  // (an upright cabinet's are switches)
		return value;
	}
	return (value & 0x1F) | pedal(*hw.port[(p == IN0) == (pedals == PEDALS_GAS_FIRST) ? GAS : BRAKE]);
}

static uint16_t wheel(void) {
	return (uint16_t) (0xFF80 + (hw.port[STEER] == arcPort("") ? 0x80 : *hw.port[STEER]));
}

static uint32_t portOrNone(enum Port p) {
	return hw.port[p] == arcPort("") ? 0 : *hw.port[p];
}

// What the converter has at an input
static uint8_t analog(unsigned n) {
	if (hw.machine->mix != MIX_PIV) {
		return n < 4 ? (uint8_t) *hw.port[ANALOG + n] : 0xFF;
	}
	uint32_t const pushed = portOrNone(GAS);  // (the pedals are switches here, and so is the wheel on MAME)
	switch (n) {
	case 0:
		return pushed & 0x40 ? 0xFF : 0;
	case 1:
		if (arcMameLike && (pushed & 0x10)) {
			return pushed & 1 ? 0x80 : pushed & 2 ? 0 : pushed & 4 ? 0x60 : pushed & 8 ? 0x20 : 0x40;
		}
		return (uint8_t) (portOrNone(STEER) >> 1);
	case 2: case 3:
		return n == 2 ? 0xC0 : 0xBF;  // (where the wheel and the gas pedal rest, as the program's own test has it)
	case 4:
		return pushed & 0x80 ? 0xCF : 0xFF;
	case 5:
		return (uint8_t) portOrNone(BRAKE);
	default:
		return 0xFF;
	}
}

static uint8_t ioRead(unsigned n) {
	switch (n) {
	case 0: case 1: case 2:
		return portRead(DSWA + n);
	case 3:
		return hw.machine->save ? (uint8_t) (eepromOut(&eeprom, microseconds()) << 7) : portRead(IN1);
	case 4:
		return board.coins;
	case 7:
		return portRead(IN2);
	default:
		return 0xFF;
	}
}

static void ioWrite(unsigned n, uint8_t data) {
	if (n == 4) {
		board.coins = data;
		arcCoinLocks(3, ~data);  // (and two coin counters)
	} else if (n == 3 && hw.machine->save) {
		eepromSet(&eeprom, data & 0x10, data & 0x20, data & 0x40, microseconds());
	}
}

static uint16_t merged(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static const struct Place* placeAt(uint32_t address, uint16_t mask) {
	for (const struct Place* p = hw.machine->places[running]; p->kind != END; p++) {
		if (address >= p->first && address <= p->last) {
			return p->lane == BOTH || (mask & (p->lane == HIGH ? 0xFF00 : 0xFF)) ? p : NULL;
		}
	}
	return NULL;
}

static uint16_t* memoryOf(const struct Place* p) {
	switch (p->kind) {
	case WORK:
		return p >= hw.machine->places[1] ? board.ram2 : board.ram;
	case WORK_LATER:
		return board.ram + 0xC000 / 2;
	case SHARED:
		return board.shared;
	case LINK:
		return board.link;
	case COLORS:
		return board.color;
	case TILES:
		return tiles.ram;
	case BIG:
		return big.ram;
	case ROAD:
		return board.road;
	case SPRITES:
		return board.sprites;
	case BACKS:
		return first.backs[0].ram;
	case BACKS2:
		return first.backs[1].ram;
	case LINES_LOOK:
		return first.look;
	case LISTS:
		return first.lists;
	case PIV:
		return piv.ram;
	case PIV_OBJECTS_ALL:
		return piv.objects;
	default:
		return NULL;
	}
}

static uint16_t readFrom(const struct Place* p, unsigned n) {
	switch (p->kind) {
	case SPRITES:
		return board.sprites[n];
	case PALETTE:
		return n == 1 ? board.color[board.colorAt] : 0xFF;
	case TILES_REGS:
		return tiles.control[n];
	case BIG_REGS:
		return big.control[n];
	case SPRITES_HALF:
		return (uint16_t) (board.half << 8);
	case SOUND:
		if (n == 1) {
			taitoSoundTo(nowTicks());
			return taitoSoundRead();
		}
		return 0;
	case FM:
		return taitoSoundChipRead(nowTicks(), n);
	case IO: case IO_EITHER:
		return ioRead(n);
	case IO_SWAPPED:
		return ioRead(n ^ 1);
	case IO_PAIR: {
		uint8_t const at = hw.machine->wheelAt;
		if (n) {
			return 0;
		}
		return at && board.ioPort == at ? wheel() & 0xFF : at && board.ioPort == at + 1 ? wheel() >> 8 : ioRead(board.ioPort);
	}
	case WHEEL:
		return n == 4 ? wheel() & 0xFF : n == 5 ? wheel() >> 8 : 0xFF;
	case WHEEL_SWAPPED:
		return n == 4 ? wheel() >> 8 : n == 5 ? wheel() & 0xFF : 0;
	case ADC: {
		uint8_t const asks = board.adc.asks, data = adc0808Read(&board.adc);
		board.adc.asks = hw.machine->alone ? asks : 0;  // (its EOC isn't in a flip-flop that a read clears)
		interrupts();
		return data;
	}
	case MOTOR:
		if (n == 0) {  // (its processor's program isn't in any set: MAME's authors have it say anything here)
			board.motor = board.motor * 1664525 + 1013904223;
			return board.motor >> 16 & 0xFF;
		}
		return n == 0x101 ? 0x55 : 0;
	case ONES:
		return 0xFF;
	case PIV_REGS:
		return piv.control[n];
	case LAN:
		return 0x0400;  // (all is well: MAME's authors found that the program asks for this)
	default:
		return 0;
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeAt(address, mask);
	uint16_t const value = p ? readFrom(p, (address - p->first) >> 1) : 0;
	return p && p->lane == HIGH ? (uint16_t) (value << 8) : value;
}

static void holdSecond(bool hold) {
	hw.hold = hold;
	hw.holdChanged = hw.cut = true;
	arc68kStop();
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeAt(address, mask);
	if (!p) {
		return;
	}
	unsigned const n = (address - p->first) >> 1;
	uint8_t const byte = (uint8_t) (p->lane != HIGH && (mask & 0xFF) ? data : data >> 8);
	switch (p->kind) {
	case SPRITES:
		board.sprites[n] = merged(board.sprites[n], data, mask);
		break;
	case PALETTE:
		if (n == 0) {
			board.colorAt = data & (CHIP_COLORS - 1);
		} else if (n == 1) {
			board.color[board.colorAt] = data;
		}
		break;
	case TILES_REGS:
		tc0100Write(&tiles, n, data, mask);
		break;
	case BIG_REGS:
		tc0480Write(&big, n, data, mask);
		break;
	case SPRITES_HALF:
		board.half = data >> 8;
		break;
	case SOUND:
		taitoSoundTo(nowTicks());
		if (n == 0) {
			taitoSoundPort(byte);
		} else {
			taitoSoundWrite(byte);
		}
		break;
	case FM:
		taitoSoundChipWrite(nowTicks(), n, byte);
		break;
	case LEVELS:
		taitoSoundLevel(nowTicks(), n, byte);
		break;
	case IO: case IO_EITHER:
		ioWrite(n, byte);
		break;
	case IO_SWAPPED:
		ioWrite(n ^ 1, byte);
		break;
	case IO_PAIR:
		if (n) {
			board.ioPort = byte;
		} else {
			ioWrite(board.ioPort, byte);
		}
		break;
	case ADC:
		adc0808Start(&board.adc, n, (int64_t) nowTicks(), (int64_t) ADC0808_CLOCKS * BASE_HERTZ / ADC_HERTZ);
		hw.cut = true;
		arc68kStop();
		break;
	case BACKS_DOWN: case BACKS_ACROSS: case BACKS_LOOK: case BACKS2_DOWN: case BACKS2_ACROSS: case BACKS2_LOOK: {
		unsigned const what = (p->kind - BACKS) & 3;  // (its registers in the order that it has them: across, down, and the look)
		pc080Write(&first.backs[p->kind >= BACKS2], (what == 1 ? 2 : what == 2 ? 0 : 4) + (n & 1), data, mask);
		break;
	}
	case ANSWER:
		if (n) {
			board.adc.asks = 0;
		} else {
			board.asks[0] &= 2;
		}
		interrupts();
		break;
	case CONTROL: {
		unsigned const run = (data & 0xFF ? data : data >> 8) & 1;  // (whichever half it is on)
		if (hw.hold == run) {
			holdSecond(!run);
		}
		break;
	}
	case PIV_REGS:
		piv.control[n] = merged(piv.control[n], data, mask);
		break;
	case PIV_TURN:
		pivTurn(&piv, n, data);
		break;
	case CONTROL_FIRST:
		taitoSoundTo(nowTicks());
		taitoSoundHold(!(byte & 1));
		board.roadBank = byte >> 6;
		break;
	default:
		break;
	}
}

static void mapSide(unsigned side) {
	struct ArcMemory* const program = arcMemory(!side ? "maincpu" : arcMemory("subcpu") ? "subcpu" : "sub");
	memset(&bus[side], 0, sizeof(bus[side]));
	bus[side].readOther = readOther, bus[side].writeOther = writeOther, bus[side].acknowledge = acknowledge;
	for (const struct Place* p = hw.machine->places[side]; p->kind != END; p++) {
		uint32_t const size = p->last - p->first + 1;
		uint16_t* const memory = memoryOf(p);
		if (p->kind == ROM) {
			arc68kMap(&bus[side], p->first, p->first + (program->size < size ? (uint32_t) program->size : size) - 1, program->data, NULL);
		} else if (memory && !(size & 0xFFF)) {
			arc68kMap(&bus[side], p->first, p->last, memory, memory);
		}
		if (p->kind == SPRITES) {
			hw.spriteWords = size / 2;
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu[0]);
	arc68kLoaded(&board.cpu[1]);
	board.clock.hertz = hw.machine->hertz, board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	taitoSoundLoaded();
	eepromLoaded(&eeprom);
	board.colorAt &= CHIP_COLORS - 1, board.late &= 1, board.odd &= 1, board.second &= 1, board.roadBank &= 3;
	board.asks[0] &= 3, board.asks[1] &= 3;
	board.close = board.close > 2 * TICKS_FRAME ? 0 : board.close;
	board.adc.done = board.adc.done < -TICKS_FRAME || board.adc.done > 2 * TICKS_FRAME ? 0 : board.adc.done;
	hw.hold = board.cpu[1].held;
	interrupts();
}

static bool firstSounds(char* problem, size_t size) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	const struct ArcMemory* const speech = arcMemory("adpcm_0");
	const struct ArcMemory* const loop = arcMemory("adpcm_1");
	if (!program || program->size < 0x10000 || !speech || !loop) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	struct TaitoSoundRom const rom = { .kind = TAITO_2151, .program = program->data, .programSize = (uint32_t) program->size, .banks = 4,
		.z80Hertz = 4000000, .fmHertz = 4000000, .speech = speech->data, .speechSize = (uint32_t) speech->size, .speakers = 1,
		.loop = loop->data, .loopSize = (uint32_t) loop->size, .fmGain = hw.machine->fmGain, .speechGain = hw.machine->psgGain };
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static bool sounds(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const program = arcMemory("audiocpu");
	if (m->mix == MIX_FIRST) {
		return firstSounds(problem, size);
	}
	const struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	const struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	if ((m->z80 && (!program || program->size < 0x10000)) || !a || !b) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	struct TaitoSoundRom rom = { .kind = TAITO_2610, .z80Hertz = 4000000, .fmHertz = 8000000, .levels = TAITO_LEVELS_FM, .cabinet = m->cabinet };
	if (m->z80) {
		rom.program = program->data, rom.programSize = (uint32_t) program->size, rom.banks = 8;
	}
	if (m->alone) {
		rom.levels = TAITO_LEVELS_ALL, rom.knob = arcPort("ROTARY"), rom.banks = 4;
	} else if (m->mix == MIX_PIV) {
		rom.levels = TAITO_LEVELS_NONE, rom.banks = 4;
	}
	rom.samples = (struct Ym2610Rom) { .a = a->data, .b = b->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) b->size };
	rom.fmGain = m->fmGain, rom.psgGain = m->psgGain;
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

// A piece's lines have a word for each bit of its sixteen dots, the upper bit's first: made half a byte for each dot
static void straighten(struct ArcMemory* m) {
	for (size_t at = 0; at + 8 <= m->size; at += 8) {
		uint8_t* const p = m->data + at;
		uint64_t dots = 0;
		for (unsigned x = 0; x < 16; x++) {
			unsigned const byte = x >> 3, bit = 7 - (x & 7);
			uint64_t const dot = (p[byte] >> bit & 1u) << 3 | (p[2 + byte] >> bit & 1u) << 2 | (p[4 + byte] >> bit & 1u) << 1 | (p[6 + byte] >> bit & 1u);
			dots |= dot << (4 * x);
		}
		memcpy(p, &dots, 8);
	}
}

static bool pictures(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	bool const tall = m->sprites == PIECES_CHASE, isBig = m->mix == MIX_BIG || m->mix == MIX_BIG_ROAD_TOP, isFirst = m->mix == MIX_FIRST, isPiv = m->mix == MIX_PIV;
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const more = arcMemory("sprites2");
	const struct ArcMemory* const lists = arcMemory(m->alone ? "sprmap_rom" : "spritemap");
	const struct ArcMemory* const road = arcMemory("tc0150rod");
	const struct ArcMemory* const back = arcMemory(isBig ? "tc0480scp" : isFirst ? "pc080sn" : "tc0100scn");
	bool const noRoad = m->mix == MIX_NO_ROAD || isFirst || isPiv;
	if (!sprites || (!isFirst && !isPiv && (!lists || lists->size < 0x80000)) || !back || (tall && !more) || (!noRoad && (!road || road->size < 0x80000))) {
		snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
		return false;
	}
	hw.pieceLines = tall ? 16 : 8;
	for (unsigned i = 0; i < 1u + tall && !isPiv; i++) {
		struct ArcMemory* const s = i ? more : sprites;
		straighten(s);
		hw.pieces[i] = s->data, hw.pieceCount[i] = (uint32_t) (s->size / (8 * hw.pieceLines));
	}
	if (isFirst) {
		hw.lists = first.lists, hw.listWords = RAM / 2;
	} else if (!isPiv) {
		hw.lists = (const uint16_t*) (const void*) lists->data, hw.listWords = (uint32_t) (lists->size / 2);
	}
	if (!noRoad) {
		hw.road = (struct Tc0150Rom) { .dots = road->data, .size = 0x80000, .colors = m->roadColors, .y = m->roadY,
			.early = m->roadLook & 3, .always = m->roadLook & 2, .clear = m->roadLook & 4 };
	}
	if (isBig) {
		tc0480RomSet(&hw.big, back->data, (uint32_t) back->size);
		hw.big.x = 0x1F, hw.big.y = 8;
	} else if (isFirst) {
		hw.backs = (struct Pc080Rom) { .tiles = back->data, .count = (uint32_t) (back->size / 32), .colors = 0x1FF };
	} else {
		tc0100RomSet(&hw.tiles, back->data, (uint32_t) back->size, false);
		hw.tiles.x = m->x;
	}
	if (isPiv) {
		const struct ArcMemory* const own = arcMemory("piv");
		if (!own || !own->size || !sprites->size) {
			snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
			return false;
		}
		hw.piv = (struct PivRom) { .tiles = own->data, .tileCount = (uint32_t) (own->size / 128), .pieces = sprites->data, .pieceCount = (uint32_t) (sprites->size / 128) };
		hw.tiles.colors[0] = 0x800, hw.tiles.colors[1] = 0xC00, hw.tiles.colors[TC0100_TEXT] = 0x400;
		hw.tiles.y = m->spritesY;
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const second = arcMemory(arcMemory("subcpu") ? "subcpu" : "sub");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || (!second && !hw.machine->alone)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	static const char* const tags[ANALOG] = { "DSWA", "DSWB", "IN0", "IN1", "IN2", "GAS", "BRAKE", "STEER" };
	static const char* const analog[4][4] = { { "STICKX", "X_ADJUST", "STICKY", "Y_ADJUST" }, { "STICKX", "STICKY", "X_ADJUST", "Y_ADJUST" },
		{ "STICKX1", "STICKY1", "STICKX2", "STICKY2" }, { "P1X", "P1Y", "P2X", "P2Y" } };
	for (unsigned i = 0; i < ANALOG; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (m->pedals == PEDALS_STICK) {
		hw.port[GAS] = arcPort("STICKX"), hw.port[BRAKE] = arcPort("STICKY");
	}
	if (m->mix == MIX_PIV) {
		hw.port[GAS] = arcPort("FAKE"), hw.port[BRAKE] = arcPort("UNKNOWN");
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.port[ANALOG + i] = arcPort(analog[m->alone ? 3 : m->save ? 2 : m->cabinet ? 1 : 0][i]);
	}
	if (!sounds(problem, size) || !pictures(problem, size)) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	mapSide(0);
	if (!m->alone) {
		arcWordsToHost(second->data, second->size);
		mapSide(1);
	}

	arcOutput.width = WIDTH, arcOutput.height = m->height;
	hw.frame = m->frame ? m->frame : TICKS_FRAME, hw.colors = m->mix == MIX_FIRST ? COLORS_ALL : CHIP_COLORS;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.frame;
	arcOutput.aspect = 4.0 / 3.0;
	for (const struct Place* p = m->places[0]; p->kind != END; p++) {
		if (p->kind == WORK || (p->kind == SHARED && m->mix == MIX_FIRST)) {
			arcWork = (struct ArcWork) { (uint8_t*) memoryOf(p), p->last - p->first + 1, p->first };
			arcWatched[0] = (struct ArcWork) { (uint8_t*) memoryOf(p), SMALL_RAM, p->first };
		} else if (p->kind == TILES || p->kind == BIG || p->kind == BACKS) {
			arcWatched[1] = (struct ArcWork) { (uint8_t*) memoryOf(p), RAM, p->first };
		} else if (p->kind == SPRITES) {
			arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, 0x1000, p->first };
		} else if (p->kind == PIV_OBJECTS_ALL) {
			arcWatched[3] = (struct ArcWork) { (uint8_t*) piv.objects, sizeof(piv.objects), p->first };
		}
	}
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, CHIP_COLORS * 2, 0 };
	arcWatched[4] = m->mix == MIX_PIV ? (struct ArcWork) { (uint8_t*) piv.ram, sizeof(piv.ram), 0x500000 } : (struct ArcWork) { (uint8_t*) board.road, sizeof(board.road), 0 };
	arcStatePart(&board, sizeof(board), NULL);
	if (hw.big.tiles) {
		arcStatePart(&big, sizeof(big), NULL);
	} else if (hw.backs.tiles) {
		arcStatePart(&first, sizeof(first), NULL);
	} else {
		arcStatePart(&tiles, sizeof(tiles), NULL);
	}
	if (m->mix == MIX_PIV) {
		arcStatePart(&piv, sizeof(piv), NULL);
	}
	if (m->save) {
		const struct ArcMemory* const first = arcMemory("eeprom");
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		if (first && first->size == sizeof(eeprom.data)) {
			memcpy(eeprom.data, first->data, sizeof(eeprom.data));
		}
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
		arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&tiles, 0, sizeof(tiles));
	memset(&big, 0, sizeof(big));
	memset(&first, 0, sizeof(first));
	memset(&piv, 0, sizeof(piv));
	clockSet();
	eepromPower(&eeprom, true);
	taitoSoundPower();
	board.roadBank = 3;
	board.motor = 0x9D14ABD7;
	hw.hold = hw.holdChanged = hw.cut = false;
	for (unsigned s = 0; s < (hw.machine->alone ? 1u : SIDES); s++) {
		running = s;
		arc68kPower(&board.cpu[s], &bus[s]);
	}
	board.cpu[1].held = hw.hold = hw.machine->alone;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// --- The picture ---

static uint16_t picture[LINES][WIDTH];
static uint8_t over[LINES][WIDTH];  // 1, 2, 4 and 8 as the layers set them, and TAKEN once a sprite is there, seen or not
enum { TAKEN = 0x80 };

// A piece at any size: a sprite's own dots that are under something keep the later sprites out all the same
static void piece(unsigned sheet, unsigned code, uint16_t color, bool flipX, bool flipY, int x, int y, int w, int h, uint8_t under) {
	int const top = hw.machine->top, bottom = top + hw.machine->height, lines = (int) hw.pieceLines;
	if (w < 1 || h < 1 || x >= WIDTH || x + w <= 0 || y >= bottom || y + h <= top) {
		return;
	}
	const uint8_t* const from = hw.pieces[sheet] + (size_t) (code % hw.pieceCount[sheet]) * hw.pieceLines * 8;
	int const stepX = (16 << 16) / w, stepY = (lines << 16) / h;
	int const firstX = x < 0 ? -x : 0, endX = x + w > WIDTH ? WIDTH - x : w;
	for (int j = y < top ? top - y : 0; j < h && y + j < bottom; j++) {
		uint64_t dots;
		memcpy(&dots, from + ((flipY ? h - 1 - j : j) * stepY >> 16) * 8, 8);
		uint16_t* const to = picture[y + j];
		uint8_t* const mark = over[y + j];
		for (int i = firstX; dots && i < endX; i++) {
			unsigned const dot = dots >> (((flipX ? w - 1 - i : i) * stepX >> 16) * 4) & 15;
			if (dot && !(mark[x + i] & TAKEN)) {
				if (!(mark[x + i] & under)) {
					to[x + i] = color | (uint16_t) dot;
				}
				mark[x + i] |= TAKEN;
			}
		}
	}
}

struct Sprite {
	int x, y, w, h;      // its size
	unsigned number, color;
	bool flipX, flipY, low;
};

// Across and down: how many pieces; first: where its list starts
static void sprite(const struct Sprite* s, unsigned sheet, uint32_t first, int across, int down) {
	int const x = s->x > 0x140 ? s->x - 0x200 : s->x, y = s->y > 0x140 ? s->y - 0x200 : s->y;
	for (int j = 0; j < down; j++) {
		int const top = y + j * s->h / down, high = y + (j + 1) * s->h / down - top;
		for (int i = 0; i < across; i++) {
			int const left = x + i * s->w / across, wide = x + (i + 1) * s->w / across - left;
			uint32_t const at = first + (uint32_t) ((s->flipY ? down - 1 - j : j) * across + (s->flipX ? across - 1 - i : i));
			uint16_t const code = hw.lists[at & (hw.listWords - 1)];
			if (hw.backs.tiles && (code & 0x8000)) {
				continue;
			}
			uint8_t const under = hw.backs.tiles ? (s->low ? 14 : 8) : s->low ? 6 : 4;
			piece(sheet, code, (uint16_t) (s->color << 4), s->flipX, s->flipY, left, top, wide, high, under);
		}
	}
}

static void sprites(void) {
	const struct Machine* const m = hw.machine;
	bool const old = m->sprites == PIECES_64_OLD || m->sprites == PIECES_64_OLD_WIDE || m->sprites == PIECES_64_OLD_ALL;
	uint32_t from = 0, count = hw.spriteWords / 4;
	if (m->sprites == PIECES_64_HALVES) {
		from = board.half & 1 ? 0 : 0x800, count = 0x800 / 4;
	} else if (m->sprites == PIECES_64_OLD_WIDE) {
		count--;
	}
	bool const forward = old || m->sprites == PIECES_128 || m->sprites == PIECES_FIRST;
	for (uint32_t k = 0; k < count; k++) {
		const uint16_t* const w = board.sprites + from + 4 * (forward ? k : count - 1 - k);
		struct Sprite s = { .y = w[0] & 0x1FF, .h = w[0] >> 9 };
		if (m->sprites == PIECES_128) {
			s.number = w[1] & 0x7FF, s.low = w[2] >> 15, s.flipX = w[2] >> 14 & 1, s.flipY = w[2] >> 13 & 1, s.x = w[2] & 0x1FF;
			s.color = w[3] >> 8, s.w = w[3] & 0x7F;
		} else if (m->sprites == PIECES_FIRST) {
			if (s.y == 0x180) {
				break;
			}
			s.low = w[2] >> 15, s.flipX = w[2] >> 14 & 1, s.x = w[2] & 0x1FF, s.flipY = w[1] >> 15, s.w = w[1] & 0x7F;
			s.color = w[3] >> 8, s.number = w[3] & 0xFF;
		} else if (old) {
			s.low = w[1] >> 15, s.flipX = w[1] >> 14 & 1, s.x = w[1] & 0x1FF, s.color = w[2] >> 8, s.w = w[2] & 0x7F;
			s.flipY = w[3] >> 15, s.number = w[3] & 0x1FFF;
		} else {
			s.low = w[1] >> 15, s.color = w[1] >> 7 & 0xFF, s.w = w[1] & 0x7F, s.flipY = w[2] >> 15, s.flipX = w[2] >> 14 & 1, s.x = w[2] & 0x1FF;
			s.number = w[3] & (m->sprites == PIECES_CHASE ? 0x7FF : 0x1FFF);
		}
		if (!s.number && m->sprites != PIECES_FIRST) {
			continue;
		}
		bool const small = m->sprites == PIECES_64 || m->sprites == PIECES_64_HALVES || m->sprites == PIECES_64_OLD;
		s.w = (small ? s.w & 0x3F : s.w) + 1, s.h = (small ? s.h & 0x3F : s.h) + 1;
		s.y += m->spritesY + (old ? 0 : (small ? 64 : 128) - s.h);  // (the older boards' have their place at the top, the others' at the bottom)
		if (m->sprites == PIECES_128 || m->sprites == PIECES_FIRST) {
			sprite(&s, 0, s.number << 7, 8, 16);
		} else if (m->sprites != PIECES_CHASE) {
			sprite(&s, 0, s.number << 5, 4, 8);
		} else if ((s.w - 1) & 0x40) {  // three kinds, by how wide it is
			sprite(&s, 0, s.number << 6, 8, 8);
		} else if ((s.w - 1) & 0x20) {
			sprite(&s, 1, (s.number << 5) + 0x20000, 4, 8);
		} else {
			sprite(&s, 1, (s.number << 4) + 0x30000, 2, 8);
		}
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

// A line of the first board's road: its dots 1 to 5 are the lines, the edges, the road and what is beside it, and a word says
// which of them are to be seen, and in which of two shades
static uint16_t roadColor(uint16_t dot, uint16_t look) {
	uint16_t road = (uint16_t) ((dot & 0x7FF0) + 4), beside = road + 1, same = dot;
	if ((look & 0xFFE0) == 0xFFE0) {  // (in a tunnel)
		same += 10, road += 10, beside += 10;
	} else {
		road += look & 0x10 ? 5 : 0, beside += look & 2 ? 5 : 0;
	}
	switch (dot & 15) {
	case 1: case 2:
		return look & 8 ? road : same;
	case 3:
		return look & 4 ? road : same;
	case 4:
		return road;
	case 5:
		return beside;
	default:
		return same;
	}
}

static void firstRoad(unsigned chip, unsigned layer, int y, uint16_t look, uint8_t bit) {
	uint16_t line[WIDTH];
	uint8_t drawn[WIDTH] = { 0 };
	pc080Line(&first.backs[chip], &hw.backs, layer, y - 8, WIDTH, false, line, drawn, 1);
	for (int x = 0; x < WIDTH; x++) {
		if (drawn[x]) {
			picture[y][x] = roadColor(line[x], look), over[y][x] |= bit;
		}
	}
}

static void show(void) {
	const struct Machine* const m = hw.machine;
	int const top = m->top, bottom = top + m->height;
	unsigned const order = hw.big.tiles ? tc0480Order(&big) : 0;
	memset(picture, 0, sizeof(picture));
	memset(over, 0, sizeof(over));
	hw.road.colors = m->roadColors ? m->roadColors : m->roadLook == 1 ? (uint16_t) (board.roadBank << 6) : 0;
	if (m->mix == MIX_PIV) {
		pivShow(&piv, &hw.piv, top, arcMameLike, picture);
	}
	for (int y = top; y < bottom; y++) {
		if (m->mix == MIX_PIV) {
			unsigned const back = tc0100Bottom(&tiles);
			tc0100Line(&tiles, &hw.tiles, back, y, WIDTH, false, picture[y], over[y], 0);
			tc0100Line(&tiles, &hw.tiles, back ^ 1, y, WIDTH, false, picture[y], over[y], 0);
			tc0100Line(&tiles, &hw.tiles, TC0100_TEXT, y, WIDTH, false, picture[y], over[y], 0);
		} else if (hw.backs.tiles) {
			pc080Line(&first.backs[1], &hw.backs, 1, y - 8, WIDTH, true, picture[y], over[y], 1);
			firstRoad(1, 0, y, first.look[(y - 2) & 0xFF], 2);
			firstRoad(0, 1, y, first.look[0x100 + ((y - 2) & 0xFF)], 4);
			pc080Line(&first.backs[0], &hw.backs, 0, y - 8, WIDTH, false, picture[y], over[y], 8);
		} else if (hw.big.tiles) {
			bool const under = m->mix == MIX_BIG;  // the road is over the third background, and under the last
			tc0480Line(&big, &hw.big, order >> 12 & 15, y, WIDTH, true, picture[y], over[y], 0);
			tc0480Line(&big, &hw.big, order >> 8 & 15, y, WIDTH, false, picture[y], over[y], 0);
			tc0480Line(&big, &hw.big, order >> 4 & 15, y, WIDTH, false, picture[y], over[y], under ? 1 : 2);
			if (!under) {
				tc0480Line(&big, &hw.big, order & 15, y, WIDTH, false, picture[y], over[y], 2);
			}
			tc0150Line(board.road, &hw.road, y, picture[y], over[y]);
		} else {
			unsigned const back = tc0100Bottom(&tiles);
			bool const road = m->mix == MIX_ROAD;
			tc0100Line(&tiles, &hw.tiles, back, y, WIDTH, true, picture[y], over[y], road ? 0 : 1);
			tc0100Line(&tiles, &hw.tiles, back ^ 1, y, WIDTH, false, picture[y], over[y], road ? 1 : 2);
			if (road) {
				tc0150Line(board.road, &hw.road, y, picture[y], over[y]);
			}
			tc0100Line(&tiles, &hw.tiles, TC0100_TEXT, y, WIDTH, false, picture[y], over[y], 4);
		}
	}
	if (m->mix != MIX_PIV) {
		sprites();
	}
	for (int y = top; y < bottom && hw.big.tiles; y++) {
		if (m->mix == MIX_BIG) {
			tc0480Line(&big, &hw.big, order & 15, y, WIDTH, false, picture[y], over[y], 4);
		}
		tc0480Line(&big, &hw.big, TC0480_TEXT, y, WIDTH, false, picture[y], over[y], 4);
	}

	static uint32_t shown[COLORS_ALL];
	for (unsigned i = 0; i < hw.colors; i++) {
		unsigned const c = board.color[i];
		if (m->mix == MIX_PIV) {
			shown[i] = (c >> 12) * 0x110000 | (c >> 8 & 15) * 0x1100 | (c >> 4 & 15) * 0x11;
			continue;
		}
		uint32_t const low = five(c), high = five(c >> 10);
		shown[i] = (m->redHigh ? high : low) << 16 | five(c >> 5) << 8 | (m->redHigh ? low : high);
	}
	bool const turned = m->mirrored && !arcMameLike;
	for (int y = top; y < bottom; y++) {
		uint32_t* const to = arcPicture + (y - top) * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			to[turned ? WIDTH - 1 - x : x] = shown[picture[y][x] & (hw.colors - 1)];
		}
	}
}

// --- A frame, from one blank's start to the next ---

// Both up to a time, or less far when one of them has to wait for the other: gives how far
static uint64_t turn(uint64_t ticks) {
	int64_t until = arcCycles(&board.clock, ticks);
	hw.cut = false;
	running = 0;
	arc68kRun(&board.cpu[0], &bus[0], until);
	if (hw.cut) {
		until = board.cpu[0].clock, ticks = arcTicks(&board.clock, until), hw.cut = false;
	}
	running = 1;
	arc68kRun(&board.cpu[1], &bus[1], until);
	if (hw.cut) {
		ticks = arcTicks(&board.clock, board.cpu[1].clock);
	}
	if (hw.holdChanged) {
		hw.holdChanged = false;
		if (!hw.hold) {
			arc68kReset(&board.cpu[1], &bus[1]);
			board.close = (uint32_t) (ticks + (uint64_t) START * BASE_HERTZ / hw.machine->hertz);
		}
		board.cpu[1].held = hw.hold;
	}
	return ticks;
}

static void frame(void) {
	const struct Machine* const m = hw.machine;
	clockSet();
	uint64_t const later = (uint64_t) SECOND_ASK * BASE_HERTZ / m->hertz;
	uint64_t const length = hw.frame;
	uint64_t now = 0;
	board.second = 0;
	if (!board.late) {
		board.asks[0] |= 1, board.asks[1] |= 1;
		if (m->secondAsk) {
			board.odd ^= 1, board.second = board.odd || m->secondAsk == SECOND_OTHER;
		}
	}
	board.late = 0;
	interrupts();
	while (now < length) {
		uint64_t next = (now * m->turns / length + 1) * length / m->turns;
		next = next <= now ? now + 1 : next > length ? length : next;
		if (board.adc.busy && board.adc.done < (int64_t) next) {
			next = board.adc.done > 0 ? (uint64_t) board.adc.done : 0;
		}
		if (board.second && later < next) {
			next = later;
		}
		if (now < board.close && next > now + (uint64_t) START_TURN * BASE_HERTZ / m->hertz) {
			next = now + (uint64_t) START_TURN * BASE_HERTZ / m->hertz;
		}
		now = turn(next);
		if (board.adc.busy && (int64_t) now >= board.adc.done) {
			adc0808Done(&board.adc, analog(board.adc.input));
		}
		if (board.second && now >= later) {
			board.second = 0, board.asks[m->secondAsk == SECOND_OTHER] |= 2;
		}
		interrupts();
		taitoSoundTo(now);
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(length, sums));
	board.adc.done -= board.adc.busy ? (int64_t) length : board.adc.done;
	board.close = board.close > length ? board.close - (uint32_t) length : 0;
	eepromFrame(&eeprom, (int32_t) ((int64_t) length * 1000000 / BASE_HERTZ));
	int64_t const cycles = arcClockFrame(&board.clock, length);
	arc68kFrame(&board.cpu[0], cycles);
	arc68kFrame(&board.cpu[1], cycles);
}

static void mode(void) {
}

const struct ArcBoard zBoard = { "Taito Z", load, unload, power, frame, mode };
