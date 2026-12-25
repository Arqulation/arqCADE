/* Copyright (c) Quench, Yochizo, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/batsugun.cpp, dogyuun.cpp, enmadaio.cpp, fixeight.cpp, ghox.cpp, kbash.cpp, pipibibi.cpp, raizing.cpp,
 * raizing_batrider.cpp, snowbro2.cpp, tekipaki.cpp, toaplan_coincounter.cpp, toaplan_txtilemap.cpp, truxton2.cpp and vfive.cpp (BSD-3-Clause). */

// Toaplan's boards of 1991 to 1994, and those of Raizing and others after them: a 68000 and a GP9001, or two whose pictures are put
// together, and on some a map of characters in front of it all, each of whose lines shows any line of the map, moved as far as it likes.

#include "tp2.h"
#include "dots.h"
#include "gp9001.h"
#include "tp2keys.h"
#include "tp2sound.h"
#include "../eeprom.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	TICKS_DOT = 4, TICKS_LINE = GP9001_DOTS * TICKS_DOT, TICKS_FRAME = GP9001_LINES * TICKS_LINE,
	BLANK_LINES = GP9001_LINES - GP9001_HEIGHT, MAME_BLANK = 240,  // the line on which MAME's blank starts: ten later than the GP9001 has it
	TICKS_TURN = TICKS_LINE / 4,
	COLORS = GP9001_PENS, TEXT_PENS = 0x400, TEXT_ROWS = 0x1000, TEXT_SHIFTS = 0x1800, LETTERS = 0x400,
};
enum Port { DSWA, DSWB, JMPR, IN1, IN2, IN3, IN4, SYS, MISC2, MISC3, MISC4, UNK, IN, SYS_DSW, DSW, PAD1, PAD2, PORTS };
enum Kind {
	// Memory that the 68000 has to itself. (SPARE: more RAM, where the characters are on other boards)
	RAM, PALETTE, TEXT, CHARACTERS, SPARE, MAPS, PROGRAM,
	// The rest. n is which of them, or a bit of what is written
	VIDEO, VIDEO_BACK, BEAM, SWITCHES, COINS, COINS_RUN, COINS_BANK, RUN, CHIP, OKI, OKI_BANK, OKI_BANKS, SHARED, LATCH, REPLY, DONE,
	PAUSE, SOUND_ROM, CHARACTERS_COPY, TEXT_COPY, OBJECT_BANKS, SWITCHES_TAKEN, TURNED, SAVED,
	// Those of copies: the GP9001's list and registers as memory, less than 4 KiB of the spare RAM, the shared RAM's first byte, and samples by quarters
	LIST, SCROLLS, SPARE_PART, SHARED_FIRST, OKI_LAST,
};
struct Place {
	uint32_t first, last;
	uint8_t kind, n;
};
enum Text { NO_TEXT, TEXT_ROM, TEXT_WORDS, TEXT_BYTES };  // where its characters are: in a ROM, or in RAM in one of two orders
enum Pair { SINGLE, OVER, BY_COLOR };                     // how two pictures are put together
struct Machine {
	const char* name;
	uint32_t hertz;
	uint8_t level, soundLevel;   // the interrupts of the first GP9001 and of the sound's processor
	enum Pair pair;
	enum Text text;
	uint16_t textAcross, textTurned;
	bool textPlain;              // a copy's, whose lines are where they are
	bool live;                   // MAME draws the sprites that are in the list, where those of a blank before have to be
	bool taken;                  // the GP9001's interrupt is over once the 68000 takes it,
	bool atBlank;                // and it comes with the picture's blank
	int16_t moved[2][8];         // where a copy's picture isn't where the GP9001 would have it (Gp9001Rom)
	const struct Place* places;
	struct Tp2Sound sound;
};

// --- The machines ---

