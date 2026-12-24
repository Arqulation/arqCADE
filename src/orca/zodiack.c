/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/zodiack.cpp (BSD-3-Clause). */

#include "zodiack.h"
#include "beats.h"
#include "orca.h"
#include "ovg40c.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// Two Z80s that leave each other bytes in two latches, and the video board OVG-40C. All of it comes from 18.432 MHz.
enum { MAIN_HERTZ = 3072000, PSG_HERTZ = 1536000, FIRST = 16, BLANK = 240 };
enum { MAIN, SOUND };                                 // processors
enum { DSW0, DSW1, IN0, IN1 };                        // ports
enum { TO_SOUND, TO_MAIN, NMI_ON, IRQ_ON, SOUND_NMI_ON, TURNED };  // small.registers
enum { RAM, RAM_SIZE = 0x800, RAM_AT = 0x5800, LISTS = 0x0800, FRONT = 0x0C00, BACK = 0x1000, SOUND_RAM = 0x1400, SOUND_SIZE = 0x400, RAM_ALL = 0x1800 };

static struct OrcaBeats beats;                        // the state, beside small's
static const struct OrcaBeat beatsOf[] = { { 0xC0, 64 }, { 0xE0, 32 }, { 0, 0 } };

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = small.registers[TURNED];
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0x6081: return smallPort(DSW0);
	case 0x6082: return smallPort(DSW1);
	case 0x6083: return smallPort(IN0);
	case 0x6084: return smallPort(IN1);
	case 0x6090:
		smallTo(SOUND);
		return small.registers[TO_MAIN];
	case 0x7000: smallWatchdog(); return 0;
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x6090:
		smallTo(SOUND);
		small.registers[TO_SOUND] = data;
		smallIrq(SOUND, true);
		break;
	case 0x7000: smallWatchdog(); break;
	case 0x7100: small.registers[NMI_ON] = !(data & 1); break;
	case 0x7200:
		small.registers[TURNED] = !(data & 1);
		turnSet();
		break;
	case 0x8000: small.registers[IRQ_ON] = data & 1; break;
	default: break;                                   // (6081 is for the coin counters)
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
	if (n == BLANK && small.registers[NMI_ON]) {
		nmi(MAIN);
	}
	if (n == BLANK && small.registers[IRQ_ON]) {
		smallIrqOnce(MAIN);
	}
	if (orcaBeatsLine(&beats) && small.registers[SOUND_NMI_ON]) {
		nmi(SOUND);
	}
}

static void show(struct KonamiPicture* p, bool turnsSprites) {
	const struct Ovg40c video = { small.ram + LISTS, small.ram + FRONT, small.ram + BACK, turnsSprites };
	ovg40cShow(p, &video);
}

static void zodiackShow(struct KonamiPicture* p) {
	show(p, false);
}

static void percussShow(struct KonamiPicture* p) {
	show(p, true);
}

static void beatsLoaded(void) {
	orcaBeatsLoaded(&beats);
}

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0xD000);
	const uint8_t* const program = smallRom(SOUND, 0, 0x2000);
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + LISTS, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + FRONT, 0x400, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + BACK, 0x400, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + SOUND_RAM, SOUND_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, RAM_AT };
	arcStatePart(&beats, sizeof(beats), beatsLoaded);
	if (!rom || !program) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0x4FFF, rom, NULL);
	smallMap(MAIN, 0xC000, 0xCFFF, rom + 0xC000, NULL);
	smallMap(MAIN, RAM_AT, RAM_AT + RAM_SIZE - 1, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, 0x9000, 0x93FF, small.ram + LISTS, small.ram + LISTS);
	smallMap(MAIN, 0xA000, 0xA3FF, small.ram + FRONT, small.ram + FRONT);
	smallMap(MAIN, 0xB000, 0xB3FF, small.ram + BACK, small.ram + BACK);
	smallMap(SOUND, 0x0000, 0x1FFF, program, NULL);
	smallMap(SOUND, 0x2000, 0x23FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return ovg40cLoad();
}

static void power(void) {
	memset(&beats, 0, sizeof(beats));
}

static const struct SmallChip chips[] = { { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.5 }, { .kind = SMALL_S_END } };

#define MACHINE .hertz = ORCA_HERTZ_18, .dots = ORCA_DOTS, .lines = ORCA_LINES, .width = 256, .first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, \
	.ram = RAM_ALL, .load = boardLoad, .unload = ovg40cFree, .power = power, .line = line, .map = turnSet, .chips = chips, .ramAt = RAM_AT, \
	.ports = { "DSW0", "DSW1", "IN0", "IN1" }, .cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false }, \
		{ SMALL_Z80, MAIN_HERTZ, "audiocpu", soundRead, soundWrite, NULL, soundOut, false } }

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "zodiack", .show = zodiackShow },
	{ MACHINE, .name = "percuss", .show = percussShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard zodiackBoard = { "Orca zodiack", load, smallUnload, smallPower, smallFrame, smallMode };
