/* Copyright (c) Allard van der Bas, Alberto Salso
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/vastar.cpp and akazukin.cpp (BSD-3-Clause). */

#include "vastar.h"
#include "orca.h"
#include "ovg40c.h"
#include "ovg46c.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// All of it comes from 18.432 MHz. The main Z80 has an LS259 for its interrupt, the picture's turning and the second Z80's reset.
enum { MAIN_HERTZ = 3072000, PSG_HERTZ = 1536000, FIRST = 16, BLANK = 240 };
enum { MAIN, SECOND };                                // processors
enum { P1, P2, SYSTEM, DSW1, DSW2 };                  // ports
enum { ORDER, TO_SECOND, TO_MAIN, SECOND_NMI_ON };    // small.registers
enum { ASKS, TURNS, RUNS };                           // the switches
enum { SHARED = 0, SHARED_SIZE = 0x800, MAP_1 = 0x1000, MAP_0 = 0x2000, FRONT = 0x3000, OTHER = 0x3C00, SECOND_RAM = 0x0800, RAM_ALL = 0x4000 };  // small.ram
enum { LISTS = MAP_1, TILES = MAP_0, LETTERS = FRONT };  // the same with the video board OVG-40C

static struct {                                       // the state, beside small's
	uint32_t gone;                                    // of the time to the second Z80's next interrupt, beside MAME
} beat;

// --- The interrupts ---

static void nmi(unsigned cpu) {
	smallNmi(cpu, true);
	smallNmi(cpu, false);
}

// Is it time for the second Z80's? every: lines; hertz: what MAME has, by its own clock
static bool beats(unsigned n, unsigned every, unsigned hertz) {
	if (!arcMameLike) {
		return n % every == 0;
	}
	uint32_t const whole = smallHw.hertz;
	beat.gone += hertz * smallHw.dots;
	if (beat.gone < whole) {
		return false;
	}
	beat.gone -= whole;
	return true;
}

static void line(unsigned n) {
	enum { EVERY = 64, MAME_BEATS = 242 };            // (four in a picture have been measured, but not when)
	if (n == BLANK && smallIsOn(ASKS)) {
		nmi(MAIN);
	}
	if (beats(n, EVERY, MAME_BEATS) && smallIsOn(RUNS)) {
		smallIrqOnce(SECOND);
	}
}

static void mainSwitch(unsigned n, uint8_t data) {
	smallSwitch(n, data);
	if (n == TURNS) {
		smallHw.machine->map();
	} else if (n == RUNS) {
		smallTo(SECOND);
		smallHold(SECOND, !(data & 1));
	}
}

// --- vastar, dogfightp ---

static uint8_t mainRead(uint16_t at) {
	if (at == 0xE000) {
		smallWatchdog();
	}
	return 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at == 0xE000) {
		smallWatchdog();
	} else if (at == 0xC000) {
		small.registers[ORDER] = data;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	if ((port & 15) < 8) {
		mainSwitch(port & 7, data);
	}
}

static uint8_t secondRead(uint16_t at) {
	switch (at) {
	case 0x8000: return smallPort(P2);
	case 0x8040: return smallPort(P1);
	case 0x8080: return smallPort(SYSTEM);
	default: return 0;
	}
}

static uint8_t secondIn(uint16_t port) {
	return (port & 15) == 2 ? smallSoundRead(0, 0) : 0;
}

static void secondOut(uint16_t port, uint8_t data) {
	if ((port & 15) < 2) {
		smallSoundWrite(0, port & 1, data);
	}
}

static uint8_t switchesIn(unsigned port) {
	return smallPort(port ? DSW2 : DSW1);
}