static const struct Place truxton2Places[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x200000, 0x20000F, VIDEO, 0 }, { 0x300000, 0x300FFF, PALETTE, 0 }, { 0x400000, 0x403FFF, TEXT, 0 },
	{ 0x500000, 0x50FFFF, CHARACTERS, 0 }, { 0x600000, 0x600001, BEAM, 0 }, { 0x700000, 0x700001, SWITCHES, DSWA }, { 0x700002, 0x700003, SWITCHES, DSWB },
	{ 0x700004, 0x700005, SWITCHES, JMPR }, { 0x700006, 0x700007, SWITCHES, IN1 }, { 0x700008, 0x700009, SWITCHES, IN2 },
	{ 0x70000A, 0x70000B, SWITCHES, SYS }, { 0x700010, 0x700011, OKI, 0 }, { 0x700014, 0x700017, CHIP, 0 }, { 0x70001E, 0x70001F, COINS, 0 }, { 0 },
};
static const struct Place snowbro2Places[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 }, { 0x500000, 0x500003, CHIP, 0 },
	{ 0x600000, 0x600001, OKI, 0 }, { 0x700000, 0x700001, SWITCHES, JMPR }, { 0x700004, 0x700005, SWITCHES, DSWA }, { 0x700008, 0x700009, SWITCHES, DSWB },
	{ 0x70000C, 0x70000D, SWITCHES, IN1 }, { 0x700010, 0x700011, SWITCHES, IN2 }, { 0x700014, 0x700015, SWITCHES, IN3 },
	{ 0x700018, 0x700019, SWITCHES, IN4 }, { 0x70001C, 0x70001D, SWITCHES, SYS }, { 0x700030, 0x700031, OKI_BANK, 1 }, { 0x700034, 0x700035, COINS, 0 }, { 0 },
};
static const struct Place enmadaioPlaces[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x200000, 0x20000F, VIDEO, 0 }, { 0x300000, 0x300FFF, PALETTE, 0 }, { 0x400000, 0x400003, CHIP, 0 },
	{ 0x500000, 0x500001, OKI, 0 }, { 0x700000, 0x700001, BEAM, 0 }, { 0x700004, 0x700005, SWITCHES, DSWA }, { 0x70000C, 0x70000D, SWITCHES, MISC2 },
	{ 0x700010, 0x700011, SWITCHES, MISC3 }, { 0x700014, 0x700015, SWITCHES, MISC4 }, { 0x700018, 0x700019, SWITCHES, SYS },
	{ 0x70001C, 0x70001D, SWITCHES, UNK }, { 0x700020, 0x700021, OKI_BANKS, 0x60 }, { 0 },
};
static const struct Place kbash2Places[] = {
	{ 0x100000, 0x104FFF, RAM, 0 }, { 0x200004, 0x200005, SWITCHES, DSWA }, { 0x200008, 0x200009, SWITCHES, DSWB }, { 0x20000C, 0x20000D, SWITCHES, JMPR },
	{ 0x200010, 0x200011, SWITCHES, IN1 }, { 0x200014, 0x200015, SWITCHES, IN2 }, { 0x200018, 0x200019, SWITCHES, SYS }, { 0x200020, 0x200021, OKI, 1 },
	{ 0x200024, 0x200025, OKI, 0 }, { 0x200028, 0x200029, OKI_BANK, 1 }, { 0x20002C, 0x20002D, BEAM, 0 }, { 0x300000, 0x30000F, VIDEO, 0 },
	{ 0x400000, 0x400FFF, PALETTE, 0 }, { 0 },
};
static const struct Place kbashPlaces[] = {
	{ 0x100000, 0x103FFF, RAM, 0 }, { 0x200000, 0x200FFF, SHARED, 0 }, { 0x208010, 0x208011, SWITCHES, IN1 }, { 0x208014, 0x208015, SWITCHES, IN2 },
	{ 0x208018, 0x208019, SWITCHES, SYS }, { 0x20801C, 0x20801D, COINS, 0 }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 },
	{ 0x700000, 0x700001, BEAM, 0 }, { 0 },
};
static const struct Place batsugunPlaces[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x200010, 0x200011, SWITCHES, IN1 }, { 0x200014, 0x200015, SWITCHES, IN2 }, { 0x200018, 0x200019, SWITCHES, SYS },
	{ 0x20001C, 0x20001D, COINS_RUN, 0x20 }, { 0x210000, 0x21FFFF, SHARED, 0 }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 },
	{ 0x500000, 0x50000F, VIDEO, 1 }, { 0x700000, 0x700001, BEAM, 0 }, { 0 },
};
static const struct Place dogyuunPlaces[] = {
	{ 0x100000, 0x103FFF, RAM, 0 }, { 0x200010, 0x200011, SWITCHES, IN1 }, { 0x200014, 0x200015, SWITCHES, IN2 }, { 0x200018, 0x200019, SWITCHES, SYS },
	{ 0x20001C, 0x20001D, COINS_RUN, 0x20 }, { 0x210000, 0x21FFFF, SHARED, 0 }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 },
	{ 0x500000, 0x50000F, VIDEO, 1 }, { 0x700000, 0x700001, BEAM, 0 }, { 0 },
};
static const struct Place dogyuuntoPlaces[] = {
	{ 0x100000, 0x103FFF, RAM, 0 }, { 0x218000, 0x218FFF, SHARED, 0 }, { 0x21C01C, 0x21C01D, COINS_RUN, 0x10 }, { 0x21C020, 0x21C021, SWITCHES, IN1 },
	{ 0x21C024, 0x21C025, SWITCHES, IN2 }, { 0x21C028, 0x21C029, SWITCHES, SYS }, { 0x21C02C, 0x21C02D, SWITCHES, DSWA }, { 0x21C030, 0x21C031, SWITCHES, DSWB },
	{ 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 }, { 0x500000, 0x50000F, VIDEO, 1 }, { 0x700000, 0x700001, BEAM, 0 }, { 0 },
};
static const struct Place vfivePlaces[] = {
	{ 0x100000, 0x103FFF, RAM, 0 }, { 0x200010, 0x200011, SWITCHES, IN1 }, { 0x200014, 0x200015, SWITCHES, IN2 }, { 0x200018, 0x200019, SWITCHES, SYS },
	{ 0x20001C, 0x20001D, COINS_RUN, 0x10 }, { 0x210000, 0x21FFFF, SHARED, 0 }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 },
	{ 0x700000, 0x700001, BEAM, 0 }, { 0 },
};
static const struct Place fixeightPlaces[] = {
	{ 0x100000, 0x103FFF, RAM, 0 }, { 0x200000, 0x200001, SWITCHES, IN1 }, { 0x200004, 0x200005, SWITCHES, IN2 }, { 0x200008, 0x200009, SWITCHES, IN3 },
	{ 0x200010, 0x200011, SWITCHES, SYS }, { 0x20001C, 0x20001D, COINS, 0 }, { 0x280000, 0x28FFFF, SHARED, 0 }, { 0x300000, 0x30000F, VIDEO, 0 },
	{ 0x400000, 0x400FFF, PALETTE, 0 }, { 0x500000, 0x503FFF, TEXT, 0 }, { 0x600000, 0x60FFFF, CHARACTERS, 0 }, { 0x700000, 0x700001, RUN, 0x08 },
	{ 0x800000, 0x800001, BEAM, 0 }, { 0 },
};
static const struct Place pipibibsPlaces[] = {
	{ 0x080000, 0x082FFF, RAM, 0 }, { 0x0C0000, 0x0C0FFF, PALETTE, 0 }, { 0x140000, 0x14000F, VIDEO, 0 }, { 0x190000, 0x190FFF, SHARED, 0 },
	{ 0x19C01C, 0x19C01D, COINS, 0 }, { 0x19C020, 0x19C021, SWITCHES, DSWA }, { 0x19C024, 0x19C025, SWITCHES, DSWB }, { 0x19C028, 0x19C029, SWITCHES, JMPR },
	{ 0x19C02C, 0x19C02D, SWITCHES, SYS }, { 0x19C030, 0x19C031, SWITCHES, IN1 }, { 0x19C034, 0x19C035, SWITCHES, IN2 }, { 0 },
};
#define RAIZING_PLACES(coins) { 0x100000, 0x10FFFF, RAM, 0 }, { 0x218000, 0x21BFFF, SHARED, 0 }, { 0x21C01C, 0x21C01D, coins, 0x10 }, \
	{ 0x21C020, 0x21C021, SWITCHES, IN1 }, { 0x21C024, 0x21C025, SWITCHES, IN2 }, { 0x21C028, 0x21C029, SWITCHES, SYS }, \
	{ 0x21C02C, 0x21C02D, SWITCHES, DSWA }, { 0x21C030, 0x21C031, SWITCHES, DSWB }, { 0x21C034, 0x21C035, SWITCHES, JMPR }, \
	{ 0x21C03C, 0x21C03D, BEAM, 0 }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 }, { 0x500000, 0x503FFF, TEXT, 0 }
