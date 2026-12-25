/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko16.cpp and kaneko16_v.cpp (BSD-3-Clause). */

// Kaneko's 16-bit boards of 1991 to 1995 (BW-002, Z00FC-02, Z02AT-002, Z01DK-002, Z09AF-003 and -005): a 68000 at 12 or 16 MHz, one or two VIEW2s with
// two maps of tiles each, a chip for sprites, on one board a picture of 32,768 colors behind it all; two YM2149s and an MSM6295 or two of those, played by
// the 68000 itself, or a Z80 with a YM2151; and on the later ones a protection processor with the EEPROM.

#include "kaneko16.h"
#include "calc.h"
#include "dog.h"
#include "kanguard.h"
#include "kanspr.h"
#include "side.h"
#include "view2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LINE = 512, HERTZ = 8000000, LINES = 264 };  // 15.625 kHz and 59.19 Hz, as they were measured
enum { RAM = 0x8000, MORE = 0xC000, COLORS = 0x8000, LIST = 0x1000, HIGH = 256, HIGHS = 32 };
enum Kind { MAIN_RAM, GUARD_RAM, MORE_RAM, PALETTE, SPRITES, SPRITES_CROSSED, SPRITE_CHIP, SPRITE_CHIP_CROSSED, SPRITE_CHIP_2, MAPS, MAPS_2, MAP_CHIP, MAP_CHIP_2, PSG,
	PSG_2, VOICE, VOICE_MIRROR, VOICE_2, CALC, PORTS, LOCKS, LOCKS_AND_SETTINGS, SHOWN, GUARD, BANK, BANK_2, BANKS, COMMAND, HIGH_SCROLL, HIGH_LIGHT, HIGH_WHICH, DOG };
struct Place {
	uint32_t first, last;
	enum Kind kind;
};
static const struct Place berlwall[] = { { 0x200000, 0x20FFFF, MAIN_RAM }, { 0x30E000, 0x30FFFF, SPRITES_CROSSED }, { 0x400000, 0x400FFF, PALETTE },
	{ 0x480000, 0x480001, HIGH_SCROLL }, { 0x500000, 0x500001, HIGH_LIGHT }, { 0x580000, 0x580001, HIGH_WHICH }, { 0x600000, 0x60003F, SPRITE_CHIP_CROSSED },
	{ 0x680000, 0x680005, PORTS }, { 0x700000, 0x700001, LOCKS }, { 0x780000, 0x780001, DOG }, { 0x800000, 0x80001F, PSG }, { 0x800200, 0x80021F, PSG_2 }, { 0x800400, 0x800401, VOICE_MIRROR },
	{ 0xC00000, 0xC03FFF, MAPS }, { 0xD00000, 0xD0001F, MAP_CHIP }, { 0, 0, MAIN_RAM } };
static const struct Place bakubrkr[] = { { 0x100000, 0x10FFFF, MAIN_RAM }, { 0x400000, 0x40001F, PSG }, { 0x400200, 0x40021F, PSG_2 }, { 0x400400, 0x400401, VOICE },
	{ 0x500000, 0x503FFF, MAPS }, { 0x580000, 0x583FFF, MAPS_2 }, { 0x600000, 0x601FFF, SPRITES }, { 0x700000, 0x700FFF, PALETTE }, { 0x800000, 0x80001F, MAP_CHIP },
	{ 0x900000, 0x90001F, SPRITE_CHIP }, { 0xA80000, 0xA80001, DOG }, { 0xB00000, 0xB0001F, MAP_CHIP_2 }, { 0xD00000, 0xD00001, LOCKS_AND_SETTINGS },
	{ 0xE00000, 0xE00007, PORTS },
	{ 0, 0, MAIN_RAM } };
static const struct Place mgcrystl[] = { { 0x300000, 0x30FFFF, MAIN_RAM }, { 0x400000, 0x40001F, PSG }, { 0x400200, 0x40021F, PSG_2 }, { 0x400400, 0x400401, VOICE },
	{ 0x500000, 0x500FFF, PALETTE }, { 0x600000, 0x603FFF, MAPS }, { 0x680000, 0x683FFF, MAPS_2 }, { 0x700000, 0x701FFF, SPRITES }, { 0x800000, 0x80001F, MAP_CHIP },
	{ 0x900000, 0x90001F, SPRITE_CHIP }, { 0xA00000, 0xA00001, DOG }, { 0xB00000, 0xB0001F, MAP_CHIP_2 }, { 0xC00000, 0xC00005, PORTS },
	{ 0xD00000, 0xD00001, LOCKS_AND_SETTINGS },
	{ 0, 0, MAIN_RAM } };
