/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/fcrash.cpp, capcom/cps1bl_5205.cpp and capcom/cps1bl_pic.cpp (BSD-3-Clause). */

// Other makers' copies of the CPS1 whose own parts stand in for Capcom's: a 68000, the CPS1's three maps of tiles out of the same graphics RAM, but
// objects from a list in the makers' own form, mostly in a RAM of its own; the registers in other places, some of them only as numbers that logic
// chips turn into what the CPS-B would have been told; and any of six kinds of sound. MAME has worked most of this out from the programs, not from
// the boards: what a register's number stands for, and how far the maps are beside the objects.
//
// The picture is made at once at the frame's end, from what the registers and the RAM hold then.

#include "cpscopy.h"
#include "capsound.h"
#include "cps1.h"
#include "cpsvideo.h"
#include "../eeprom.h"
#include "../pic16c5x.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BASE_HERTZ UINT64_C(240000000)
enum {
	LINE = 512 * 30, CPS_FRAME = CPSVIDEO_LINES * LINE, GUESSED_FRAME = 4000000,  // the CPS1's own, or 60 a second
	RAM = 0x8000, GRAPHICS = CPSVIDEO_RAM / 2, OBJECTS = 0x2000, EXTRA = 0x20000, BANK = 0x4000, PIC_WORDS = 0x800,
	MIX_HERTZ = 48000, PIC_HERTZ = 3750000, OKI_HERTZ = 1000000, OKI_PART = 0x8000, OKI_FIXED = 0x38000,
	LIST_END = 0x1FFC,                                       // words, the last that MAME looks at
};
// The registers, by their bytes in the CPS-A's and the CPS-B's
enum { A_OBJECTS = 0x00, A_MAP1 = 0x02, A_MAP2 = 0x04, A_MAP3 = 0x06, A_ROWS = 0x08, A_COLORS = 0x0A, A_ROWS_START = 0x20, A_CONTROL = 0x22 };
enum { ROWS_ON = 1, MAPS_ON = 0x0C };

// What the 68000 finds in a place, or tells it
enum What {
	NOTHING, IN0, IN1, IN2, IN2_TWICE, SWITCHES, SWITCHES_TWICE, SWITCHES_ONLY, GUARD_50, GUARD_D0, SOUND_ROM, EEPROM,
	LATCH, LATCH_LOW, LATCH_HIGH, LATCH_2, COINS, COINS_34, WORDS, MAP3, MAP3_CHECKED,
	MEMORY, LIST, LIST_PICKED,                               // (the last: its first word isn't there, and says which half is shown)
};
struct Place {
	uint32_t first, last;
	uint8_t what;
};
#define COPY_1 { 0x880000, 0x880001, IN1 }, { 0x880006, 0x880007, LATCH_LOW }, { 0x880008, 0x88000F, SWITCHES }, { 0x800030, 0x800031, COINS }
#define ORIGINAL(in1) { 0x800000, in1, IN1 }, { 0x800006, 0x800007, LATCH }, { 0x800018, 0x80001F, SWITCHES }, { 0x800030, 0x800037, COINS }
#define PLAYER_3 { 0xF1C000, 0xF1C001, IN2 }, { 0xF1C004, 0xF1C005, COINS_34 }
#define SAVES { 0xF1C006, 0xF1C007, EEPROM }
#define COPY_2 { 0x708100, 0x7081FF, WORDS }, { 0x70C000, 0x70C001, IN1 }, { 0x70C008, 0x70C009, IN2 }, { 0x70C018, 0x70C01F, SWITCHES_TWICE }, \
	{ 0x70C106, 0x70C107, LATCH_HIGH }, { 0x700000, 0x703FFF, LIST }, { 0x704000, 0x707FFF, LIST }
#define USUAL_LIST { 0x990000, 0x993FFF, LIST }
enum { PLACES = 14 };

// The words with which the scroll registers are written: where the first is, which of the CPS-A's each one is, and what is added
struct Words {
	uint8_t first, to[6];
	int16_t added[6];
};
static const struct Words usual = { 0, { 0x0E, 0x0C, 0x12, 0x10, 0x16, 0x14 }, { 0 } };
static const struct Words nearly = { 0, { 0x0E, 0x0C, 0x12, 0x10, 0x16, 0x14 }, { 0, -0x3E, 0, -0x3C, 0, -0x40 } };
static const struct Words second = { 0, { 0x0E, 0x0C, 0x12, 0x10, 0x16, 0x14 }, { 0, 0, 0, -0x40, 0, 0 } };
static const struct Words later = { 6, { 0x0C, 0x0E, 0x14, 0x12, 0x10, 0x16 }, { -0x42, 0, -0x32, 0, -0x32, 0 } };
static const struct Words latest = { 6, { 0x14, 0x16, 0x10, 0x0C, 0x12, 0x0E }, { -0x32, 0, -0x32, -0x36, 0, 0 } };