static const struct Place mahoudaiPlaces[] = { RAIZING_PLACES(COINS), { 0x401000, 0x401FFF, RAM, 0x10 }, { 0 } };
static const struct Place shippumdPlaces[] = { RAIZING_PLACES(COINS_BANK), { 0x401000, 0x401FFF, RAM, 0x10 }, { 0 } };
static const struct Place bgareggaPlaces[] = { RAIZING_PLACES(COINS), { 0x600000, 0x600001, LATCH, 0 }, { 0 } };
static const struct Place batriderPlaces[] = {
	{ 0x200000, 0x20FFFF, RAM, 0 }, { 0x300000, 0x37FFFF, SOUND_ROM, 0 }, { 0x400000, 0x40000F, VIDEO_BACK, 0 }, { 0x500000, 0x500001, SWITCHES, IN },
	{ 0x500002, 0x500003, SWITCHES, SYS_DSW }, { 0x500004, 0x500005, SWITCHES, DSW }, { 0x500006, 0x500007, BEAM, 0 }, { 0x500008, 0x500009, REPLY, 0 },
	{ 0x50000A, 0x50000B, REPLY, 1 }, { 0x50000C, 0x50000D, PAUSE, 0 }, { 0x500010, 0x500011, COINS, 0 }, { 0x500020, 0x500021, LATCH, 0 },
	{ 0x500022, 0x500023, LATCH, 1 }, { 0x500026, 0x500027, DONE, 0 }, { 0x500060, 0x500061, PAUSE, 0 }, { 0x500080, 0x500081, CHARACTERS_COPY, 0 },
	{ 0x500082, 0x500083, TEXT_COPY, 0 }, { 0x5000C0, 0x5000CF, OBJECT_BANKS, 0 }, { 0 },
};

static const struct Place bbakraidPlaces[] = {
	{ 0x200000, 0x20FFFF, RAM, 0 }, { 0x300000, 0x33FFFF, SOUND_ROM, 0 }, { 0x400000, 0x40000F, VIDEO_BACK, 0 }, { 0x500000, 0x500001, SWITCHES, IN },
	{ 0x500002, 0x500003, SWITCHES, SYS_DSW }, { 0x500004, 0x500005, SWITCHES, DSW }, { 0x500006, 0x500007, BEAM, 0 }, { 0x500008, 0x500009, COINS, 0 },
	{ 0x500010, 0x500011, REPLY, 0 }, { 0x500012, 0x500013, REPLY, 1 }, { 0x500014, 0x500015, LATCH, 0 }, { 0x500016, 0x500017, LATCH, 1 },
	{ 0x500018, 0x500019, SAVED, 0 }, { 0x50001C, 0x50001D, DONE, 0 }, { 0x50001E, 0x50001F, SAVED, 0 }, { 0x500080, 0x500081, CHARACTERS_COPY, 0 },
	{ 0x500082, 0x500083, TEXT_COPY, 0 }, { 0x5000C0, 0x5000CF, OBJECT_BANKS, 0 }, { 0 },
};
static const struct Place tekipakiPlaces[] = {
	{ 0x080000, 0x082FFF, RAM, 0 }, { 0x0C0000, 0x0C0FFF, PALETTE, 0 }, { 0x140000, 0x14000F, VIDEO, 0 }, { 0x180000, 0x180001, SWITCHES, DSWA },
	{ 0x180010, 0x180011, SWITCHES, DSWB }, { 0x180020, 0x180021, SWITCHES, SYS }, { 0x180030, 0x180031, SWITCHES_TAKEN, JMPR },
	{ 0x180040, 0x180041, COINS, 0 }, { 0x180050, 0x180051, SWITCHES, IN1 }, { 0x180060, 0x180061, SWITCHES, IN2 }, { 0x180070, 0x180071, LATCH, 0 }, { 0 },
};
static const struct Place ghoxPlaces[] = {
	{ 0x080000, 0x083FFF, RAM, 0 }, { 0x040000, 0x040001, TURNED, 1 }, { 0x0C0000, 0x0C0FFF, PALETTE, 0 }, { 0x100000, 0x100001, TURNED, 0 },
	{ 0x140000, 0x14000F, VIDEO, 0 }, { 0x180000, 0x180FFF, SHARED, 0 }, { 0x181000, 0x181001, COINS, 0 }, { 0x18100C, 0x18100D, SWITCHES, JMPR }, { 0 },
};

// Copies, some of them without a GP9001. (Where their pictures are is as MAME's authors found it by eye.)
static const struct Place batsugunblPlaces[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x200004, 0x200005, OKI_LAST, 0 }, { 0x200008, 0x200009, OKI, 0 }, { 0x200010, 0x200011, SWITCHES, IN1 },
	{ 0x200014, 0x200015, SWITCHES, IN2 }, { 0x200018, 0x200019, SWITCHES, SYS }, { 0x21F004, 0x21F005, SWITCHES, DSWA }, { 0x21F006, 0x21F007, SWITCHES, DSWB },
	{ 0x21F008, 0x21F009, SWITCHES, JMPR }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 }, { 0x500000, 0x50000F, VIDEO, 1 },
	{ 0x700000, 0x700001, BEAM, 0 }, { 0 },
};
static const struct Place fixeightblPlaces[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x200000, 0x200001, SWITCHES, IN1 }, { 0x200004, 0x200005, SWITCHES, IN2 }, { 0x200008, 0x200009, SWITCHES, IN3 },
	{ 0x20000C, 0x20000D, SWITCHES, DSWB }, { 0x200010, 0x200011, SWITCHES, SYS }, { 0x200014, 0x200015, OKI_LAST, 0 }, { 0x200018, 0x200019, OKI, 0 },
	{ 0x20001C, 0x20001D, SWITCHES, DSWA }, { 0x300000, 0x30000F, VIDEO, 0 }, { 0x400000, 0x400FFF, PALETTE, 0 }, { 0x500000, 0x501FFF, TEXT, 0 },
	{ 0x700000, 0x700001, BEAM, 0 }, { 0x800000, 0x87FFFF, PROGRAM, 0x80 }, { 0 },
};
static const struct Place pipibibsblPlaces[] = {
	{ 0x080000, 0x082FFF, RAM, 0 }, { 0x083000, 0x0837FF, LIST, 0 }, { 0x083800, 0x083FFF, SPARE_PART, 0 }, { 0x084000, 0x087FFF, SPARE, 1 },
	{ 0x0C0000, 0x0C0FFF, PALETTE, 0 }, { 0x120000, 0x120FFF, SPARE, 5 }, { 0x180000, 0x182FFF, MAPS, 0 }, { 0x188000, 0x18800F, SCROLLS, 0 },
	{ 0x190002, 0x190003, SHARED_FIRST, 0 }, { 0x190010, 0x190011, SHARED_FIRST, 0 }, { 0x19C01C, 0x19C01D, COINS, 0 }, { 0x19C020, 0x19C021, SWITCHES, DSWA },
	{ 0x19C024, 0x19C025, SWITCHES, DSWB }, { 0x19C028, 0x19C029, SWITCHES, JMPR }, { 0x19C02C, 0x19C02D, SWITCHES, SYS }, { 0x19C030, 0x19C031, SWITCHES, IN1 },
	{ 0x19C034, 0x19C035, SWITCHES, IN2 }, { 0 },
};
static const struct Place snowbro2b3Places[] = {
	{ 0x100000, 0x10FFFF, RAM, 0 }, { 0x404000, 0x404FFF, PALETTE, 0 }, { 0x500000, 0x500003, CHIP, 0 }, { 0x600000, 0x600001, OKI, 0 },
	{ 0x700004, 0x700005, SWITCHES, DSWA }, { 0x700008, 0x700009, SWITCHES, DSWB }, { 0x70000C, 0x70000D, SWITCHES, IN1 }, { 0x700010, 0x700011, SWITCHES, IN2 },
	{ 0x700014, 0x700015, SWITCHES, IN3 }, { 0x700018, 0x700019, SWITCHES, IN4 }, { 0x700034, 0x700035, COINS, 0 }, { 0x700040, 0x700041, OKI_BANK, 1 },
	{ 0xFF0000, 0xFF2FFF, MAPS, 0 }, { 0xFF3000, 0xFF37FF, LIST, 0 }, { 0xFF8000, 0xFF800F, SCROLLS, 0 }, { 0 },
};