static const struct Place blazeon[] = { { 0x300000, 0x30FFFF, MAIN_RAM }, { 0x500000, 0x500FFF, PALETTE }, { 0x600000, 0x603FFF, MAPS }, { 0x700000, 0x700FFF, SPRITES },
	{ 0x800000, 0x80001F, MAP_CHIP }, { 0x900000, 0x90001F, SPRITE_CHIP }, { 0x980000, 0x98001F, SPRITE_CHIP_2 }, { 0xC00000, 0xC00007, PORTS },
	{ 0xD00000, 0xD00001, LOCKS }, { 0xE00000, 0xE00001, COMMAND }, { 0, 0, MAIN_RAM } };
static const struct Place gtmr[] = { { 0x100000, 0x10FFFF, MAIN_RAM }, { 0x200000, 0x20FFFF, GUARD_RAM }, { 0x2A0000, 0x2A0001, GUARD }, { 0x2B0000, 0x2B0001, GUARD },
	{ 0x2C0000, 0x2C0001, GUARD }, { 0x2D0000, 0x2D0001, GUARD }, { 0x300000, 0x30FFFF, PALETTE }, { 0x310000, 0x327FFF, MORE_RAM }, { 0x400000, 0x401FFF, SPRITES },
	{ 0x500000, 0x503FFF, MAPS }, { 0x580000, 0x583FFF, MAPS_2 }, { 0x600000, 0x60001F, MAP_CHIP }, { 0x680000, 0x68001F, MAP_CHIP_2 },
	{ 0x700000, 0x70001F, SPRITE_CHIP }, { 0x800000, 0x800001, VOICE }, { 0x880000, 0x880001, VOICE_2 }, { 0x900000, 0x900039, CALC }, { 0xA00000, 0xA00001, DOG },
	{ 0xB00000, 0xB00007, PORTS }, { 0xB80000, 0xB80001, LOCKS }, { 0xC00000, 0xC00001, SHOWN }, { 0xE00000, 0xE00001, BANK }, { 0xE80000, 0xE80001, BANK_2 },
	{ 0, 0, MAIN_RAM } };
static const struct Place shogwarr[] = { { 0x100000, 0x10FFFF, MAIN_RAM }, { 0x200000, 0x20FFFF, GUARD_RAM }, { 0x280000, 0x280001, GUARD }, { 0x290000, 0x290001, GUARD },
	{ 0x2B0000, 0x2B0001, GUARD }, { 0x2D0000, 0x2D0001, GUARD }, { 0x380000, 0x380FFF, PALETTE }, { 0x400000, 0x400001, VOICE }, { 0x480000, 0x480001, VOICE_2 },
	{ 0x580000, 0x581FFF, SPRITES }, { 0x600000, 0x603FFF, MAPS }, { 0x800000, 0x80001F, MAP_CHIP }, { 0x900000, 0x90001F, SPRITE_CHIP }, { 0xA00000, 0xA0007F, CALC },
	{ 0xA80000, 0xA80001, DOG }, { 0xB80000, 0xB80007, PORTS }, { 0xE00000, 0xE00001, BANKS }, { 0, 0, MAIN_RAM } };

