/* Copyright (c) Brad Oliver
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/espial.cpp (BSD-3-Clause). */

#include "espial.h"
#include "beats.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// Two Z80s that leave each other bytes in two latches, a map of 32 columns of 32 or 64 tiles, each of which scrolls by itself, and 16 sprites of 16 x 16
// dots, or two of them one above the other. All of it comes from 12 MHz.
enum { MAIN_HERTZ = 3000000, PSG_HERTZ = 1500000, FIRST = 16, BLANK = 240, COLUMNS = 32, SPRITES = 16 };
enum { MAME_HERTZ = 59 * ORCA_LINES * ORCA_DOTS };
enum { MAIN, SOUND };                                 // processors
enum { IN0, DSW1, IN1, IN2 };                         // ports
enum { TO_SOUND, TO_MAIN, NMI_ON, SOUND_NMI_ON, TURNED };  // small.registers
// small.ram: the map's memories, in which netwars has the lists too; but those are kept apart, as on espial.
enum { RAM, RAM_SIZE = 0x800, RAM_AT = 0x5800, CODES = 0x0800, HOW = 0x1000, COLORS = 0x1800, PART = 0x800, SOUND_RAM = 0x2400, SOUND_SIZE = 0x400 };
enum { LIST_0 = 0x2800, LIST_1 = 0x2820, SCROLLS = 0x2840, LIST_2 = 0x2860, RAM_ALL = 0x2880 };
enum { SHORT = 0x400 };                               // so far into them espial has its map

static struct OrcaBeats beats;                        // the state, beside small's
static const struct OrcaBeat beatsOf[] = { { 0xFE, 64 }, { 0xF8, 8 }, { 0, 0 } };
static struct {
	struct ArcTiles tiles, sprites;
	unsigned rows, from;                              // the map's, and where in its memories it begins
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = small.registers[TURNED];
}

static uint8_t* videoAt(uint16_t at) {                // of what is between 8000 and 97FF, or NULL
	unsigned const page = at >> 11 & 3, n = at & 0x7FF;
	if (at < 0x8000 || page == 3) {
		return NULL;
	}
	if (n < 0x40) {
		switch (page) {
		case 0: return n < 0x20 ? small.ram + LIST_0 + n : hw.from ? NULL : small.ram + CODES + n;
		case 1: return n < 0x10 ? small.ram + LIST_2 + n : hw.from ? NULL : small.ram + HOW + n;
		default: return small.ram + LIST_1 + n;       // and the scrolls behind it
		}
	}
	return n >= hw.from ? small.ram + CODES + page * PART + n : NULL;
}

static uint8_t mainRead(uint16_t at) {
	const uint8_t* const video = videoAt(at);
	if (video) {
		return hw.from && at >= 0x8800 && at < 0x8810 ? 0 : *video;  // (espial can't read this list)
	}
	switch (at) {
	case 0x6081: return smallPort(IN0);
	case 0x6082: return smallPort(DSW1);
	case 0x6083: return smallPort(IN1);
	case 0x6084: return smallPort(IN2);
	case 0x6090:
		smallTo(SOUND);
		return small.registers[TO_MAIN];
	case 0x7000: smallWatchdog(); return 0;
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	uint8_t* const video = videoAt(at);
	if (video) {
		*video = data;
		return;
	}
	switch (at) {
	case 0x6090:
		smallTo(SOUND);
		small.registers[TO_SOUND] = data;
		smallIrq(SOUND, true);
		break;
	case 0x7000: smallWatchdog(); break;
	case 0x7100: small.registers[NMI_ON] = arcMameLike || !(data & 1); break;  // (by a slip MAME never turns it off again)
	case 0x7200:
		small.registers[TURNED] = data != 0;
		turnSet();
		break;
	default: break;
	}
}

static uint8_t soundRead(uint16_t at) {
	if (at != 0x6000) {
		return 0;
	}
	smallIrq(SOUND, false);
	return small.registers[TO_SOUND];
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x4000) {
		small.registers[SOUND_NMI_ON] = data & 1;
	} else if (at == 0x6000) {
		small.registers[TO_MAIN] = data;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) < 2) {
		smallSoundWrite(0, port & 1, data);
		orcaBeatsWrite(&beats, beatsOf, port & 1, data);
	}
}

static void nmi(unsigned cpu) {
	smallNmi(cpu, true);
	smallNmi(cpu, false);
}