#define FM_8TH(gain) .chip = TP2_2151, .chipHertz = TP2_HERTZ / 8, .chipGain = (gain)
#define WITH_V25(where, clock, key, t, zero) .side = (where), .hertz = (clock), .opcodes = (key), .switches = { (t), (zero), "JMPR" }
static const struct Machine machines[] = {
	{ .name = "truxton2", .hertz = 16000000, .level = 2, .text = TEXT_WORDS, .textAcross = 0x1D5, .textTurned = 0x16A, .places = truxton2Places,
		.sound = { FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 4000000, .okiGain = 0.5 } },
	{ .name = "snowbro2", .hertz = 16000000, .level = 4, .places = snowbro2Places,
		.sound = { FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 4000000, .okiGain = 0.5 } },
	{ .name = "enmadaio", .hertz = 10000000, .level = 4, .places = enmadaioPlaces,
		.sound = { FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 4000000, .okiGain = 0.5 } },
	{ .name = "kbash2", .hertz = 16000000, .level = 4, .places = kbash2Places,
		.sound = { .oki = { "oki", "musicoki" }, .okiHertz = 1000000, .okiFast = { true, true }, .okiGain = 0.5 } },
	{ .name = "kbash", .hertz = 16000000, .level = 4, .places = kbashPlaces,
		.sound = { WITH_V25(TP2_KBASH, 16000000, tp2Nitro, "DSWA", "DSWB"), FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 1000000, .okiFast = { true }, .okiGain = 0.5 } },
	{ .name = "batsugun", .hertz = 16000000, .level = 4, .pair = BY_COLOR, .places = batsugunPlaces,
		.sound = { WITH_V25(TP2_BATSUGUN, 16000000, NULL, "DSWA", "DSWB"), FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 4000000, .okiGain = 0.5 } },
	{ .name = "dogyuun", .hertz = 12500000, .level = 4, .pair = OVER, .places = dogyuunPlaces,
		.sound = { WITH_V25(TP2_BATSUGUN, 12500000, tp2Nitro, "DSWB", "DSWA"), FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 1041667, .okiFast = { true }, .okiGain = 0.5 } },
	{ .name = "dogyuunto", .hertz = 12000000, .level = 4, .pair = OVER, .places = dogyuuntoPlaces,
		.sound = { .side = TP2_DOGYUUNTO, .hertz = TP2_HERTZ / 8, FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 1056000, .okiFast = { true }, .okiGain = 0.5 } },
	{ .name = "vfive", .hertz = 10000000, .level = 4, .places = vfivePlaces,
		.sound = { WITH_V25(TP2_BATSUGUN, 10000000, tp2Nitro, "DSWA", "DSWB"), FM_8TH(0.5) } },
	{ .name = "fixeight", .hertz = 16000000, .level = 4, .text = TEXT_WORDS, .textAcross = 0x1D5, .textTurned = 0x16A, .places = fixeightPlaces,
		.sound = { .side = TP2_FIXEIGHT, .hertz = 16000000, .opcodes = tp2Turbo, FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 1000000, .okiFast = { true }, .okiGain = 0.5 } },
	{ .name = "pipibibs", .hertz = 10000000, .level = 4, .places = pipibibsPlaces,
		.sound = { .side = TP2_PIPIBIBS, .hertz = TP2_HERTZ / 8, .chip = TP2_3812, .chipHertz = TP2_HERTZ / 8, .chipGain = 1.0 } },
	{ .name = "mahoudai", .hertz = 16000000, .level = 4, .text = TEXT_ROM, .textAcross = 0x1D4, .textTurned = 0x16B, .places = mahoudaiPlaces,
		.sound = { .side = TP2_MAHOUDAI, .hertz = 4000000, FM_8TH(0.35), .oki = { "oki1" }, .okiHertz = 1000000, .okiFast = { true }, .okiGain = 0.5 } },
	{ .name = "shippumd", .hertz = 16000000, .level = 4, .text = TEXT_ROM, .textAcross = 0x1D4, .textTurned = 0x16B, .places = shippumdPlaces,
		.sound = { .side = TP2_MAHOUDAI, .hertz = 4000000, FM_8TH(0.35), .oki = { "oki1" }, .okiHertz = 1000000, .okiFast = { true }, .okiGain = 0.5 } },
	{ .name = "bgaregga", .hertz = 16000000, .level = 4, .text = TEXT_ROM, .textAcross = 0x1D4, .textTurned = 0x16B, .places = bgareggaPlaces,
		.sound = { .side = TP2_BGAREGGA, .hertz = 4000000, .chip = TP2_2151, .chipHertz = 4000000, .chipGain = 0.3, .oki = { "oki1" }, .okiHertz = 2000000,
			.okiFast = { true }, .okiGain = 0.6, .parts = TP2_QUARTERS } },
	{ .name = "bgareggabl", .hertz = 16000000, .level = 4, .text = TEXT_ROM, .textAcross = 4, .textPlain = true, .places = bgareggaPlaces,
		.sound = { .side = TP2_BGAREGGA, .hertz = 4000000, .chip = TP2_2151, .chipHertz = 4000000, .chipGain = 0.3, .oki = { "oki1" }, .okiHertz = 2000000,
			.okiFast = { true }, .okiGain = 0.6, .parts = TP2_QUARTERS } },
	{ .name = "batrider", .hertz = 16000000, .level = 2, .soundLevel = 4, .text = TEXT_BYTES, .textAcross = 0x1D4, .textTurned = 0x16B, .live = true,
		.places = batriderPlaces,
		.sound = { .side = TP2_BATRIDER, .hertz = 5333333, .chip = TP2_2151, .chipHertz = 4000000, .chipGain = 0.25, .oki = { "oki1", "oki2" }, .okiHertz = 3200000,
			.okiFast = { true, false }, .okiGain = 0.5, .parts = TP2_QUARTERS } },
	{ .name = "bbakraid", .hertz = 16000000, .level = 1, .soundLevel = 2, .text = TEXT_BYTES, .textAcross = 0x1D4, .textTurned = 0x16B, .live = true,
		.places = bbakraidPlaces, .sound = { .side = TP2_BBAKRAID, .hertz = 5333333, .chip = TP2_280B, .chipHertz = 16934400, .chipGain = 1.0 } },
	{ .name = "tekipaki", .hertz = 10000000, .level = 4, .places = tekipakiPlaces,
		.sound = { .side = TP2_TEKIPAKI, .hertz = 5000000, .chip = TP2_3812, .chipHertz = TP2_HERTZ / 8, .chipGain = 1.0 } },
	{ .name = "ghox", .hertz = 10000000, .level = 4, .places = ghoxPlaces,
		.sound = { .side = TP2_GHOX, .hertz = 5000000, FM_8TH(0.5), .switches = { "DSWA", "DSWB", "SYS" } } },
	{ .name = "batsugunbl", .hertz = 16000000, .level = 2, .taken = true, .pair = BY_COLOR, .places = batsugunblPlaces,
		.moved = { { 0x1D6, 0x1EF, 0x1D8, 0x1EF, 0x1DA, 0x1EF, 0x203, 0x1F6 }, { 0x1D1, 0x1F6, 0x1D3, 0x1F6, 0x1DA, 0x1EF, 0x205, 0x201 } },
		.sound = { .oki = { "oki" }, .okiHertz = 4000000, .okiGain = 0.5, .parts = TP2_LAST } },
	{ .name = "fixeightbl", .hertz = 10000000, .level = 2, .taken = true, .text = TEXT_ROM, .textPlain = true, .places = fixeightblPlaces,
		.moved = { { -26, -15, -22, -15, -18, -15, 0x1D4, 0x1F7 } }, .sound = { .oki = { "oki" }, .okiHertz = 875000, .okiGain = 1.0, .parts = TP2_LAST } },
	{ .name = "pipibibsbl", .hertz = 12000000, .level = 4, .taken = true, .places = pipibibsblPlaces,  // (450 dots a line, of 28.322 MHz / 4)
		.moved = { { -0x1F, 0x1EF, -0x1D, 0x1EF, -0x1B, 0x1EF, 0x1D4, 0x1F7 } },
		.sound = { .ticks = 27189120, .side = TP2_PIPIBIBS, .hertz = 6000000, .chip = TP2_3812, .chipHertz = 3540250, .chipGain = 1.0 } },
	{ .name = "snowbro2b3", .hertz = 16000000, .level = 2, .taken = true, .atBlank = true, .places = snowbro2b3Places,
		.moved = { { -0x2E, 0x1F0, -0x2E, 0x1EE, -0x2E, 0x1EF, 0x1E9, 0x1EF } }, .sound = { FM_8TH(0.5), .oki = { "oki" }, .okiHertz = 4000000, .okiGain = 0.5 } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Gp9001 video[2];
	uint16_t ram[0x8800];        // (the last 4 KiB: some of raizing's that nothing uses)
	uint16_t color[COLORS];
	uint16_t text[0x2000];       // the map of 64 x 32 places, which of its lines each line shows, and how far each of its lines is moved
	uint16_t characters[0x8000];
	uint8_t objectBank[8];
	uint8_t late, soundAsks;
	uint8_t turned[2];           // where ghox's two knobs were when they were last looked at
	uint8_t spare[4];
} board;
static struct Eeprom66 eeprom;       // (fixeight's is a 93C46, bbakraid's a 93C66)
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct Gp9001Rom rom[2];
	const uint8_t* letters;                 // the characters' ROM
	uint8_t places[ARC_68K_PAGES];          // for each 4 KiB, the first of the machine's places there, from 1
	unsigned drawn;                         // the lines of this picture that are
} hw;
static struct Arc68kBus bus;
static struct Gp9001Plane sprites[2];
static uint16_t picture[GP9001_HEIGHT][GP9001_BESIDE + GP9001_WIDTH + GP9001_BESIDE];