// What an MSM6295 sees of its ROMs: all of them; an upper half that is switched; an upper quarter for the first and all for the second, by a register
// each or both by one; and the same with a half for the second
enum Banks { WHOLE, HALF, QUARTER, QUARTER_SAME, QUARTER_AND_HALF };
enum { LOCKED_LOW, LOCKED_HIGH };                    // how the coins' locks are told
enum Wheel { NO_WHEEL, WHEEL, WHEEL_2 };
#define TWO_VOICES { .oki = { { "oki1", 2000000, false, 0.5 }, { "oki2", 2000000, false, 0.5 } } }
static const struct Machine {
	const char* name;
	uint32_t hertz;                                  // the 68000's
	const struct Place* places;
	const char* ports[4];
	double rate;                                     // MAME's frames a second
	uint16_t lines, left, top, width, height;        // MAME's lines, and what is seen of them
	struct { uint8_t count, down; int8_t turnedRight, turnedDown; uint8_t right; bool under; } maps;
	struct { bool second, own; int16_t right, down; uint8_t over[4]; } sprites;
	uint16_t across;
	enum KanGuardKind guard;
	enum CalcKind calc;
	uint8_t locks;
	enum Wheel wheel;
	enum Banks banks;
	uint8_t bankBits[2];
	struct Side sound;
} machines[] = {
	{ "berlwall", 12000000, berlwall, { "P1", "P2", "SYSTEM", "UNK" }, 60, 256, 0, 16, 256, 224, { 1, 8, 0, 0, 0x5B, false }, { false, false, 0, -64, { 1, 2, 3, 8 } }, 256,
		KANGUARD_NONE, CALC1, LOCKED_LOW, NO_WHEEL, WHOLE, { 0, 0 },
		{ .psgs = 2, .psgHertz = 1000000, .psgGain = 0.25, .oki = { { "oki1", 2000000, false, 0.5 } } } },
	{ "bakubrkr", 12000000, bakubrkr, { "P1", "P2", "SYSTEM", "UNK" }, 59, 256, 0, 16, 256, 224, { 2, 8, 0, 16, 0x5B, false }, { false, false, 0, 0, { 8, 8, 8, 8 } }, 256,
		KANGUARD_NONE, CALC1, LOCKED_HIGH, NO_WHEEL, HALF, { 7, 0 },
		{ .psgs = 2, .psgHertz = 2000000, .psgGain = 0.25, .oki = { { "oki1", 2000000, true, 0.5 } } } },
	{ "mgcrystl", 12000000, mgcrystl, { "DSW_P1", "P2", "SYSTEM", "UNK" }, 60, 256, 0, 16, 256, 224, { 2, 8, 0, 16, 0x5B, true }, { false, false, 0, 0, { 2, 3, 5, 7 } }, 256,
		KANGUARD_NONE, CALC1, LOCKED_HIGH, NO_WHEEL, WHOLE, { 0, 0 },
		{ .psgs = 2, .psgHertz = 2000000, .psgGain = 0.25, .oki = { { "oki1", 2000000, true, 0.5 } } } },
	{ "blazeon", 12000000, blazeon, { "DSW2_P1", "DSW1_P2", "UNK", "SYSTEM" }, 60, 240, 0, 0, 320, 232, { 1, 8, 0, -8, 0x33, false },
		{ false, false, -0x680, 0, { 1, 2, 8, 8 } }, 512, KANGUARD_NONE, CALC1, LOCKED_LOW, NO_WHEEL, WHOLE, { 0, 0 },
		{ .hertz = 4000000, .latch = SIDE_NMI, .chip = SIDE_2151, .chips = 1, .chipHertz = 4000000, .gain = 1.0, .stereo = true } },
	{ "wingforc", 16000000, blazeon, { "DSW2_P1", "DSW1_P2", "UNK", "SYSTEM" }, 59.1854, 240, 0, 0, 320, 224, { 1, 9, 0, -16, 0x33, false },
		{ false, false, -0x680, 0, { 1, 2, 8, 8 } }, 512, KANGUARD_NONE, CALC1, LOCKED_LOW, NO_WHEEL, HALF, { 3, 0 },
		{ .hertz = 4000000, .latch = SIDE_NMI, .chip = SIDE_2151, .chips = 1, .chipHertz = 4000000, .gain = 0.2, .oki = { { "oki1", 1000000, true, 0.5 } } } },
	{ "gtmr", 16000000, gtmr, { "P1", "P2", "SYSTEM", "UNK" }, 60, 240, 0, 0, 320, 240, { 2, 0, 0, 0, 0x33, false }, { true, false, 0, 0, { 1, 2, 3, 8 } }, 512,
		TOYBOX_FIRST, TOYBOX, LOCKED_LOW, WHEEL, QUARTER, { 15, 1 }, TWO_VOICES },
	{ "gtmre", 16000000, gtmr, { "P1", "P2", "SYSTEM", "UNK" }, 60, 240, 0, 0, 320, 240, { 2, 0, 0, 0, 0x33, false }, { true, false, 0, 0, { 1, 2, 3, 8 } }, 512,
		TOYBOX_LATER, TOYBOX, LOCKED_LOW, WHEEL, QUARTER, { 15, 1 }, TWO_VOICES },
	{ "gtmr2", 16000000, gtmr, { "P1", "P2", "SYSTEM", "EXTRA" }, 60, 240, 0, 0, 320, 240, { 2, 0, 0, 0, 0x33, false }, { true, false, 0, 0, { 1, 2, 3, 8 } }, 512,
		TOYBOX_LATER, TOYBOX, LOCKED_LOW, WHEEL_2, QUARTER, { 15, 1 }, TWO_VOICES },
	{ "bloodwar", 16000000, gtmr, { "P1", "P2", "SYSTEM", "EXTRA" }, 60, 240, 0, 0, 320, 240, { 2, 0, 0, 0, 0x33, false }, { true, false, 0, 0, { 2, 3, 5, 7 } }, 512,
		TOYBOX_FIRST, TOYBOX, LOCKED_HIGH, NO_WHEEL, QUARTER, { 15, 3 }, TWO_VOICES },
	{ "shogwarr", 12000000, shogwarr, { "P1", "P2", "SYSTEM", "UNK" }, 59.1854, 240, 40, 16, 256, 224, { 1, 8, 16, 16, 0x5B, true },
		{ false, true, 0xA00, -64, { 1, 3, 5, 7 } }, 512, KANGUARD_CALC3, TOYBOX, LOCKED_LOW, NO_WHEEL, QUARTER_SAME, { 15, 15 }, TWO_VOICES },
	{ "brapboys", 12000000, shogwarr, { "P1", "P2", "SYSTEM", "UNK" }, 59.1854, 240, 40, 16, 256, 224, { 1, 8, 16, 16, 0x5B, true },
		{ false, true, 0xA00, -64, { 1, 3, 5, 7 } }, 512, KANGUARD_CALC3, CALC3, LOCKED_LOW, NO_WHEEL, QUARTER_AND_HALF, { 15, 15 }, TWO_VOICES },
};