// How the list is kept. BY_END: the entry whose place has the mark is the last. TO_END: the one before it is. CAPCOM: as the CPS1's own.
enum Kind { BY_END, TO_END, CAPCOM, CPS_A };
enum Sound { SILENT, TWO_FM, ONLY_VOICES, NO_BANKS, CPS1_LIKE, PICKED, LOUDER, WITH_PIC };
enum { READS_A = 1, READS_B = 2 };                           // the registers read back as RAM
enum Quirk { NONE, KODB, MTWINSB, SF2M1, SGYXZ, WOFR1BL, CAPTCOMMB2, KNIGHTSB, SF2B, SF2MDT, PUNIPIC, SLAMPIC, SLAMPIC2, DAIMAKAIB, SF2HFJB };
static const struct Machine {
	const char* name;
	uint8_t megahertz, level;                                // its 68000's, and the blank's interrupt
	bool timed;                                              // a frame is as long as the CPS1's; otherwise MAME has it at 60 a second
	uint8_t layers, over[4];                                 // which of the CPS-B's registers have the layers' order, and the pens in front of objects
	uint8_t ahead[3];                                        // dots that each map is to the right of where its register says
	uint8_t kind;
	uint16_t list, end;                                      // the word where the first entry's tile is, and the mark
	int8_t across;
	bool plain;                                              // no resistors for the colors' brightness
	uint8_t reads, sound, quirk;
	const struct Words* words;
	struct Place places[PLACES];
} machines[] = {
	{ "fcrash", 10, 2, false, 0x20, { 0x26, 0x30, 0x28, 0x32 }, { 62, 60, 64 }, BY_END, 0x2864, 0x8000, 0, false, READS_A | READS_B, TWO_FM, NONE, NULL, { COPY_1 } },
	{ "cawingbl", 10, 6, false, 0x0C, { 0x0A, 0x08, 0x06, 0x04 }, { 63, 62, 65 }, BY_END, 0x0800, 0x8000, 0, false, READS_A | READS_B, TWO_FM, NONE, NULL,
		{ COPY_1, { 0x882000, 0x882001, IN1 }, { 0x882006, 0x882007, LATCH_HIGH }, { 0x882008, 0x88200F, SWITCHES } } },
	{ "ffightblb", 10, 2, false, 0x20, { 0x26, 0x30, 0x28, 0x32 }, { 0, 8, 4 }, BY_END, 0x2804, 0x8000, -0x38, false, READS_A | READS_B, ONLY_VOICES, NONE, NULL,
		{ COPY_1 } },
	{ "kodb", 10, 2, false, 0x20, { 0x2E, 0x2C, 0x2A, 0x28 }, { 0, 0, 0 }, BY_END, 0x0800, 0xFFFF, 0, false, READS_A | READS_B, NO_BANKS, KODB, NULL,
		{ COPY_1, { 0x800000, 0x800007, IN1 }, { 0x800018, 0x80001F, SWITCHES }, { 0x800180, 0x800187, LATCH }, { 0x980000, 0x98002F, WORDS },
			{ 0x900000, 0x903FFF, LIST }, { 0x904000, 0x907FFF, LIST } } },
	{ "mtwinsb", 10, 2, false, 0x12, { 0x14, 0x16, 0x18, 0x1A }, { 0, 0, 0 }, BY_END, 0x0800, 0x8000, 0, false, 0, CPS1_LIKE, MTWINSB, &nearly,
		{ ORIGINAL(0x800001), { 0x980000, 0x98000B, WORDS }, USUAL_LIST } },
	{ "sf2m1", 12, 2, true, 0x26, { 0x28, 0x2A, 0x2C, 0x2E }, { 0x3E, 0x3C, 0x40 }, BY_END, 0x0800, 0x8000, 0, false, 0, CPS1_LIKE, SF2M1, &usual,
		{ ORIGINAL(0x800007), { 0x800012, 0x800013, IN2_TWICE }, { 0x800188, 0x80018F, LATCH_2 }, { 0x980000, 0x9801FF, WORDS }, USUAL_LIST,
			{ 0x930000, 0x93FFFF, MEMORY } } },
	{ "sgyxz", 12, 2, false, 0x20, { 0x38, 0x3A, 0x3C, 0x3E }, { 0x40, 0x40, 0x40 }, BY_END, 0x0800, 0x8000, 0, true, READS_A | READS_B, CPS1_LIKE, SGYXZ, NULL,
		{ { 0x880000, 0x880001, IN1 }, { 0x880006, 0x880007, IN0 }, { 0x880008, 0x88000D, SWITCHES_ONLY }, { 0x88000E, 0x88000F, LATCH },
			{ 0x890000, 0x890001, LATCH_2 }, { 0x800030, 0x800031, COINS }, { 0xF1C004, 0xF1C005, COINS_34 }, { 0x880078, 0x880079, GUARD_D0 }, { 0x880E78, 0x880E79, GUARD_D0 } } },
	{ "wofsjsa", 12, 2, false, 0x20, { 0x38, 0x3A, 0x3C, 0x3E }, { 0x40, 0x40, 0x40 }, BY_END, 0x0800, 0x8000, 0, true, READS_A | READS_B, CPS1_LIKE, SGYXZ, NULL,
		{ { 0x880000, 0x880001, IN1 }, { 0x880006, 0x880007, IN0 }, { 0x880008, 0x88000D, SWITCHES_ONLY }, { 0x88000E, 0x88000F, LATCH },
			{ 0x890000, 0x890001, LATCH_2 }, { 0x800030, 0x800031, COINS }, { 0xF1C004, 0xF1C005, COINS_34 }, { 0x880078, 0x880079, GUARD_50 }, { 0x880E78, 0x880E79, GUARD_50 } } },
	{ "wofabl", 12, 2, false, 0x20, { 0x38, 0x3A, 0x3C, 0x3E }, { 0x40, 0x40, 0x40 }, BY_END, 0x0800, 0x8000, 0, true, READS_A | READS_B, CPS1_LIKE, SGYXZ, NULL,
		{ { 0x880000, 0x880001, IN1 }, { 0x880006, 0x880007, LATCH }, { 0x880008, 0x880009, IN0 }, { 0x88000A, 0x88000F, SWITCHES_ONLY },
			{ 0x890000, 0x890001, LATCH_2 }, { 0x800030, 0x800031, COINS }, { 0xF1C004, 0xF1C005, COINS_34 }, { 0x88007E, 0x88007F, GUARD_50 }, { 0x880E7E, 0x880E7F, GUARD_50 } } },
	{ "sf2hfjb", 12, 2, true, 0x30, { 0x28, 0x2A, 0x2C, 0x2E }, { 12, 14, 16 }, CAPCOM, 0x8000, 0xFF00, 0, false, 0, CPS1_LIKE, SF2HFJB, NULL,
		{ { 0x800000, 0x800007, IN1 }, { 0x800018, 0x80001F, SWITCHES_TWICE }, { 0x800030, 0x800037, COINS }, { 0x800180, 0x800187, LATCH },
			{ 0x800188, 0x80018F, LATCH_2 } } },
	{ "daimakaib", 10, 2, false, 0x26, { 0x28, 0x2A, 0x2C, 0x2E }, { 0x40, 0x40, 0x40 }, BY_END, 0x0800, 0x8000, 2, true, 0, CPS1_LIKE, DAIMAKAIB, &usual,
		{ ORIGINAL(0x800003), { 0x980000, 0x98000D, WORDS }, { 0x990000, 0x993FFF, LIST_PICKED } } },
	{ "wofr1bl", 12, 2, false, 0x26, { 0x28, 0x2A, 0x2C, 0x2E }, { 0x40, 0x40, 0x40 }, BY_END, 0x0800, 0x8000, 2, true, 0, CPS1_LIKE, WOFR1BL, &usual,
		{ ORIGINAL(0x800007), { 0x800008, 0x800009, MAP3 }, { 0x980000, 0x98000D, WORDS }, PLAYER_3, SAVES, { 0x990000, 0x993FFF, LIST_PICKED } } },
	{ "varthb", 12, 2, false, 0, { 0 }, { 0 }, CPS_A, 0, 0, 0, false, 0, CPS1_LIKE, NONE, &usual,
		{ ORIGINAL(0x800001), { 0x800188, 0x800189, MAP3_CHECKED }, { 0x980000, 0x98000B, WORDS }, USUAL_LIST } },
	{ "captcommb2", 12, 2, true, 0x28, { 0x26, 0x24, 0x22, 0x20 }, { 0x3E, 0x3C, 0x40 }, TO_END, 0x0800, 0x8000, 0, false, READS_A | READS_B, PICKED, CAPTCOMMB2,
		&usual, { { 0x800000, 0x800001, IN1 }, { 0x800002, 0x800003, IN2 }, { 0x800006, 0x800007, LATCH_LOW }, { 0x800018, 0x80001F, SWITCHES },
			{ 0x980000, 0x980023, WORDS }, USUAL_LIST } },
	{ "knightsb", 12, 2, true, 0x28, { 0x26, 0x24, 0x22, 0x20 }, { 0x3E, 0x3C, 0x40 }, TO_END, 0x0800, 0x8000, 0, false, READS_A | READS_B, LOUDER, KNIGHTSB, &usual,
		{ { 0x800000, 0x800001, IN1 }, { 0x800002, 0x800003, IN2 }, { 0x800006, 0x800007, LATCH_LOW }, { 0x800018, 0x80001F, SWITCHES },
			{ 0x980000, 0x980025, WORDS }, USUAL_LIST } },
	{ "sf2b", 12, 4, true, 0x26, { 0x28, 0x2A, 0x2C, 0x2E }, { 0, 0, 0 }, BY_END, 0x0800, 0x8000, 2, false, READS_A, PICKED, SF2B, &later, { COPY_2 } },
	{ "sf2mdt", 12, 4, true, 0x26, { 0x28, 0x2A, 0x2C, 0x2E }, { 0, 0, 0 }, BY_END, 0x0800, 0x8000, 2, false, READS_A | READS_B, PICKED, SF2MDT, &later, { COPY_2 } },
	{ "dinopic", 12, 2, false, 0x0A, { 0x0C, 0x0E, 0x00, 0x02 }, { 0x40, 0x40, 0x40 }, TO_END, 0x0800, 0x8000, 0, true, 0, SILENT, NONE, &usual,
		{ ORIGINAL(0x800007), { 0x800222, 0x800223, MAP3 }, { 0x980000, 0x98000B, WORDS }, PLAYER_3, SAVES, USUAL_LIST, { 0xF18000, 0xF19FFF, MEMORY } } },
	{ "punipic", 12, 2, false, 0x12, { 0x14, 0x16, 0x08, 0x0A }, { 0x46, 0, 0x46 }, BY_END, 0x0800, 0x8000, 0, true, 0, WITH_PIC, PUNIPIC, &second,
		{ ORIGINAL(0x800007), { 0x980000, 0x98000F, WORDS }, SAVES, USUAL_LIST, { 0xF18000, 0xF19FFF, MEMORY } } },
	{ "slampic", 12, 2, false, 0x16, { 0x00, 0x02, 0x28, 0x2A }, { 0x40, 0x40, 0x40 }, BY_END, 0x0800, 0x8000, 2, true, READS_A | READS_B, SILENT, SLAMPIC, &usual,
		{ { 0x800000, 0x800007, IN1 }, { 0x800018, 0x80001F, SWITCHES }, { 0x800030, 0x800037, COINS }, { 0x980000, 0x98000D, WORDS }, PLAYER_3, SAVES,
			{ 0xF00000, 0xF0FFFF, SOUND_ROM }, USUAL_LIST, { 0xF18000, 0xF19FFF, MEMORY } } },
	{ "slampic2", 10, 2, true, 0x16, { CPSVIDEO_NONE, 0x02, 0x28, 0x2A }, { 12, 14, 15 }, CAPCOM, 0x1000, 0xFF00, 0, false, READS_B, SILENT, SLAMPIC2, NULL,
		{ { 0x800000, 0x800001, IN1 }, { 0x800002, 0x800003, IN2 }, { 0x800018, 0x80001F, SWITCHES }, { 0x930000, 0x933FFF, LIST },
			{ 0xF00000, 0xF3FFFF, MEMORY } } },
	{ "wofpic", 12, 2, false, 0x26, { 0x28, 0x2A, 0x2C, 0x2E }, { 0x40, 0x40, 0x40 }, TO_END, 0x0800, 0x8000, 2, true, 0, SILENT, WOFR1BL, &usual,
		{ ORIGINAL(0x800007), { 0x800008, 0x800009, MAP3 }, { 0x980000, 0x98000D, WORDS }, PLAYER_3, SAVES, { 0x990000, 0x993FFF, LIST_PICKED } } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, mixClock, picClock, okiClock;
	struct CapSound sound;
	struct Pic16c5x pic;
	struct Oki6295 oki;                                      // the PIC's
	uint16_t ram[RAM], graphics[GRAPHICS], objects[OBJECTS];
	uint16_t list;                                           // the word where the first entry is now
	uint8_t asks, late;                                      // the blank's interrupt waits; and it is still to come for the first time
	uint8_t bank;                                            // of the sound's program
	uint8_t byte, waiting;                                   // the PIC's latch,
	uint8_t data, control;                                   // and what it has on two of its ports
	uint8_t spare;
} board;
static struct CpsVideo video;                                // for its registers; the board that has a CPS-A of its own uses all of it
static struct Eeprom eeprom;
static uint16_t extra[EXTRA];
static struct {
	const struct Machine* machine;
	const struct Words* words;
	uint64_t frame;                                          // ticks
	struct CpsVideoConfig config;
	uint8_t inputs[2];                                       // where the CPS-B has two more of them
	const uint32_t *in[4], *switches[3];
	const uint8_t *tiles, *sound, *soundRom;                 // the last: as the 68000 sees it
	size_t tilesSize, soundSize;
	uint16_t* list;                                          // the RAM that has it
	uint8_t* voices;                                         // the MSM6295's ROMs, a power of two long
	struct Oki6295Rom rom;
	uint16_t* program;                                       // the PIC's
	bool plays;                                              // it is dumped
	struct Pic16c5xBus pic;
	struct CapSoundWiring wiring;
	size_t extra;                                            // words
} hw;
static struct Arc68kBus bus;
static struct ArcStream voice;                               // the PIC's MSM6295's

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() / (BASE_HERTZ / 1000000));
}