// --- The picture ---

// The dots of a line of a character, the leftmost in the lowest four bits
static uint32_t letterLine(unsigned letter, unsigned y) {
	if (hw.machine->text == TEXT_ROM) {
		return dotsInOrder(&hw.letters[letter * 32 + y * 4]);
	}
	uint8_t pairs[4];
	for (unsigned i = 0; i < 4; i++) {
		pairs[i] = (uint8_t) (hw.machine->text == TEXT_WORDS ? board.characters[letter * 32 + y * 4 + i] : board.characters[letter * 16 + y * 2 + i / 2] >> (i & 1 ? 8 : 0));
	}
	return dotsInOrder(pairs);
}

// (`to` has GP9001_BESIDE dots more at both ends)
static void textLine(unsigned y, uint16_t* to) {
	const struct Machine* const m = hw.machine;
	uint16_t const select = m->textPlain ? (uint16_t) (0x8000 | y) : board.text[TEXT_ROWS + y];
	// (MAME has the first line's word turn all of them.)
	bool const turned = !((arcMameLike && !m->textPlain ? board.text[TEXT_ROWS] : select) & 0x8000);
	unsigned const row = select & 0xFF, shift = board.text[TEXT_SHIFTS + row];
	unsigned x = turned ? shift - m->textTurned : shift - m->textAcross;  // (turned, it is the last dot of the line that comes first)
	uint16_t* at = to + (turned ? GP9001_BESIDE + GP9001_WIDTH - 8 + (x & 7) : GP9001_BESIDE - (x & 7));
	for (unsigned i = 0; i <= GP9001_WIDTH / 8; i++, x += 8, at += turned ? -8 : 8) {
		uint16_t const place = board.text[(row >> 3) * 64 + (x >> 3 & 63)];
		uint32_t const line = letterLine(place & 0x3FF, row & 7);
		if (line) {
			Dots const dots = dotsOf(line, turned);
			dotsStore(at, dotsPick((Dots) (dots != 0), dots | (uint16_t) (TEXT_PENS | place >> 10 << 4), dotsLoad(at)));
		}
	}
}