static void line(unsigned n) {
	if (n == BLANK) {
		if (small.registers[NMI_ON]) {
			nmi(MAIN);
		}
		smallIrqOnce(MAIN);
	}
	if (orcaBeatsLine(&beats) && small.registers[SOUND_NMI_ON]) {
		nmi(SOUND);
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = hw.from + row * COLUMNS + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { (small.ram[CODES + at] | (how & 3u) << 8) % hw.tiles.count, orcaPens[small.ram[COLORS + at] & (ORCA_SETS - 1)],
		how & 4, how & 8 };
}

// (The whole picture is turned at its end. The program itself gives other places across then: hence those from the other side.)
static void show(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, COLUMNS, (uint16_t) hw.rows, cell };
	const uint8_t* const lists[3] = { small.ram + LIST_0, small.ram + LIST_1, small.ram + LIST_2 };
	int16_t scrolls[COLUMNS];
	for (unsigned i = 0; i < COLUMNS; i++) {
		scrolls[i] = small.ram[SCROLLS + i];
	}
	smallLayerColumns(p, NULL, &map, 0, scrolls);
	for (unsigned i = 0; i < SPRITES; i++) {
		unsigned const code = lists[0][i] >> 1;
		const uint16_t* const pens = orcaSpritePens[lists[1][i + SPRITES] & (ORCA_SETS - 1)];
		int const across = lists[0][i + SPRITES], x = smallHw.turnX ? 240 - across : across, y = 240 - lists[1][i];
		bool const flipX = lists[2][i] & 4, flipY = lists[2][i] & 8, tall = lists[0][i] & 1;
		if (tall) {
			smallSprite(p, &hw.sprites, code % hw.sprites.count, pens, flipX, flipY, x, y - 16);
		}
		smallSprite(p, &hw.sprites, (code + tall) % hw.sprites.count, pens, flipX, flipY, x, y);
	}
}

static void beatsLoaded(void) {
	orcaBeatsLoaded(&beats);
}

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x10000);
	const uint8_t* const program = smallRom(SOUND, 0, 0x2000);
	const struct ArcMemory* const sprites = arcMemory("sprites");
	bool const tall = !strcmp(smallHw.machine->name, "netwars");
	hw.rows = tall ? 64 : 32, hw.from = tall ? 0 : SHORT;
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };  // (after espial's shorter maps there is nothing)
	arcWatched[1] = (struct ArcWork) { small.ram + CODES + hw.from, PART, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + HOW + hw.from, PART, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + COLORS + hw.from, PART, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + LIST_0, 0x20, 0 };
	arcWatched[5] = (struct ArcWork) { small.ram + LIST_1, 0x40, 0 };
	arcWatched[6] = (struct ArcWork) { small.ram + SOUND_RAM, SOUND_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, RAM_AT };
	arcStatePart(&beats, sizeof(beats), beatsLoaded);
	if (!rom || !program || !sprites) {
		return false;
	}
	smallMap(MAIN, 0x0000, tall ? 0x3FFF : 0x4FFF, rom, NULL);
	if (!tall) {
		smallMap(MAIN, 0xC000, 0xCFFF, rom + 0xC000, NULL);
	}
	smallMap(MAIN, RAM_AT, RAM_AT + RAM_SIZE - 1, small.ram + RAM, small.ram + RAM);
	smallMap(SOUND, 0x0000, 0x1FFF, program, NULL);
	smallMap(SOUND, 0x2000, 0x23FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	orcaPensSet();
	return orcaColors() && orcaTiles(&hw.tiles, "tiles", 0, 0, 8, 8, 0, false)
		&& orcaTiles(&hw.sprites, "sprites", 0, 0, 16, 16, (uint32_t) sprites->size / 2, false);
}

static void power(void) {
	memset(&beats, 0, sizeof(beats));
}

static const struct SmallChip chips[] = { { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.5 }, { .kind = SMALL_S_END } };

#define MACHINE .hertz = ORCA_HERTZ_12, .dots = ORCA_DOTS, .lines = ORCA_LINES, .mameHertz = MAME_HERTZ, .mameLines = ORCA_LINES, .width = 256, \
	.first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .power = power, .line = line, \
	.map = turnSet, .show = show, .chips = chips, .ramAt = RAM_AT, .ports = { "IN0", "DSW1", "IN1", "IN2" }, \
	.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false }, \
		{ SMALL_Z80, MAIN_HERTZ, "audiocpu", soundRead, soundWrite, NULL, soundOut, false } }

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "espial" },
	{ MACHINE, .name = "netwars" },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard espialBoard = { "Orca espial", load, smallUnload, smallPower, smallFrame, smallMode };