static bool hasZ80(void) {
	return hw.machine->sound != SILENT && hw.machine->sound != WITH_PIC;
}

// --- The sound: a Z80's, or a PIC's ---

static void bankSet(uint8_t bank) {
	size_t const at = 0x10000 + (size_t) bank * BANK;
	board.bank = bank;
	if (hw.soundSize >= 0x10000 + BANK) {
		capSoundMap(0x8000, 0xBFFF, hw.sound + (at + BANK <= hw.soundSize ? at : 0x10000));
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	switch (hw.machine->sound) {
	case TWO_FM:                                             // (MAME turns two of its MSM5205s' volume down with bits 3 and 4)
		if (at == 0xE000) {
			bankSet(data & 7);
			capSoundPairReset(data >> 3 & 3);
		} else if (at == 0xE800 || at == 0xEC00) {
			capSoundPair(at == 0xEC00, data);
		}
		break;
	case ONLY_VOICES:
		if (at == 0x9000) {
			capSoundOkiBank((data & 3u) * 0x20000);
		}
		break;
	case CPS1_LIKE:
		if (at == 0xF004) {
			bankSet(data & 1);
		} else if (at == 0xF006) {
			capSoundOkiPin7(data & 1);
		}
		break;
	case PICKED:
	case LOUDER:
		if (at == 0xE000) {
			bankSet(data & 15);
			capSoundPairReset((uint8_t) ((data >> 5 & 1) | (data >> 3 & 2)));
		} else if (at == 0xE400 || at == 0xE800) {
			capSoundPair(at == 0xE800, data);
		}
		break;
	}
}

static void voicesTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.rom, arcCycles(&board.okiClock, ticks), &voice);
}