static void vastarTurn(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

static void dogfightTurn(void) {
	smallHw.turnX = smallHw.turnY = !smallIsOn(TURNS);
}

static void vastarShow(struct KonamiPicture* p) {
	static const struct Ovg46c wires = { 0x800, 0x000, 0xC00, 0x800, 0x400, 0x000, 0x000, 0x400, 0x800, { 0x3C0, 0x3E0 }, false };
	const uint8_t* const memories[3] = { small.ram + MAP_0, small.ram + MAP_1, small.ram + FRONT };
	ovg46cShow(p, &wires, memories, small.registers[ORDER]);
}

static void dogfightShow(struct KonamiPicture* p) {
	const struct Ovg40c video = { small.ram + LISTS, small.ram + TILES, small.ram + LETTERS, true };
	ovg40cShow(p, &video);
}

static bool boardLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x8000);
	const uint8_t* const program = smallRom(SECOND, 0, 0x2000);
	arcWatched[0] = (struct ArcWork) { small.ram + SHARED, SHARED_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + MAP_1, OVG46C_MAP, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + MAP_0, OVG46C_MAP, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + FRONT, OVG46C_FRONT, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + SECOND_RAM, SHARED_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + SHARED, SHARED_SIZE, 0xF000 };
	arcStatePart(&beat, sizeof(beat), NULL);
	if (!rom || !program) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0xF000, 0xF7FF, small.ram + SHARED, small.ram + SHARED);
	smallMap(SECOND, 0x0000, 0x1FFF, program, NULL);
	smallMap(SECOND, 0x4000, 0x47FF, small.ram + SHARED, small.ram + SHARED);
	return true;
}

static bool vastarLoad(void) {
	bool const good = boardLoad();
	for (unsigned other = 0; other <= 0x2000; other += 0x2000) {  // (A13 isn't looked at)
		smallMap(MAIN, 0x8000 + other, 0x8FFF + other, small.ram + MAP_1, small.ram + MAP_1);
		smallMap(MAIN, 0x9000 + other, 0x9FFF + other, small.ram + MAP_0, small.ram + MAP_0);
	}
	smallMap(MAIN, 0xC400, 0xCFFF, small.ram + FRONT, small.ram + FRONT);
	return good && ovg46cLoad();
}

static bool dogfightLoad(void) {
	bool const good = boardLoad();
	smallMap(MAIN, 0x9000, 0x93FF, small.ram + LISTS, small.ram + LISTS);
	smallMap(MAIN, 0xA000, 0xA3FF, small.ram + TILES, small.ram + TILES);
	smallMap(MAIN, 0xB000, 0xB3FF, small.ram + LETTERS, small.ram + LETTERS);
	return good && ovg40cLoad();
}

// --- akazukin: two latches between the Z80s, and a PSG more ---

static uint8_t akazukinRead(uint16_t at) {
	switch (at) {
	case 0xE000: return smallPort(SYSTEM);
	case 0xE800: return smallPort(P1);
	case 0xF000: return smallPort(P2);
	default: return at > 0xAC00 && at < 0xB000 ? small.ram[OTHER + (at & 0x3FF)] : 0;
	}
}

static void akazukinWrite(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < 0xC008) {
		mainSwitch(at & 7, data);
	} else if (at == 0xAC00) {
		small.registers[ORDER] = data;
	} else if (at > 0xAC00 && at < 0xB000) {
		small.ram[OTHER + (at & 0x3FF)] = data;
	}
}

static uint8_t akazukinIn(uint16_t port) {
	if ((port & 0xFF) != 0x10) {
		return 0;
	}
	smallTo(SECOND);
	smallIrq(MAIN, false);
	return small.registers[TO_MAIN];
}

static void akazukinOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0x10) {
		smallTo(SECOND);
		small.registers[TO_SECOND] = data;
		smallIrq(SECOND, true);
	}
}

static void akazukinSecondWrite(uint16_t at, uint8_t data) {
	if (at == 0x5000) {
		small.registers[SECOND_NMI_ON] = data & 1;
	}
}

static uint8_t akazukinSecondIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x10:
		smallIrq(SECOND, false);
		return small.registers[TO_SECOND];
	case 0x42: return smallSoundRead(1, 0);
	case 0x82: return smallSoundRead(0, 0);
	default: return 0;
	}
}

static void akazukinSecondOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 0x10) {
		small.registers[TO_MAIN] = data;
		smallIrq(MAIN, true);
	} else if ((port & ~1) == 0x40 || (port & ~1) == 0x80) {
		smallSoundWrite(port < 0x80, port & 1, data);
	}
}