static struct {
	const struct Machine* machine;
	const uint32_t *ports[4], *switches[2], *wheels[3], *extra;
	const uint8_t* program;
	struct View2Wiring maps[2];
	struct KanSpritesWiring sprites;
	struct KanGuardWiring guard;
	uint8_t levels[VIEW2_DEPTHS];
	uint16_t* high;                 // the 32 pictures of 256 x 256 dots
	uint32_t ticks, lines, blank;
	uint32_t voices[2];             // the MSM6295s' ROMs
} hw;
static struct {
	struct Arc68k m68;
	struct ArcClock clock;
	struct Dog dog;                 // (it sleeps until the program first shows a sign of life)
	uint16_t ram[RAM], shared[RAM], more[MORE], color[COLORS];
	uint16_t list[LIST], taken[LIST];
	uint16_t second[KANSPR_REGISTERS];
	uint16_t shown, highScroll;
	uint8_t highWhich, highLight;
	uint8_t bank[2];
	uint8_t asks[6];                // each level of interrupt
	uint8_t late;
	uint8_t spare[1];
} board;
static struct View2 maps[2];
static struct KanSprites sprites;
static struct Calc calc;
static struct KanGuard guard;
static struct Eeprom settings;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * 1000000 / hw.ticks);
}

// --- What the sound chips have at their pins ---

static uint32_t least(uint32_t a, uint32_t b) {
	return a < b ? a : b;
}

static uint32_t voicePlace(unsigned n, uint32_t at) {
	enum { SIXTEENTH = 0x10000, EIGHTH = 0x20000, ALL = 0x40000 };
	uint32_t const bank = board.bank[n], size = hw.voices[n];
	switch (hw.machine->banks) {
	case HALF: return at < EIGHTH ? at : least(EIGHTH * (1 + bank), size - EIGHTH) + at % EIGHTH;
	case QUARTER:
		if (n) {
			return bank * ALL + at;
		}
		return at < 3 * SIXTEENTH ? at : (bank < 3 ? 3 : bank) * SIXTEENTH + at % SIXTEENTH;
	case QUARTER_SAME: case QUARTER_AND_HALF:
		if (!n) {
			return at < 3 * SIXTEENTH ? at : least(SIXTEENTH * (3 + bank), size - SIXTEENTH) + at % SIXTEENTH;
		}
		return hw.machine->banks == QUARTER_SAME ? bank * ALL + at : at < EIGHTH ? at : least(EIGHTH * (1 + bank), size - EIGHTH) + at % EIGHTH;
	default: return at;
	}
}

static void bankSet(uint64_t ticks, unsigned n, uint8_t bank) {
	sideOkiTo(ticks, n);
	board.bank[n] = bank & hw.machine->bankBits[n];
}

static uint8_t switchesIn(unsigned port) {
	return (uint8_t) *hw.switches[port];
}

static uint8_t settingsIn(unsigned port) {
	return port ? 0xFF : eepromOut(&settings, microseconds(nowTicks()));
}

static void bankOut(unsigned port, uint8_t data) {
	if (port) {
		bankSet(nowTicks(), 0, data);
	}
}

static void selectOut(unsigned port, uint8_t data) {
	if (port) {
		eepromSet(&settings, data, settings.clock, false, microseconds(nowTicks()));
	}
}

// --- The Z80 ---

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x02: case 0x03: return sideChipRead(sideNow(), 0, port & 1);
	case 0x06: return sideTake();
	case 0x0A: return hw.machine->sound.oki[0].tag ? sideOkiRead(sideNow(), 0) : 0;
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	uint8_t const at = port & 0xFF;
	if (at == 0x02 || at == 0x03) {
		sideChipWrite(sideNow(), 0, at & 1, data);
	} else if (at == 0x0A && hw.machine->sound.oki[0].tag) {
		sideOkiWrite(sideNow(), 0, data);
	} else if (at == 0x0C && hw.machine->sound.oki[0].tag) {
		bankSet(sideNow(), 0, data);
	}
}

// --- The 68000's bus ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static const struct Place* placeOf(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->last; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

// The first board has its sprites' memory's address lines, and their chip's, crossed.
static unsigned listCrossed(unsigned at) {
	return ((at & 3) | (at >> 1 & 0x7FC) | (at & 4) << 9) ^ 0x800;
}

static unsigned chipCrossed(unsigned at) {
	return (at & 3) | (at >> 1 & 0xC);
}