static uint64_t picNow(void) {
	return arcTicks(&board.picClock, board.pic.clock);
}

static void picTo(uint64_t ticks) {
	if (hw.plays) {
		pic16c5xRun(&board.pic, &hw.pic, arcCycles(&board.picClock, ticks));
	}
}

static uint8_t picIn(unsigned port) {
	uint8_t data = 0xFF;
	if (port == 2) {
		return board.waiting ? 0x40 : 0;
	}
	if (port == 1 && !(board.control & 0x10)) {
		data = board.byte, board.waiting = 0;
	}
	if (port == 1 && !(board.control & 5)) {
		voicesTo(picNow());
		data &= oki6295Read(&board.oki);
	}
	return data;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		voicesTo(picNow());
		board.oki.bank = (data & 15u) * OKI_PART - OKI_FIXED;
	} else if (port == 1) {
		board.data = data;
	} else {
		unsigned const falls = board.control & ~(unsigned) data;
		board.waiting = falls & 0x20 ? 0 : board.waiting;
		if (falls & 2 && !(data & 4)) {
			voicesTo(picNow());
			oki6295Write(&board.oki, &hw.rom, board.data);
		}
		board.control = data;
	}
}

static void latchWrite(unsigned n, uint8_t data) {
	if (hasZ80()) {
		capSoundTo(nowTicks());
		capSoundWrite(n, data);
		if (hw.machine->sound == TWO_FM || hw.machine->sound == ONLY_VOICES) {
			capSoundIrq();
		}
	} else if (!n && hw.machine->sound == WITH_PIC) {
		picTo(nowTicks());
		board.byte = data, board.waiting = 1;
	}
}

// --- The 68000 ---

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks ? hw.machine->level : 0);
}

static void acknowledge(int level) {
	(void) level;
	board.asks = 0;
	interrupts();
}

static uint16_t* reg(uint16_t* registers, unsigned at) {
	return &registers[at >> 1 & 31];
}

static uint16_t twice(uint32_t data) {
	return (uint16_t) ((data & 0xFF) * 0x0101);
}

static uint16_t switchesRead(unsigned n) {                   // the first of the four is an input
	return (uint16_t) ((*(n ? hw.switches[n - 1] : hw.in[0]) & 0xFF) << 8);
}

static uint16_t registersRead(uint32_t at) {
	unsigned const n = at & 0x3E;
	if (!(at & 0x40)) {
		return hw.machine->quirk == SLAMPIC2 ? (n == 0x32 ? 0xFFFF : 0) : hw.machine->reads & READS_A ? *reg(video.a, n) : 0;
	}
	if (hw.machine->reads & READS_B) {
		return *reg(video.b, n);
	}
	if (n != hw.config.id && n != hw.config.multLow && n != hw.config.multHigh && n) {
		if (n == hw.inputs[0]) {
			return twice(*hw.in[2]);
		}
		if (n == hw.inputs[1]) {
			return twice(*hw.in[3]);
		}
	}
	return cpsVideoReadB(&video, n);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >= 0x800100 && address < 0x800180) {
		return registersRead(address ^ 0x800100);
	}
	for (const struct Place* p = hw.machine->places; p < hw.machine->places + PLACES && p->what; p++) {
		unsigned const n = (address - p->first) >> 1 & 0xFFFF;
		if (address < p->first || address > p->last) {
			continue;
		}
		switch (p->what) {
		case IN0:
		case IN1:
		case IN2: return (uint16_t) *hw.in[p->what - IN0];
		case IN2_TWICE: return twice(*hw.in[2]);
		case SWITCHES: return switchesRead(n) | 0xFF;
		case SWITCHES_TWICE: return twice(switchesRead(n) >> 8);
		case SWITCHES_ONLY: return switchesRead(n + 1) | 0xFF;
		case GUARD_50: return arcMameLike ? 0 : 0x50FF;       // (the programs want these upper five bits. MAME has sgyxz's changed not to)
		case GUARD_D0: return arcMameLike ? 0 : 0xD0FF;
		case SOUND_ROM: return 0xFF00 | hw.soundRom[n];
		case EEPROM: return eepromOut(&eeprom, microseconds());
		}
	}
	return 0;
}

// The word with which boards after wofr1bl choose one of the layers' orders, with the pens that go with it
static void wofOrder(uint16_t data) {
	static const struct {
		uint8_t n, given;                                    // which of the pens' three words it sets
		uint16_t order, pens[3];
	} orders[] = {
		{ 0, 7, 0x12CE, { 0x1F, 0x1FF, 0x7FFF } }, { 1, 7, 0x138E, { 0x3F, 0x1FF, 0x7FFF } }, { 2, 6, 0x12CE, { 0, 0x780, 0 } },
		{ 3, 7, 0x1C8E, { 0x7FF, 0x780, 0 } }, { 4, 6, 0x12CE, { 0, 0, 0x7FFF } }, { 6, 6, 0x12CE, { 0, 0x781, 0x1F } }, { 8, 6, 0x12CE, { 0, 0, 0x1F } },
		{ 10, 6, 0x12CE, { 0, 0x40FF, 0x7FFF } }, { 14, 0, 0x12CE, { 0 } }, { 15, 7, 0x138E, { 0x7FFF, 0x7FFF, 0x7FFF } },
	};
	*reg(video.b, 0x3E) = data;
	for (unsigned i = 0; i < sizeof(orders) / sizeof(orders[0]); i++) {
		if (orders[i].n == data) {
			*reg(video.b, hw.machine->layers) = orders[i].order;
			for (unsigned k = 0; k < 3; k++) {
				uint16_t* const to = reg(video.b, hw.machine->over[k + 1]);
				*to = orders[i].given >> k & 1 ? orders[i].pens[k] : *to;
			}
		}
	}
}

static uint16_t knightsbOrder(uint16_t data) {
	switch (data) {
	case 0x0000:
	case 0x001F:
	case 0x00FF:
	case 0x07FF: return 0x12F2;
	case 0x2000: return 0x06C0;
	case 0x80FF:
	case 0x87FF:
	case 0xD800: return 0x1380;
	case 0xA000: return 0x24C0;
	default: return 0x12C0;
	}
}