// Two GP9001s: the second's dots are seen where the first has none, or on some boards where its pen's upper bits are the lower ones
static void pairLine(const uint16_t other[GP9001_WIDTH], uint16_t to[GP9001_WIDTH]) {
	bool const byColor = hw.machine->pair == BY_COLOR;
	for (unsigned x = 0; x < GP9001_WIDTH; x += 8) {
		Dots const first = dotsLoad(to + x), second = dotsLoad(other + x);
		Dots under = (Dots) ((first & 15) == 0);
		if (byColor) {
			under |= (Dots) ((first & 0x780) > (second & 0x780));
		}
		dotsStore(to + x, dotsPick(under & (Dots) ((second & 15) != 0), second, first));
	}
}

// Draws the picture's lines up to one that isn't among them.
static void drawTo(unsigned end) {
	for (; hw.drawn < end && hw.drawn < GP9001_HEIGHT; hw.drawn++) {  // (an instruction may write a little past the frame's end)
		uint16_t* const to = picture[hw.drawn] + GP9001_BESIDE;
		gp9001Line(&board.video[0], &hw.rom[0], &sprites[0], hw.drawn, to);
		if (hw.machine->pair != SINGLE) {
			uint16_t other[GP9001_WIDTH];
			gp9001Line(&board.video[1], &hw.rom[1], &sprites[1], hw.drawn, other);
			pairLine(other, to);
		}
		for (unsigned x = 0; x < GP9001_WIDTH; x += 8) {
			dotsStore(to + x, dotsLoad(to + x) & (GP9001_PENS - 1));
		}
		if (hw.machine->text) {
			textLine(hw.drawn, picture[hw.drawn]);
		}
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t shown[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.color[i];
		shown[i] = five(c) << 16 | five(c >> 5) << 8 | five(c >> 10);
	}
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < GP9001_HEIGHT; y++) {
		for (unsigned x = 0; x < GP9001_WIDTH; x++) {
			*to++ = shown[picture[y][GP9001_BESIDE + x]];
		}
	}
}

// --- The 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// For the place of the beam, which MAME rounds to the nearest dot
static uint64_t beamTicks(void) {
	return nowTicks() + (arcMameLike ? TICKS_DOT / 2 : 0);
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks / (TP2_HERTZ / 1000000));
}

static void interrupts(void) {
	int const video = board.video[0].asks ? hw.machine->level : 0, sound = board.soundAsks ? hw.machine->soundLevel : 0;
	arc68kIrq(&board.cpu, video > sound ? video : sound);
}

static void acknowledge(int level) {
	if (hw.machine->taken && level == hw.machine->level) {
		board.video[0].asks = 0;
		interrupts();
	}
}

// The line the beam is on, by MAME's count: a frame starts with the blank, which is where the GP9001 asks for its interrupt.
static unsigned lineAt(uint64_t ticks) {
	return (unsigned) ((arcMameLike ? MAME_BLANK : GP9001_BLANK) + ticks / TICKS_LINE) % GP9001_LINES;
}

void tp2Coins(uint8_t data) {
	arcCoinLocks(3, data & 15 ? (uint8_t) ~data >> 2 : 3);  // (bits 0 and 1 are the counters')
}

void tp2Asks(void) {
	board.soundAsks = 1;
	interrupts();
}

void tp2Pins(uint64_t ticks, uint8_t data) {
	eepromSet(&eeprom.chip, data & 0x10, data & 0x20, data & 0x40, microseconds(ticks));
}

uint8_t tp2PinsRead(uint64_t ticks) {
	return (uint8_t) (eepromOut(&eeprom.chip, microseconds(ticks)) << 7);
}

static const struct Place* placeOf(uint32_t address) {
	unsigned const first = hw.places[address >> ARC_68K_PAGE & (ARC_68K_PAGES - 1)];
	for (const struct Place* p = hw.machine->places + first - 1; first && p->last && p->first <= address; p++) {
		if (address <= p->last) {
			return p;
		}
	}
	return NULL;
}

// How far a knob was turned since it was last looked at
static uint16_t turned(unsigned n) {
	uint8_t const now = (uint8_t) *hw.port[PAD1 + n];
	int8_t const by = (int8_t) (now - board.turned[n]);
	board.turned[n] = now;
	return (uint16_t) by;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	bool const low = mask & 0xFF;
	if (!p) {
		return 0;
	}
	unsigned const at = (address - p->first) >> 1;
	switch (p->kind) {
	case VIDEO:
		return gp9001Read(&board.video[p->n], at >> 1, lineAt(beamTicks()));
	case VIDEO_BACK:
		return gp9001Read(&board.video[p->n], 3 - (at >> 1), lineAt(beamTicks()));
	case BEAM:
		return gp9001Beam(lineAt(beamTicks()), (unsigned) (beamTicks() % TICKS_LINE) / TICKS_DOT);
	case SWITCHES:
		return (uint16_t) *hw.port[p->n];
	case CHIP:
		return low ? tp2ChipRead(nowTicks(), at & 1) : 0;
	case OKI:
		return low ? tp2OkiRead(nowTicks(), p->n) : 0;
	case SHARED:
		return low ? tp2SharedRead(nowTicks(), at) : 0;
	case REPLY:
		return low ? tp2LatchRead(nowTicks(), p->n) : 0;
	case SWITCHES_TAKEN:
		return (uint16_t) ((*hw.port[p->n] & ~0x10u) | (tp2LatchWaits(nowTicks()) ? 0 : 0x10));
	case TURNED:
		return turned(p->n);
	case SAVED:
		return address < 0x50001E ? (uint16_t) (eepromOut(&eeprom.chip, microseconds(nowTicks())) << 4 | tp2SoundPaused()) : 0;
	case PAUSE:
		return address < 0x500060 && tp2SoundPaused();
	case SOUND_ROM:
		return tp2SoundRom(at);
	case LIST:
		return board.video[0].list[at];
	case SPARE_PART:
		return board.characters[at];
	case SHARED_FIRST:
		return low ? tp2SharedRead(nowTicks(), 0) : 0;
	default:
		return 0;
	}
}