static uint16_t wheelRead(void) {
	uint32_t const how = *hw.guard.port;
	if (hw.machine->wheel == WHEEL) {
		return (uint16_t) *hw.wheels[how >> 12 & 1];
	}
	switch (how & 0x1800) {
	case 0x0000: return (uint16_t) *hw.wheels[0];
	case 0x1000: return (uint16_t) (*hw.wheels[1] << 8);
	case 0x0800: return (uint16_t) (*hw.wheels[2] << 8);
	default: return 0xFFFF;
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	(void) mask;
	if (!p) {
		if (hw.machine->wheel && address < 0x100000) {
			return address >= 0xFFFFE ? wheelRead() : ((const uint16_t*) hw.program)[address / 2];
		}
		return 0;
	}
	switch (p->kind) {
	case SPRITES_CROSSED: return board.list[listCrossed(at)];
	case SPRITE_CHIP: return sprites.registers[at];
	case SPRITE_CHIP_CROSSED: return at & 4 ? 0 : sprites.registers[chipCrossed(at)];
	case SPRITE_CHIP_2: return board.second[at];
	case MAP_CHIP: case MAP_CHIP_2: return maps[p->kind == MAP_CHIP_2].registers[at];
	case PSG: case PSG_2:
		sidePsgWrite(nowTicks(), p->kind == PSG_2, true, (uint8_t) at);
		return sidePsgRead(nowTicks(), p->kind == PSG_2);
	case VOICE: case VOICE_2: return sideOkiRead(nowTicks(), p->kind == VOICE_2);
	case VOICE_MIRROR: return (uint16_t) (sideOkiRead(nowTicks(), 0) * 0x101);
	case CALC: return calcRead(&calc, hw.machine->calc, at);
	case PORTS: return (uint16_t) (*hw.ports[at] & (hw.machine->wheel == WHEEL_2 && at == 1 ? *hw.extra | ~0x7100u : ~0u));
	case HIGH_SCROLL: return board.highScroll;
	case HIGH_LIGHT: return board.highLight;
	case HIGH_WHICH: return board.highWhich;
	case DOG: dogHears(&board.dog, nowTicks(), hw.ticks); return 0;
	default: return 0;
	}
}

static void locksSet(uint8_t data) {
	arcCoinLocks(3, hw.machine->locks == LOCKED_HIGH ? data & 0x80 ? 3 : 0 : (unsigned) ~data >> 2 & 3);
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	bool const low = mask & 0x00FF, high = mask & 0xFF00;
	switch (p ? p->kind : MAIN_RAM) {
	case SPRITES_CROSSED: put(&board.list[listCrossed(at)], data, mask); break;
	case SPRITE_CHIP: put(&sprites.registers[at], data, mask); break;
	case SPRITE_CHIP_CROSSED:
		if (!(at & 4)) {
			put(&sprites.registers[chipCrossed(at)], data, mask);
		}
		break;
	case SPRITE_CHIP_2: put(&board.second[at], data, mask); break;
	case MAP_CHIP: case MAP_CHIP_2: put(&maps[p->kind == MAP_CHIP_2].registers[at], data, mask); break;
	case DOG: dogHears(&board.dog, nowTicks(), hw.ticks); break;
	case PSG: case PSG_2:
		// (Its registers are at odd addresses, and one program writes to an even one.)
		sidePsgWrite(nowTicks(), p->kind == PSG_2, true, (uint8_t) at);
		sidePsgWrite(nowTicks(), p->kind == PSG_2, false, (uint8_t) (low ? data : data >> 8));
		break;
	case VOICE: case VOICE_2: case VOICE_MIRROR:
		if (low || p->kind == VOICE_MIRROR) {
			sideOkiWrite(nowTicks(), p->kind == VOICE_2, (uint8_t) (low ? data : data >> 8));
		}
		break;
	case CALC: calcWrite(&calc, hw.machine->calc, at, data); break;
	case LOCKS: case LOCKS_AND_SETTINGS:
		if (high) {
			locksSet((uint8_t) (data >> 8));
		}
		if (low && p->kind == LOCKS_AND_SETTINGS) {
			eepromSet(&settings, settings.selected, data & 1, data & 2, microseconds(nowTicks()));
		}
		break;
	case SHOWN: put(&board.shown, data, mask); break;
	case GUARD: {
		static const uint8_t which[16] = { [0xA] = 0, [0xB] = 1, [0xC] = 2, [0xD] = 3 }, later[16] = { [0x8] = 0, [0x9] = 1, [0xB] = 2, [0xD] = 3 };
		kanGuardWrite(&guard, &hw.guard, (hw.guard.kind == KANGUARD_CALC3 ? later : which)[address >> 16 & 15], data, mask, board.shared, &settings);
		break;
	}
	case BANK: case BANK_2:
		if (low) {
			bankSet(nowTicks(), p->kind == BANK_2, (uint8_t) data);
		}
		break;
	case BANKS:
		if (low) {
			bankSet(nowTicks(), 0, data >> 4 & 15), bankSet(nowTicks(), 1, data & 15);
		}
		break;
	case COMMAND:
		if (high) {
			sideCommand(nowTicks(), (uint8_t) (data >> 8));
		}
		break;
	case HIGH_SCROLL: put(&board.highScroll, data, mask); break;
	case HIGH_LIGHT: board.highLight = low ? (uint8_t) data : board.highLight; break;
	case HIGH_WHICH: board.highWhich = low ? (uint8_t) data : board.highWhich; break;
	default: break;
	}
}

static void askSet(void) {
	int level = 5;
	while (level && !board.asks[level]) {
		level--;
	}
	arc68kIrq(&board.m68, level);
}

static void acknowledge(int level) {
	board.asks[level < 6 ? level : 0] = 0;
	askSet();
}

// --- The picture ---

static uint32_t colorOf(uint16_t x) {
	unsigned const green = x >> 10 & 31, red = x >> 5 & 31, blue = x & 31;
	return (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

// The board with a picture behind: which of the 32, from where, and how bright
static void highLine(int y, uint32_t* out) {
	const uint16_t* const picture = hw.high + (size_t) (board.highWhich & (HIGHS - 1)) * HIGH * HIGH;
	bool const turned = board.highWhich & HIGHS;
	int const right = (board.highScroll & 0xFF) - (turned ? 0x7F : 0x80), down = (board.highScroll >> 8) - (turned ? 0xF7 : 8);
	unsigned const row = (unsigned) (turned ? ~(y - down) : y - down) % HIGH;
	float const light = (float) (board.highLight / 255.0);
	for (int x = 0; x < hw.machine->width; x++) {
		uint32_t const c = colorOf(picture[row * HIGH + (unsigned) (turned ? ~(x - right) : x - right) % HIGH]);
		out[x] = (uint32_t) ((float) (c >> 16) * light) << 16 | (uint32_t) ((float) (c >> 8 & 0xFF) * light) << 8 | (uint32_t) ((float) (c & 0xFF) * light);
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	enum { NOTHING = 0xFFFF };
	const struct Machine* const m = hw.machine;
	for (int y = 0; y < m->height; y++) {
		uint16_t dots[KANSPR_WIDTH];
		uint8_t front[KANSPR_WIDTH] = { 0 };
		uint32_t* const out = arcPicture + y * m->width;
		uint16_t const back = hw.high ? NOTHING : hw.sprites.second ? 0x7F00 : 0;
		for (int x = 0; x < m->width; x++) {
			dots[x] = back;
		}
		if (board.shown) {
			for (unsigned i = 0; i < m->maps.count; i++) {
				view2Line(&maps[i], &hw.maps[i], y, m->width, dots, front);
			}
			kanSpritesLine(&sprites, &hw.sprites, y, dots, front, hw.levels);
		}
		if (hw.high) {
			highLine(y + m->top, out);
		}
		for (int x = 0; x < m->width; x++) {
			out[x] = dots[x] == NOTHING ? out[x] : colorOf(board.color[dots[x]]);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = hw.ticks;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	board.clock.rest %= hw.ticks;
	clocksSet();
	dogLoaded(&board.dog, hw.ticks);
	board.late &= 1;
	kanSpritesLoaded(&sprites);
	kanGuardLoaded(&guard);
	eepromLoaded(&settings);
	sideLoaded();
}

// The pictures lie in their ROMs with some bits of each color inverted or counted from elsewhere.
static bool highLoad(void) {
	const struct ArcMemory* const from = arcMemory("bitmap");
	if (!from) {
		return true;
	}
	hw.high = from->size >= HIGHS * HIGH * HIGH * 2 ? malloc(HIGHS * HIGH * HIGH * sizeof(uint16_t)) : NULL;
	if (!hw.high) {
		return false;
	}
	for (size_t i = 0; i < HIGHS * HIGH * HIGH; i++) {
		unsigned const data = from->data[2 * i] << 8 | from->data[2 * i + 1];
		unsigned red = data >> 6 & 31, green = data >> 11, blue = data >> 1 & 31;
		red ^= 9;
		green ^= green & 8 ? 0 : 16, green = (green - 1) & 31;
		blue ^= 3, blue ^= blue & 8 ? 0 : 16, blue = (blue + 2) & 31;
		if ((red & 16) && (blue & 16)) {
			green = (green - 1) & 31;  // (what it takes for one of the pictures)
		}
		hw.high[i] = (uint16_t) (green << 10 | red << 5 | blue);
	}
	return true;
}

static void settingsFirst(void) {
	// What two boards' EEPROMs have in them, without which the programs don't start
	static const uint16_t shogwarrs[64] = { [8] = 0x4B41, 0x4E45, 0x4B4F, 0x2F41, 0x544F, 0x5020, 0x3139, 0x3932, 0x4655, 0x4A49, 0x5941, 0x4D41, 0x2042, 0x5553, 0x5445,
		0x5220, 0x2053, 0x484F, 0x4755, 0x4E20, 0x5741, 0x5252, 0x494F, 0x5253, 0x636F, 0x7079, 0x7269, 0x6768, 0x7420, 0x4B41, 0x4E45, 0x4B4F, [55] = 0xFFFF,
		[60] = 0x0010, [63] = 0xFFFF };
	static const uint16_t brapboyss[35] = { [9] = 0x0005, 0x0006, 0x2030, 0x0003, 0x6818, 0x0101, 0x0101, 0x0101, 0x0001, 0x0004, 0x0008, 0x4B41, 0x4E45, 0x4B4F, 0x2020,
		0x4265, 0x2052, 0x6170, 0x2042, 0x6F79, 0x7300, 0x3030, 0x302E, 0x3038, 0x10FF };
	memset(settings.data, 0xFF, sizeof(settings.data));
	bool const first = !strcmp(hw.machine->name, "shogwarr");
	for (unsigned i = 0; hw.guard.kind == KANGUARD_CALC3 && i < 64; i++) {
		uint16_t const word = first ? shogwarrs[i] : i < 35 ? brapboyss[i] : i == 60 ? 0x0035 : 0xFFFF;
		settings.data[2 * i] = (uint8_t) (word >> 8), settings.data[2 * i + 1] = (uint8_t) word;
	}
}

// What the first board's sprite memory does besides crossing lines, two of its programs take for a copy of the board, later on in the game: MAME, and so
// arqCADE, has them skip the test, with the sum over the program that goes with it.
static void programSet(uint8_t* program) {
	static const struct { const char* init; uint32_t at; uint16_t sum; } skips[] = {
		{ "berlwall", 0x1A3EA, 0xC40D }, { "berlwallt", 0x1CF48, 0xAED4 }, { "berlwallk", 0x1CEB0, 0x8364 } };
	for (unsigned i = 0; i < sizeof(skips) / sizeof(skips[0]); i++) {
		if (!strcmp(arcGame.set->init, skips[i].init)) {
			program[skips[i].at] = 0x60, program[skips[i].at + 1] = 0x2C;
			program[0x3FFFE] = (uint8_t) (skips[i].sum >> 8), program[0x3FFFF] = (uint8_t) skips[i].sum;
		}
	}
}

static void* memoryOf(enum Kind kind) {
	switch (kind) {
	case MAIN_RAM: return board.ram;
	case GUARD_RAM: return board.shared;
	case MORE_RAM: return board.more;
	case PALETTE: return board.color;
	case SPRITES: return board.list;
	case MAPS: return maps[0].memory;
	case MAPS_2: return maps[1].memory;
	default: return NULL;
	}
}

static bool picturesLoad(void) {
	const struct Machine* const m = hw.machine;
	static const char* const tags[2] = { "view2_0", "view2_1" };
	for (unsigned i = 0; i < m->maps.count; i++) {
		hw.maps[i] = (struct View2Wiring) { .colors = m->sprites.second ? 0 : 0x400, .right = m->maps.right, .down = m->maps.down, .turnedRight = m->maps.turnedRight,
			.turnedDown = m->maps.turnedDown, .chip = (uint8_t) i, .chips = m->maps.count };
		if (!view2Load(&hw.maps[i], tags[i])) {
			return false;
		}
	}
	view2Levels(hw.levels, m->maps.count, m->maps.under);
	hw.sprites = (struct KanSpritesWiring) { .second = m->sprites.second, .own = m->sprites.own, .right = m->sprites.right, .down = m->sprites.down, .left = m->left,
		.width = m->width, .height = m->height, .across = m->across, .colors = m->sprites.second ? 0x4000 : 0 };
	memcpy(hw.sprites.over, m->sprites.over, sizeof(hw.sprites.over));
	return kanSpritesLoad(&hw.sprites, "kan_spr") && highLoad();
}

static bool partsLoad(void) {
	static struct PsgWiring psgs[2];
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	const struct ArcMemory* const voices[2] = { arcMemory("oki1"), arcMemory("oki2") };
	if (!program || program->size < 0x40000 || (m->wheel && program->size < 0x100000) || (m->sound.hertz && (!sound || sound->size < 0xC000)) || !picturesLoad()) {
		return false;
	}
	hw.guard.kind = m->guard;
	if (m->guard && !kanGuardLoad(&hw.guard)) {
		return false;
	}
	programSet(program->data);
	arcWordsToHost(program->data, program->size);
	hw.program = program->data;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	uint32_t const direct = m->wheel ? 0xFF000 : (uint32_t) (program->size < 0x100000 ? program->size : 0x100000);
	arc68kMap(&bus, 0x000000, direct - 1, program->data, NULL);
	for (const struct Place* p = m->places; p->last; p++) {
		void* const memory = memoryOf(p->kind);
		if (memory) {
			arc68kMap(&bus, p->first, p->last, memory, memory);
		}
		if (p->kind == MAIN_RAM) {
			arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), p->first };
		}
	}

	struct Side with = m->sound;
	hw.voices[0] = voices[0] ? (uint32_t) voices[0]->size : 0, hw.voices[1] = voices[1] ? (uint32_t) voices[1]->size : 0;
	with.ticks = hw.ticks, with.place = m->banks == WHOLE ? NULL : voicePlace;
	psgs[0] = (struct PsgWiring) { .yamaha = true, .steps = 4, .in = m->places == berlwall ? switchesIn : NULL, .out = m->places == bakubrkr ? bankOut : NULL };
	psgs[1] = (struct PsgWiring) { .yamaha = true, .steps = 4, .in = m->places == berlwall ? NULL : settingsIn, .out = m->places == berlwall ? NULL : selectOut };
	with.psg = psgs;
	if (!sideLoad(&with)) {
		return false;
	}
	if (m->sound.hertz) {
		sideBus.in = soundIn, sideBus.out = soundOut;
		arcZ80Map(&sideBus, 0x0000, 0xBFFF, sound->data, NULL);
		arcZ80Map(&sideBus, 0xC000, 0xDFFF, sideRam, sideRam);
	}
	return true;
}

static void unload(void) {
	arcTilesFree(&hw.maps[0].tiles);
	arcTilesFree(&hw.maps[1].tiles);
	arcTilesFree(&hw.sprites.tiles);
	free(hw.high);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const switches[2] = { "DSW1", "DSW2" }, *const wheels[3] = { "WHEEL0", "WHEEL1", "WHEEL2" };
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (hw.machine) {
		hw.lines = arcMameLike ? hw.machine->lines : LINES;
		hw.ticks = arcMameLike ? (uint32_t) (hw.machine->rate * hw.lines * LINE + 0.5) : HERTZ;
		hw.blank = (uint32_t) (hw.machine->top + hw.machine->height) % hw.lines;
	}
	if (!hw.machine || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(hw.machine->ports[i]);
		if (i < 3) {
			hw.wheels[i] = arcPort(wheels[i]);
		}
		if (i < 2) {
			hw.switches[i] = arcPort(switches[i]);
		}
	}
	hw.extra = arcPort("FAKE");
	settingsFirst();
	arcKept = (struct ArcKept) { settings.data, hw.machine->places == berlwall || hw.machine->places == blazeon ? 0 : sizeof(settings.data) };
	arcOutput.width = hw.machine->width, arcOutput.height = hw.machine->height;
	arcOutput.frameRate = (double) hw.ticks / LINE / hw.lines;
	arcOutput.aspect = 4.0 / 3.0;
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), arcWork.address };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) maps[0].memory, sizeof(maps[0].memory), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) maps[1].memory, sizeof(maps[1].memory), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcStatePart(maps, sizeof(maps), NULL);
	arcStatePart(&sprites, sizeof(sprites), NULL);
	arcStatePart(&calc, sizeof(calc), NULL);
	arcStatePart(&guard, sizeof(guard), NULL);
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(maps, 0, sizeof(maps));
	clocksSet();
	kanSpritesPower(&sprites);
	calcPower(&calc);
	kanGuardPower(&guard);
	eepromPower(&settings, EEPROM_WORDS);
	sidePower();
	board.shown = 1, board.highLight = 0xFF;
	arc68kPower(&board.m68, &bus);
	dogPower(&board.dog, false, hw.ticks);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void ask(int level) {
	board.asks[level] = 1;
	askSet();
}

static void lineReached(uint32_t line) {
	bool const calc3 = hw.guard.kind == KANGUARD_CALC3;
	if (line == 224) {
		// The list that is drawn was taken a frame ago.
		kanSpritesDraw(&sprites, &hw.sprites, board.taken, hw.machine->places == blazeon ? LIST / 2 : LIST);
		memcpy(board.taken, board.list, sizeof(board.taken));
		ask(calc3 ? 4 : 5);
	} else {
		ask(line == 64 ? calc3 ? 3 : 4 : calc3 ? 2 : 3);
	}
}

static void runTo(uint32_t ticks) {
	for (int64_t at = board.dog.bites; at <= ticks; at = board.dog.bites) {
		arc68kRun(&board.m68, &bus, arcCycles(&board.clock, (uint64_t) at));
		if (board.dog.bites == at) {
			sideReset((uint64_t) at);
			kanGuardPower(&guard);
			board.shown = 1;
			arc68kReset(&board.m68, &bus);
			dogPower(&board.dog, false, hw.ticks);
		}
	}
	arc68kRun(&board.m68, &bus, arcCycles(&board.clock, ticks));
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		kanGuardFrame(&guard, &hw.guard, board.shared, &settings);
	}
	for (uint32_t i = 0; i < hw.lines; i++) {
		uint32_t const line = (hw.blank + i) % hw.lines;
		if ((line == 64 || line == 144 || line == 224) && !(board.late && !i)) {
			runTo(i * LINE);
			lineReached(line);
		}
	}
	board.late = 0;
	uint32_t const end = hw.lines * LINE;
	runTo(end);
	unsigned const n = sideFrame(end, sums);
	show();
	arcSoundFinish(sums, n);
	eepromFrame(&settings, microseconds(end));
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, end));
	dogFrame(&board.dog, end);
}

static void mode(void) {
}

const struct ArcBoard kaneko16Board = { "Kaneko's 16-bit boards", load, unload, power, frame, mode };