// The words that aren't scroll registers
static void wordWrite(unsigned n, uint16_t data) {
	const struct Machine* const m = hw.machine;
	uint16_t* const order = reg(video.b, m->layers);
	uint16_t* const over[4] = { reg(video.b, m->over[0]), reg(video.b, m->over[1]), reg(video.b, m->over[2]), reg(video.b, m->over[3]) };
	static const uint16_t orders[6] = { 0x078E, 0x12C0, 0x06CE, 0x09CE, 0x12CE, 0x0B4E };
	switch (m->quirk) {
	case KODB:
		if (n == 0x06) {
			*order = data;
		} else if (n == 0x10 || n == 0x11) {
			*over[n - 0x0F] = data;
		}
		break;
	case SF2M1:
		if (n == 0x06 || n == 0xB3) {
			*order = n == 0x06 && data < 6 ? orders[data] : data;
		} else if (n == 0x0B || n == 0x1B) {
			*reg(video.a, A_MAP3) = data;
		}
		break;
	case WOFR1BL:
		if (n == 0x06) {
			wofOrder(data);
		}
		break;
	case DAIMAKAIB:                                          // (by the original's words for which its program writes each)
		if (n == 0x06) {
			*order = data == 1 ? 0x12CA : data == 2 ? 0x3948 : 0x12CE;
		}
		break;
	case CAPTCOMMB2:
		if (n == 0x06) {
			*order = data;
			*reg(video.a, A_MAP1) = (uint16_t) (0x9000 + ((data & 0x1F) << 5));
		} else if (n == 0x10) {
			*over[1] = data;
		} else if (n == 0x11) {
			*over[2] = data & 0x7FFF;
			*over[3] = data & 0x8000 ? 0x7FFF : 0x07FF;
		}
		break;
	case KNIGHTSB:
		if (n == 0x06) {
			*order = knightsbOrder(data);
		} else if (n >= 0x10 && n <= 0x12) {
			*over[n - 0x0F] = data;
		}
		break;
	case SF2B:
	case SF2MDT:
		if (n == 0x26) {
			*order = data;
		}
		break;
	case PUNIPIC:
		if (n == 0x06 && (data & ~0x40) == 0x14) {
			*reg(video.a, A_MAP2) = 0x9100;
		} else if (n == 0x06 && (data & ~0x40) == 0x24) {
			*reg(video.a, A_MAP2) = 0x90C0;
		} else if (n == 0x06 && (data & ~0x40) == 0x3C) {
			*reg(video.a, A_MAP2) = 0x9180;
		}
		break;
	case SLAMPIC:
		if (n == 0x06) {
			*reg(video.a, A_MAP2) = (uint16_t) (data << 4);
		}
		break;
	}
}

static void wordsWrite(unsigned n, uint16_t data) {
	const struct Words* const w = hw.words;
	if (hw.machine->quirk == MTWINSB) {                      // (its program never sets it)
		*reg(video.a, A_MAP3) = 0x9100;
	} else if (hw.machine->quirk == PUNIPIC) {
		*reg(video.a, A_ROWS) = 0;
	}
	if (!w || n < w->first || n >= w->first + 6u) {
		wordWrite(n, data);
		return;
	}
	unsigned const to = w->to[n - w->first];
	// (MAME's word for the second map on some of the later boards does nothing but set it to where it starts.)
	bool const still = hw.machine->quirk == SF2MDT && w == &later && to == 0x10;
	*reg(video.a, to) = (uint16_t) ((still ? 0 : data) + w->added[n - w->first]);
	if (to == 0x12) {
		*reg(video.a, A_ROWS_START) = data;
	}
}

static void registersWrite(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned n = at & 0x3E;
	if (at & 0x40) {
		cpsVideoWriteB(&video, n, data, mask);
		return;
	}
	if (hw.machine->quirk == SF2HFJB) {                      // (these two are where no other board has them)
		n = n == 0x28 ? A_ROWS : n == 0x24 ? A_ROWS_START : n;
	}
	cpsVideoWriteA(&video, n, data, mask);
	if (hw.machine->kind == CPS_A && arcMameLike) {
		cpsVideoAtOnce(&video, board.graphics);
	}
	if (hw.machine->quirk == SLAMPIC && n == A_CONTROL) {    // (it has them in its RAM only: MAME takes them from there with this one)
		*reg(video.b, hw.machine->layers) = board.ram[0x8D72 / 2];
		for (unsigned k = 1; k < 4; k++) {
			*reg(video.b, hw.machine->over[k]) = board.ram[0x8D72 / 2 + k];
		}
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x800100 && address < 0x800180) {
		registersWrite(address ^ 0x800100, data, mask);
		return;
	}
	data &= mask;
	for (const struct Place* p = hw.machine->places; p < hw.machine->places + PLACES && p->what; p++) {
		unsigned const n = (address - p->first) >> 1 & 0xFFFF;
		if (address < p->first || address > p->last) {
			continue;
		}
		switch (p->what) {
		case LATCH:
			latchWrite(0, (uint8_t) (mask & 0xFF ? data : data >> 8));
			break;
		case LATCH_LOW:
			if (mask & 0xFF) {
				latchWrite(0, (uint8_t) data);
			}
			break;
		case LATCH_HIGH:
			if (mask & 0xFF00) {
				latchWrite(0, (uint8_t) (data >> 8));
			}
			break;
		case LATCH_2:
			if (mask & 0xFF) {
				latchWrite(1, (uint8_t) data);
			}
			break;
		case COINS:
			if (mask & 0xFF00) {
				arcCoinLocks(3, ~data >> 10);
			}
			break;
		case COINS_34:
			if (mask & 0xFF) {
				arcCoinLocks(12, (~data & 2) << 1 | (~data & 8));
			}
			break;
		case WORDS:
			wordsWrite(n, data);
			break;
		case MAP3_CHECKED:
		case MAP3:
			if (p->what == MAP3 || data > 0x9000) {
				*reg(video.a, A_MAP3) = data;
			}
			break;
		case EEPROM:
			if (mask & 0xFF) {
				eepromSet(&eeprom, data & 0x80, data & 0x40, data & 0x01, microseconds());
			}
			break;
		case LIST_PICKED:
			if (!n) {
				board.list = data ? 0x1800 : 0x0800;
			} else {
				hw.list[n] = (uint16_t) ((hw.list[n] & ~mask) | data);
			}
			break;
		}
	}
}

// --- The picture ---

static struct CpsVideoBlock blocks[256 * 256];               // (as many as 256 entries of 16 x 16 tiles have)
static unsigned count;

// MAME's columns and lines for a tile, of which it shows 64 to 447 and 16 to 239
static void blockAdd(int x, int y, uint32_t tile, unsigned look) {
	uint32_t const tiles = (uint32_t) (hw.tilesSize / 128);
	if (x > 64 - 16 && x < 448 && y > 16 - 16 && y < 240) {
		blocks[count++] = (struct CpsVideoBlock) { (uint16_t) x, (uint16_t) y, (uint16_t) (tile % tiles), look & 31, look >> 5 & 3 };
	}
}