static void videoWrite(struct Gp9001* v, enum Gp9001Port port, uint16_t data, uint16_t mask) {
	if (!arcMameLike && gp9001Shows(v, port)) {
		uint64_t const line = nowTicks() / TICKS_LINE;
		if (line >= BLANK_LINES) {
			drawTo((unsigned) line + 1 - BLANK_LINES);
		}
	}
	gp9001Write(v, port, data, mask);
	if (port == GP9001_VALUE) {
		interrupts();
	}
}

// The parts of 8 bits, on the lower half of the bus
static void byteWrite(const struct Place* p, unsigned at, uint8_t data) {
	uint64_t const now = nowTicks();
	switch (p->kind) {
	case COINS:
		tp2Coins(data);
		break;
	case COINS_RUN:
		tp2Coins((uint8_t) (data & ~p->n));
		tp2SoundHold(now, !(data & p->n));
		break;
	case COINS_BANK:
		tp2Coins((uint8_t) (data & ~p->n));
		tp2OkiBank(now, 0, (data & p->n) != 0);
		break;
	case RUN:
		tp2SoundHold(now, !(data & p->n));
		break;
	case CHIP:
		tp2ChipWrite(now, at & 1, data);
		break;
	case OKI:
		tp2OkiWrite(now, p->n, data);
		break;
	case OKI_BANK:
		tp2OkiBank(now, 0, data & p->n);
		break;
	case SHARED:
		tp2SharedWrite(now, at, data);
		break;
	case LATCH:
		tp2LatchWrite(now, p->n, data);
		break;
	case PAUSE:
		tp2SoundPause(now, data & 1);
		break;
	case SAVED:
		if (p->first == 0x50001E) {
			eepromSet(&eeprom.chip, data & 1, data & 8, data & 4, microseconds(now));
			tp2SoundPause(now, data & 0x10);
		}
		break;
	case OBJECT_BANKS:
		board.objectBank[at] = data & 15;
		break;
	case OKI_LAST:
		if ((data & 7) < 5) {
			tp2OkiBank(now, 0, data & 7);
		}
		break;
	case SHARED_FIRST:
		tp2SharedWrite(now, 0, data);
		break;
	default:
		break;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	if (!p) {
		return;
	}
	unsigned const at = (address - p->first) >> 1;
	if (p->kind == VIDEO) {
		videoWrite(&board.video[p->n], at >> 1, data, mask);
	} else if (p->kind == VIDEO_BACK) {
		videoWrite(&board.video[p->n], 3 - (at >> 1), data, mask);
	} else if (p->kind == OKI_BANKS) {
		data &= mask;
		if (data < p->n) {
			tp2OkiBank(nowTicks(), 0, (uint8_t) data);
		}
	} else if (p->kind == LIST || p->kind == SPARE_PART) {
		uint16_t* const to = p->kind == LIST ? &board.video[0].list[at] : &board.characters[at];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else if (p->kind == SCROLLS) {
		board.video[0].scroll[at] = mask == 0xFFFF ? data : board.video[0].scroll[at];
	} else if (p->kind == DONE) {
		tp2SoundTo(nowTicks());
		board.soundAsks = 0;
		interrupts();
	} else if (p->kind == CHARACTERS_COPY) {
		memcpy(board.characters, board.ram, 0x8000);
	} else if (p->kind == TEXT_COPY) {  // the map, the colors, and 256 lines' choices and shifts
		memcpy(board.text, board.ram, 0x2000);
		memcpy(board.color, board.ram + 0x1000, sizeof(board.color));
		memcpy(board.text + TEXT_ROWS, board.ram + 0x1800, 0x200);
		memcpy(board.text + TEXT_SHIFTS, board.ram + 0x1900, 0x200);
	} else if (mask & 0xFF) {
		byteWrite(p, at, (uint8_t) data);
	}
}

// The 68000's RESET instruction
static void resets(void) {
	uint64_t const now = nowTicks();
	enum Tp2Side const side = hw.machine->sound.side;
	if (side == TP2_BATSUGUN || side == TP2_FIXEIGHT || side == TP2_DOGYUUNTO) {
		tp2SoundHold(now, true);
		if (side != TP2_FIXEIGHT) {
			tp2Coins(0);
		}
	} else {
		tp2SoundReset(now);
	}
}

// --- Loading ---

static uint32_t ticksOfSecond(void) {
	return hw.machine->sound.ticks ? hw.machine->sound.ticks : TP2_HERTZ;
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = ticksOfSecond();
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.rest %= ticksOfSecond();
	clocksSet();
	gp9001Loaded(&board.video[0]);
	gp9001Loaded(&board.video[1]);
	eepromLoaded(&eeprom.chip);
	tp2SoundLoaded();
	for (unsigned i = 0; i < 8; i++) {
		board.objectBank[i] &= 15;
	}
	board.late &= 1, board.soundAsks &= 1;
	interrupts();
}

// The machine's memories where the 68000 has them, and where in its places each 4 KiB's begin
static void map(void) {
	for (const struct Place* p = hw.machine->places; p->last; p++) {
		uint8_t* const memory = p->kind == RAM ? (uint8_t*) board.ram + p->n * 0x1000u : p->kind == PALETTE ? (uint8_t*) board.color
			: p->kind == TEXT ? (uint8_t*) board.text : p->kind == CHARACTERS || p->kind == SPARE ? (uint8_t*) board.characters + p->n * 0x1000u
			: p->kind == MAPS ? (uint8_t*) board.video[0].maps : p->kind == PROGRAM ? arcMemory("maincpu")->data + p->n * 0x1000u : NULL;
		if (memory) {
			arc68kMap(&bus, p->first, p->last, memory, p->kind == PROGRAM ? NULL : memory);
			continue;
		}
		for (unsigned page = p->first >> ARC_68K_PAGE; page <= p->last >> ARC_68K_PAGE; page++) {
			hw.places[page] = hw.places[page] ? hw.places[page] : (uint8_t) (p - hw.machine->places + 1);
		}
	}
}

// pipibibsbl's program has the bits of each four words in another order
static void unscramble(uint16_t* words, size_t count) {
	static const uint8_t from[4][16] = {  // the highest bit first
		{ 1, 5, 6, 7, 8, 2, 0, 9, 14, 13, 4, 3, 15, 10, 11, 12 }, { 5, 3, 1, 15, 13, 11, 9, 0, 2, 4, 6, 8, 10, 12, 14, 7 },
		{ 12, 13, 14, 15, 8, 9, 10, 11, 3, 2, 1, 0, 7, 6, 5, 4 }, { 8, 9, 10, 11, 12, 13, 14, 15, 3, 2, 1, 0, 7, 6, 5, 4 },
	};
	for (size_t i = 0; i < count; i++) {
		unsigned out = 0;
		for (unsigned bit = 0; bit < 16; bit++) {
			out = out << 1 | (words[i] >> from[i & 3][bit] & 1u);
		}
		words[i] = (uint16_t) out;
	}
}

static bool memories(void) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const text = arcMemory("text");
	bool const pair = m->pair != SINGLE;
	struct ArcMemory *const first = arcMemory(pair ? "gp9001_0" : "gp9001"), *const second = arcMemory("gp9001_1");
	if (!program || !first || first->size < 0x10000 || (pair && (!second || second->size < 0x10000)) || (m->text == TEXT_ROM && (!text || text->size < 0x8000))) {
		return false;
	}
	gp9001Load(&hw.rom[0], first->data, first->size);
	if (pair) {
		gp9001Load(&hw.rom[1], second->data, second->size);
	}
	hw.rom[0].banks = m->live ? board.objectBank : NULL;
	hw.rom[0].moved = m->taken ? m->moved[0] : NULL, hw.rom[1].moved = m->taken ? m->moved[1] : NULL;
	hw.letters = text ? text->data : NULL;
	arcWordsToHost(program->data, program->size);
	if (!strcmp(arcGame.set->init, "pipibibsbl")) {
		unscramble((uint16_t*) program->data, program->size / 2);
	}
	arc68kMap(&bus, 0, program->size - 1, program->data, NULL);
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "JMPR", "IN1", "IN2", "IN3", "IN4", "SYS", "MISC2", "MISC3", "MISC4", "UNK", "IN", "SYS-DSW", "DSW",
		"PAD1", "PAD2" };
	memset(&hw, 0, sizeof(hw));
	memset(&bus, 0, sizeof(bus));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !memories()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (!tp2SoundLoad(&hw.machine->sound, problem, size)) {
		return false;
	}
	bus.readOther = readOther, bus.writeOther = writeOther, bus.resets = resets, bus.acknowledge = acknowledge;
	map();

	arcOutput.width = GP9001_WIDTH, arcOutput.height = GP9001_HEIGHT;
	arcOutput.frameRate = (double) ticksOfSecond() / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	enum Tp2Side const with = hw.machine->sound.side;
	const struct ArcMemory* const first = arcMemory("eeprom");
	size_t const kept = with == TP2_BBAKRAID ? EEPROM66_SIZE : with == TP2_FIXEIGHT ? sizeof(eeprom.chip.data) : 0;
	uint8_t* const data = (uint8_t*) &eeprom + offsetof(struct Eeprom, data);
	memset(data, 0xFF, EEPROM66_SIZE);
	if (first && first->size == kept) {
		memcpy(data, first->data, kept);
	}
	if (kept) {
		arcKept = (struct ArcKept) { data, kept };
	}
	uint32_t const at = hw.machine->places[0].first;  // (the work RAM comes first)
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), 0x10000, at };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video[0].maps, 0x3800, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video[1].maps, 0x3800, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.text, 0x3200, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.characters, sizeof(board.characters), 0 };
	arcWatched[6] = (struct ArcWork) { tp2Shared, sizeof(tp2Shared), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom.chip, offsetof(struct Eeprom, data), NULL);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	gp9001Power(&board.video[0]);
	gp9001Power(&board.video[1]);
	eepromPower(&eeprom.chip, hw.machine->sound.side == TP2_BBAKRAID ? EEPROM_66_BYTES : EEPROM_WORDS);
	tp2SoundPower();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