static void akazukinLine(unsigned n) {
	enum { MAME_BEATS = 60 };
	if (n == BLANK && smallIsOn(ASKS)) {
		nmi(MAIN);
	}
	if (beats(n, ORCA_LINES, MAME_BEATS) && smallIsOn(RUNS) && small.registers[SECOND_NMI_ON]) {  // (whether one a picture is right isn't known)
		nmi(SECOND);
	}
}

static uint8_t firstIn(unsigned port) {
	return port ? 0xFF : smallPort(DSW1);
}

static uint8_t otherIn(unsigned port) {
	return port ? 0xFF : smallPort(DSW2);
}

static void akazukinShow(struct KonamiPicture* p) {
	static const struct Ovg46c wires = { 0x000, 0x800, 0x400, 0x000, 0x400, 0x800, 0x800, 0x400, 0x000, { 0xBE0, 0xBC0 }, true };
	const uint8_t* const memories[3] = { small.ram + MAP_0, small.ram + MAP_1, small.ram + FRONT };
	ovg46cShow(p, &wires, memories, small.registers[ORDER]);
}

static bool akazukinLoad(void) {
	bool const good = boardLoad();
	const uint8_t* const program = smallRom(SECOND, 0, 0x3000);
	smallMap(MAIN, 0x8000, 0x8FFF, small.ram + MAP_1, small.ram + MAP_1);
	smallMap(MAIN, 0x9000, 0x9FFF, small.ram + MAP_0, small.ram + MAP_0);
	smallMap(MAIN, 0xA000, 0xABFF, small.ram + FRONT, small.ram + FRONT);
	smallMap(MAIN, 0xF000, 0xF7FF, NULL, NULL);
	smallMap(MAIN, 0xF800, 0xFFFF, small.ram + SHARED, small.ram + SHARED);
	smallMap(SECOND, 0x4000, 0x47FF, small.ram + SECOND_RAM, small.ram + SECOND_RAM);
	arcWork.address = 0xF800;
	if (program) {
		smallMap(SECOND, 0x2000, 0x2FFF, program + 0x2000, NULL);
	}
	return good && program && ovg46cLoad();
}

// --- The machines ---

static void power(void) {
	memset(&beat, 0, sizeof(beat));
}

#define PSG .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.5
static const struct SmallChip chips[] = { { PSG, .in = switchesIn }, { .kind = SMALL_S_END } };
static const struct SmallChip akazukinChips[] = { { PSG, .in = firstIn }, { PSG, .in = otherIn }, { .kind = SMALL_S_END } };

enum { MAME_HERTZ = 6141358 };                        // for 60.58 pictures a second: somebody measured that, and the counts give 60.61
#define MACHINE .hertz = ORCA_HERTZ_18, .dots = ORCA_DOTS, .lines = ORCA_LINES, .width = 256, .first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, \
	.ram = RAM_ALL, .power = power, .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, .ramAt = 0xF000
#define CPUS .cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, mainOut, false }, \
	{ SMALL_Z80, MAIN_HERTZ, "sub", secondRead, NULL, secondIn, secondOut, true } }

static const struct SmallMachine machines[] = {
	{ MACHINE, CPUS, .name = "vastar", .mameHertz = MAME_HERTZ, .mameLines = ORCA_LINES, .chips = chips, .load = vastarLoad, .unload = ovg46cFree,
		.map = vastarTurn, .line = line, .show = vastarShow },
	{ MACHINE, CPUS, .name = "dogfightp", .chips = chips, .load = dogfightLoad, .unload = ovg40cFree, .map = dogfightTurn, .line = line, .show = dogfightShow },
	{ MACHINE, .name = "akazukin", .mameHertz = MAME_HERTZ, .mameLines = ORCA_LINES, .chips = akazukinChips, .load = akazukinLoad, .unload = ovg46cFree,
		.map = vastarTurn, .line = akazukinLine, .show = akazukinShow,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", akazukinRead, akazukinWrite, akazukinIn, akazukinOut, false },
			{ SMALL_Z80, MAIN_HERTZ, "sub", NULL, akazukinSecondWrite, akazukinSecondIn, akazukinSecondOut, true } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard vastarBoard = { "Orca vastar", load, smallUnload, smallPower, smallFrame, smallMode };