// From the last entry to the first, as the last is in front
static void listAdd(unsigned first, unsigned last, uint32_t mask) {
	for (int at = (int) last; at >= 0; at -= 4) {
		const uint16_t* const o = hw.list + first + at;
		uint32_t const tile = o[0] & mask;
		if (tile < hw.tilesSize / 128 || mask != 0xFFFF) {
			blockAdd((o[2] & 0x1FF) + hw.machine->across + 49, 240 - (o[-1] & 0x1FF), tile, o[1]);
		}
	}
}

static void endFind(void) {
	unsigned const first = board.list;
	bool const own = hw.list != board.graphics;
	unsigned last = LIST_END;
	// (MAME doesn't look for the mark in a list that begins behind LIST_END.)
	unsigned const most = first <= LIST_END ? LIST_END - first : arcMameLike ? 0 : LIST_END;
	for (unsigned at = 0; at <= most && (first <= LIST_END || !arcMameLike); at += 4) {
		if (hw.list[first + at - 1] == hw.machine->end) {
			last = at;
			break;
		}
	}
	if (!own || first + last < OBJECTS) {
		listAdd(first, last, 0xFFFF);
	}
}

static void endBefore(void) {
	bool const picked = hw.machine->quirk == CAPTCOMMB2 || hw.machine->quirk == KNIGHTSB;
	unsigned const first = !picked ? board.list : hw.list[0] ? 0x1800 : 0x0800;
	for (unsigned at = 7; at < 0x400; at += 4) {
		if (hw.list[first + at] == hw.machine->end) {
			listAdd(first, at - 3, 0x7FFF);
			return;
		}
	}
}