static void runTo(uint64_t from, uint64_t until) {
	// (A Z80 that interrupts the 68000 has to be close behind it.)
	uint64_t const turn = hw.machine->soundLevel ? TICKS_TURN : TICKS_FRAME;
	while (from < until) {
		from = from + turn < until ? from + turn : until;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, from));
		if (hw.machine->soundLevel) {
			tp2SoundTo(from);
		}
	}
}

// From one blank to the next. The GP9001 takes the list of sprites at its start, so that they are always those of a picture before. It is
// right where it asks for its interrupt; but MAME's blank comes ten lines after that, so that there it asks near the frame's end.
static void frame(void) {
	static uint16_t lists[2][GP9001_LIST];
	uint64_t const asks = arcMameLike && !hw.machine->atBlank ? (uint64_t) (GP9001_LINES + GP9001_BLANK - MAME_BLANK) * TICKS_LINE : 0;
	unsigned const videos = hw.machine->pair == SINGLE ? 1 : 2;
	clocksSet();
	hw.drawn = 0;
	for (unsigned n = 0; n < videos; n++) {
		if (board.late) {
			memset(lists[n], 0, sizeof(lists[n]));
		} else {
			memcpy(lists[n], board.video[n].list, sizeof(lists[n]));
		}
		if (!arcMameLike) {
			gp9001Sprites(&board.video[n], &hw.rom[n], lists[n], &sprites[n]);
		}
	}
	runTo(0, asks);
	if (!board.late) {
		board.video[0].asks = 1;
		interrupts();
	}
	board.late = 0;
	runTo(asks, TICKS_FRAME);
	for (unsigned n = 0; n < videos && arcMameLike; n++) {
		gp9001Sprites(&board.video[n], &hw.rom[n], hw.machine->live ? board.video[n].list : lists[n], &sprites[n]);
	}
	drawTo(GP9001_HEIGHT);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, tp2SoundFrame(TICKS_FRAME, sums));
	eepromFrame(&eeprom.chip, microseconds(TICKS_FRAME));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard tp2Board = { "Toaplan's boards with a GP9001", load, unload, power, frame, mode };