// Capcom's own form: column, line, tile and look, whose upper half says how many tiles it has. The first is in front.
static void capcomList(void) {
	const uint16_t* const list = hw.list + board.list + (*reg(video.a, A_OBJECTS) == 0x9040 ? 0x800 : 0);
	for (unsigned at = 0; at < 0x400 && list[at + 3] != hw.machine->end; at += 4) {
		const uint16_t* const o = list + at;
		unsigned const across = (o[3] >> 8 & 15) + 1, down = (o[3] >> 12) + 1;
		for (unsigned i = 0; i < across * down; i++) {
			unsigned const column = o[3] & 0x20 ? across - 1 - i % across : i % across, row = o[3] & 0x40 ? down - 1 - i / across : i / across;
			uint32_t const tile = (o[2] & 0xFFF0u) + ((o[2] + column) & 15) + 16 * row;
			blockAdd((int) ((o[0] + i % across * 16) & 0x1FF), (int) ((o[1] + i / across * 16) & 0x1FF), tile, o[3]);
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static struct CpsVideo shown;
	const struct Machine* const m = hw.machine;
	if (hw.config.objects) {                                 // (as MAME does with it)
		*reg(video.a, A_OBJECTS) = hw.config.objects;
	}
	shown.config = hw.config;
	shown.config.likeMame = 0;
	memcpy(shown.a, video.a, sizeof(shown.a));
	memcpy(shown.b, video.b, sizeof(shown.b));
	for (unsigned at = A_MAP1; at <= A_ROWS; at += 2) {
		*reg(shown.a, at) = 0x9000 | (*reg(video.a, at) & 0x3FF);
	}
	*reg(shown.a, A_CONTROL) |= MAPS_ON;                     // all three are always there
	bool const rows = *reg(video.a, A_CONTROL) & ROWS_ON;
	for (unsigned i = 0; i < 3; i++) {
		shown.config.moved[i] = (int16_t) (shown.config.moved[i] - (rows && i == 1 && m->quirk != SF2HFJB ? 0 : m->ahead[i]));
	}
	cpsCopyColors(&shown, board.graphics + ((*reg(video.a, A_COLORS) << 8 & 0x1FFFF) >> 1), m->plain, arcMameLike);
	count = 0;
	if (m->kind == BY_END) {
		endFind();
	} else if (m->kind == TO_END) {
		endBefore();
	} else {
		capcomList();
	}
	for (unsigned line = CPSVIDEO_FIRST; line < CPSVIDEO_VBLANK; line++) {
		cpsCopyLine(&shown, blocks, count, line, board.graphics, hw.tiles, hw.tilesSize, arcPicture + (line - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH);
	}
}

// The one with a CPS-A, whose lines are drawn as they go by
static void linesRun(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned i = 0; i < CPSVIDEO_LINES; i++) {
		unsigned const line = (CPSVIDEO_VBLANK + i) % CPSVIDEO_LINES;
		bool const seen = line >= CPSVIDEO_FIRST && line < CPSVIDEO_VBLANK;
		cpsVideoStep(&video, line, board.graphics);
		if (seen && !arcMameLike) {
			cpsVideoLine(&video, line, board.graphics, hw.tiles, hw.tilesSize, arcPicture + (line - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH);
		}
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, hw.frame * (i + 1) / CPSVIDEO_LINES));
	}
	for (unsigned line = CPSVIDEO_FIRST; arcMameLike && line < CPSVIDEO_VBLANK; line++) {
		cpsVideoLine(&video, line, board.graphics, hw.tiles, hw.tilesSize, arcPicture + (line - CPSVIDEO_FIRST) * CPSVIDEO_WIDTH);
	}
	if (arcMameLike) {
		cpsVideoColored(&video, arcPicture);
	}
}

// --- The board ---

static void clocksSet(void) {
	arcClockSet(&board.clock, hw.machine->megahertz * UINT64_C(10000) * arcCpuPercent, BASE_HERTZ);
	arcClockSet(&board.mixClock, MIX_HERTZ, BASE_HERTZ);
	arcClockSet(&board.picClock, PIC_HERTZ / PIC16C5X_CLOCKS, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, BASE_HERTZ * oki6295Clocks(true));
}

static void stateLoaded(void) {
	uint64_t const rests[4] = { board.clock.rest, board.mixClock.rest, board.picClock.rest, board.okiClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.mixClock.rest = rests[1] % BASE_HERTZ, board.picClock.rest = rests[2] % BASE_HERTZ;
	board.okiClock.rest = rests[3] % (BASE_HERTZ * oki6295Clocks(true));
	arc68kLoaded(&board.cpu);
	cpsVideoLoaded(&video, &hw.config);
	eepromLoaded(&eeprom);
	board.asks &= 1, board.late &= 1, board.waiting &= 1;
	board.list = board.list == 0x1800 && (hw.machine->quirk == WOFR1BL || hw.machine->quirk == DAIMAKAIB) ? board.list : hw.machine->list;
	if (hasZ80()) {
		capSoundLoaded();
		if (hw.machine->sound != ONLY_VOICES) {
			bankSet(board.bank & 15);
		}
	} else if (hw.machine->sound == WITH_PIC) {
		pic16c5xLoaded(&board.pic);
		oki6295Loaded(&board.oki);
		arcStreamLoaded(&voice);
	}
	interrupts();
}

static void unload(void) {
	free(hw.voices);
	free(hw.program);
	memset(&hw, 0, sizeof(hw));
}

// Each byte's bits 2 and 4 are the other way round
static void bitsSwap(uint8_t* data, size_t size) {
	for (size_t i = 0; i < size; i++) {
		data[i] = (uint8_t) ((data[i] & 0xEB) | (data[i] & 0x04) << 2 | (data[i] & 0x10) >> 2);
	}
}

// And here of each eight bytes the second and the fifth, and the fourth and the seventh
static void bytesSwap(uint8_t* data, size_t size) {
	for (size_t i = 0; i + 8 <= size; i += 8) {
		uint8_t const first = data[i + 1], next = data[i + 3];
		data[i + 1] = data[i + 4], data[i + 4] = first;
		data[i + 3] = data[i + 6], data[i + 6] = next;
	}
}

// What MAME does to a set by the name of its init function, some of it to programs that would go wrong on what is known of their boards
static void prepare(uint16_t* program, struct ArcMemory* tiles) {
	static const struct {
		const char* init;
		uint16_t at, data, mask;
	} patches[] = {
		{ "captcommb2", 0x65C, 0x68, 0xFF }, { "captcommb2", 0x7B0, 0x68, 0xFF }, { "sf2m1", 0x64E, 0x6046, 0xFFFF }, { "punipic", 0x5A8, 0x4E71, 0xFFFF },
		{ "punipic", 0x4DF0, 0x33ED, 0xFFFF }, { "punipic", 0x4DF2, 0xDB2E, 0xFFFF }, { "punipic", 0x4DF4, 0x0080, 0xFFFF }, { "punipic", 0x4DF6, 0x0152, 0xFFFF },
		{ "punipic", 0x4DF8, 0x4E75, 0xFFFF }, { "punipic3", 0x5A6, 0x4E71, 0xFFFF }, { "punipic3", 0x5A8, 0x4E71, 0xFFFF },
	};
	const char* const init = arcGame.set->init;
	for (unsigned i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
		if (!strcmp(patches[i].init, init)) {
			uint16_t* const at = &program[patches[i].at / 2];
			*at = (uint16_t) ((*at & ~patches[i].mask) | patches[i].data);
		}
	}
	if (!strcmp(init, "captcommb2")) {
		bitsSwap(tiles->data, tiles->size);
	} else if (!strcmp(init, "sf2mdtb") || !strcmp(init, "sf2mdt")) {
		bytesSwap(tiles->data, tiles->size);
	}
	if (!strcmp(init, "sf2mdt")) {
		hw.words = &latest;
	}
}

// Its MSM6295's ROMs with what follows them, as many bytes as a power of two
static bool voicesLoad(void) {
	uint32_t size = 0x40000;
	const struct ArcMemory* const from = arcMemory("oki");
	if (!from) {
		return false;
	}
	while (size < from->size) {
		size *= 2;
	}
	hw.voices = calloc(1, size);
	if (!hw.voices) {
		return false;
	}
	memcpy(hw.voices, from->data, from->size);
	hw.rom = (struct Oki6295Rom) { hw.voices, size, size };
	return true;
}

static bool soundLoad(void) {
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const pic = arcMemory("pic");
	unsigned const kind = hw.machine->sound;
	if (kind == SILENT) {
		return true;
	}
	if (kind == WITH_PIC) {
		hw.program = calloc(PIC_WORDS, sizeof(uint16_t));
		if (!pic || pic->size < 2 * PIC_WORDS || !hw.program || !voicesLoad()) {
			return false;
		}
		for (unsigned i = 0; i < PIC_WORDS; i++) {
			hw.program[i] = (uint16_t) (pic->data[2 * i] | pic->data[2 * i + 1] << 8);
			hw.plays |= hw.program[i] != 0;
		}
		hw.rom.fixed = OKI_FIXED;
		hw.pic = (struct Pic16c5xBus) { .program = hw.program, .mask = PIC_WORDS - 1, .banked = true, .three = true, .in = picIn, .out = picOut };
		return true;
	}
	if (!sound || sound->size < 0x8000 || (kind != TWO_FM && kind != PICKED && kind != LOUDER && !voicesLoad())) {
		return false;
	}
	hw.sound = sound->data, hw.soundSize = sound->size;
	struct CapSoundWiring* const w = &hw.wiring;
	*w = (struct CapSoundWiring) { .chips = CAPSOUND_OPM, .hertz = 3579545, .chipHertz = 3579545, .programEnd = 0x7FFF, .ram = 0xD000, .latches = 1,
		.fm = 0.35, .oki = 0.30, .okiHertz = OKI_HERTZ, .voices = hw.rom, .write = soundWrite };
	switch (kind) {
	case TWO_FM:
		w->chips = CAPSOUND_OPN, w->hertz = w->chipHertz = 4000000, w->latch[0] = 0xE400, w->chip[0] = 0xD800, w->chip[1] = 0xDC00;
		w->fm = 1.0, w->psg = 0.10, w->pair = CAPSOUND_PAIR, w->pairHertz = 375000, w->pairGain = 0.25;
		break;
	case ONLY_VOICES:
		w->chips = CAPSOUND_OKI, w->hertz = 4000000, w->chipHertz = OKI_HERTZ, w->ram = 0x8000, w->latch[0] = 0xA000, w->chip[0] = 0x9800;
		w->voices.fixed = 0x20000;
		break;
	case NO_BANKS:
		w->latch[0] = 0xE800, w->chip[0] = 0xE000, w->also = 0xE400, w->asks = true;
		break;
	case CPS1_LIKE:
		w->latches = 2, w->latch[0] = 0xF008, w->latch[1] = 0xF00A, w->chip[0] = 0xF000, w->also = 0xF002, w->asks = true;
		break;
	default:
		w->hertz = w->chipHertz = 3750000, w->latch[0] = 0xDC00, w->chip[0] = 0xD800, w->waits = true;
		w->pair = CAPSOUND_PAIR_PICKED, w->pairHertz = 400000, w->pairGain = kind == LOUDER ? 0.5 : 0.25;
		break;
	}
	capSoundWire(&board.sound, w, sound->data, BASE_HERTZ);
	return true;
}

static void map(uint32_t first, uint32_t last, uint16_t* memory) {
	arc68kMap(&bus, first, last, memory, memory);
}

static bool load(char* problem, size_t size) {
	struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx");
	const struct ArcMemory* const raw = arcMemory("audiorom_raw");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const good = m && program && program->size >= 0x400000 && tiles && tiles->size >= 0x200000 && (m->quirk != SLAMPIC || (raw && raw->size >= 0x8000));
	if (!good || !soundLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	static const char* const tags[] = { "IN0", "IN1", "IN2", "IN3", "DSWA", "DSWB", "DSWC" };
	for (unsigned i = 0; i < 7; i++) {
		*(i < 4 ? &hw.in[i] : &hw.switches[i - 4]) = arcPort(tags[i]);
	}
	hw.words = m->words, hw.frame = m->timed ? CPS_FRAME : GUESSED_FRAME;
	hw.tiles = tiles->data, hw.tilesSize = tiles->size;
	hw.soundRom = raw ? raw->data : NULL;
	hw.list = m->quirk == SLAMPIC2 ? board.ram : board.graphics;
	arcWordsToHost(program->data, program->size);
	prepare((uint16_t*) (void*) program->data, tiles);
	if (!cps1Wire(arcGame.wiredAs->name, &hw.config, hw.inputs)) {  // (then its tiles are where their numbers say)
		memset(hw.config.range, 0, sizeof(hw.config.range));
		memset(hw.config.bank, 0, sizeof(hw.config.bank));
		hw.config.bank[0] = (uint32_t) (tiles->size / 64);
		hw.config.range[0].uses = CPSVIDEO_SCROLL1 | CPSVIDEO_SCROLL2 | CPSVIDEO_SCROLL3;
		hw.config.range[0].end = 0x1FFFF;
	}
	if (m->quirk == SF2HFJB) {                               // (the layers' register and the colors' have changed places)
		hw.config.palette = 0x26;
	}
	if (m->kind != CPS_A) {
		hw.config.layers = m->layers;
		for (unsigned i = 0; i < 4; i++) {                   // (MAME takes the first register for none)
			hw.config.priority[i] = m->over[i] || !arcMameLike ? m->over[i] : CPSVIDEO_NONE;
			hw.config.enable[i] = i < 3 ? 0xFFFF : 0;
		}
		hw.config.enable[4] = 0;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, 0x3FFFFF, program->data, NULL);
	for (unsigned i = 0; i < 16; i++) {                      // the last one has four address lines fewer there
		uint32_t const at = 0x900000 | (i & 1) << 18 | (i & 2) << 18 | (i & 4) << 19 | (i & 8) << 19;
		if (!i || m->quirk == SLAMPIC2) {
			map(at, at + CPSVIDEO_RAM - 1, board.graphics);
		}
	}
	map(0xFF0000, 0xFFFFFF, board.ram);
	bool const works = !strcmp(arcGame.set->init, "sf2mdt") || !strcmp(arcGame.set->init, "sf2mdta");
	if (works) {
		map(0xFC0000, 0xFCFFFF, extra);
		hw.extra = 0x8000;
	}
	for (const struct Place* p = m->places; p < m->places + PLACES && p->what; p++) {
		if (p->what == MEMORY) {
			map(p->first, p->last, extra + hw.extra);
			hw.extra += (p->last + 1 - p->first) / 2;
		} else if (p->what == LIST || p->what == LIST_PICKED) {
			hw.list = m->quirk == SLAMPIC2 ? board.ram : board.objects;
			map(p->first, p->last, hw.list);
			if (p->what == LIST_PICKED) {
				arc68kMap(&bus, p->first, p->first + 0xFFF, hw.list, NULL);
			}
		}
	}

	arcOutput.width = CPSVIDEO_WIDTH, arcOutput.height = CPSVIDEO_HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / (double) hw.frame;
	arcOutput.soundRate = hasZ80() ? capSoundRate() : MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.graphics, sizeof(board.graphics), 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) video.a, sizeof(video.a), 0x800100 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) video.b, sizeof(video.b), 0x800140 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) (m->quirk == SLAMPIC2 ? board.ram : board.objects), sizeof(board.objects), 0x990000 };
	bool saves = false;
	for (unsigned i = 0; i < PLACES; i++) {
		saves |= m->places[i].what == EEPROM;
	}
	if (saves) {
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&video, sizeof(video), NULL);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStatePart(extra, hw.extra * sizeof(extra[0]), NULL);
	if (m->sound == WITH_PIC) {
		arcStreamPart(&voice);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void power(void) {
	static const struct {
		uint8_t at;
		uint16_t data;
	} first[] = { { A_OBJECTS, 0x9200 }, { A_MAP1, 0x9000 }, { A_MAP2, 0x9040 }, { A_MAP3, 0x9080 }, { A_ROWS, 0x9100 } };
	memset(&board, 0, sizeof(board));
	memset(extra, 0, sizeof(extra));
	clocksSet();
	hw.config.likeMame = arcMameLike;
	cpsVideoReset(&video, &hw.config);
	for (unsigned i = 0; i < sizeof(first) / sizeof(first[0]); i++) {  // (MAME's; nobody knows what a board has there)
		*reg(video.a, first[i].at) = first[i].data;
	}
	if (hw.machine->quirk == SGYXZ) {                        // (its program never writes them: MAME's guess)
		*reg(video.b, hw.machine->over[2]) = *reg(video.b, hw.machine->over[3]) = 0x1FF;
	}
	board.list = hw.machine->list;
	eepromPower(&eeprom, false);
	if (hasZ80()) {
		capSoundPower();
		if (hw.machine->sound != ONLY_VOICES) {
			bankSet(0);
		}
	} else if (hw.machine->sound == WITH_PIC) {
		oki6295Power(&board.oki, true);
		board.oki.bank = 0u - OKI_FIXED;
		arcStreamSet(&voice, (double) OKI_HERTZ / oki6295Clocks(true), MIX_HERTZ, 0.30 * 16);
		pic16c5xPower(&board.pic, &hw.pic);
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                                // (MAME's first blank starts as it does, and nobody is told of it)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n;
	board.clock.hertz = hw.machine->megahertz * UINT64_C(10000) * arcCpuPercent;
	board.asks |= !board.late;
	board.late = 0;
	interrupts();
	if (hw.machine->kind == CPS_A) {
		linesRun();
	} else {
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, hw.frame));
		show();
	}
	if (hasZ80()) {
		n = capSoundFrame(hw.frame, sums);
	} else {
		n = (unsigned) arcCycles(&board.mixClock, hw.frame);
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		if (hw.machine->sound == WITH_PIC) {
			picTo(hw.frame);
			voicesTo(hw.frame);
			arcStreamMix(&voice, sums, n);
			oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, hw.frame));
			board.pic.clock -= hw.plays ? arcClockFrame(&board.picClock, hw.frame) : 0;
		}
		arcClockFrame(&board.mixClock, hw.frame);
	}
	arcSoundFinish(sums, n);
	eepromFrame(&eeprom, (int32_t) (hw.frame / (BASE_HERTZ / 1000000)));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.frame));
}

static void mode(void) {
}

const struct ArcBoard cpsCopyBoard = { "copies of Capcom's CPS1", load, unload, power, frame, mode };
