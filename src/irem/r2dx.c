/* Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/r2dx_v33.cpp (BSD-3-Clause) and seibu/raiden2.cpp (LGPL-2.1+). */

// Seibu's boards of 1996 to 2000 with a V33: raiden2's picture without its coprocessor. What a V33 is too slow for (angles, sines, distances) comes out of
// a table in a ROM. r2dx_v33 holds two games, one of which its EEPROM chooses, and has an MSM6295 for all of its sound; the others have the common
// sound side with a YM3812.

#include "raiden2.h"
#include "../cpunec.h"
#include "../eeprom.h"
#include "msm6295.h"
#include "seibucop.h"
#include "seibupicture.h"
#include "seibusound.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 16000000, BASE_HERTZ = 5547 * 2884, TICKS_FRAME = 100 * 2884, BLANK = 7999,  // 55.47 Hz as measured; the blank's 500 us are MAME's
	WIDTH = 320, SOUND_HERTZ = 28636363 / 8, OKI_HERTZ = 28636363 / 28, SOUND_BANK = 0x401A, VECTOR = 0x30, OKI_BANK = 0x40000,
	RAM = 0x20000, MAPS = 0x0D000, BODIES = 0x0C000, HUES = 0x1F000, GAME = 0x200000, SINES = 0x10000, MATH = SINES + 0x400,
};
enum Kind { R2DX, NZEROTEAM, ZEROTM2K };
enum Port { DSW, SYSTEM, PLAYERS, MORE_PLAYERS, PORTS };
static const struct Machine {
	const char* name;
	uint16_t height;
	uint32_t program;
	uint8_t fore, mid;                   // which tiles these maps have at first
	struct SeibuPictureWires picture;
} machines[] = {
	[R2DX] = { "rdx_v33", 240, 0x400000, 6, 2, { SEIBU_SEI252, UINT32_MAX, true, seibuMixedRaiden } },
	[NZEROTEAM] = { "nzerotea", 256, 0x100000, 2, 1, { SEIBU_SEI251, 0x400000, false, seibuMixedTeam } },
	[ZEROTM2K] = { "zerotm2k", 256, 0x100000, 2, 1, { SEIBU_PLAIN, 0, false, seibuMixedTeam } },
};

static struct {
	struct ArcNec cpu;
	struct ArcClock clock, okiClock;
	struct SeibuPicture picture;
	struct SeibuObjects objects;
	struct Msm6295 oki;
	int64_t okiAt;
	uint8_t ram[RAM];
	uint32_t square;                     // of a distance
	uint16_t across, down, angle;
	uint8_t bank, second, voices;        // of the program's 64 KiB, which of the two games it is, and of the samples
	uint8_t late, spare[4];
} board;
static struct Eeprom eeprom;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *math;
	const struct ArcMemory* samples;
} hw;
static struct ArcNecBus bus;
static struct ArcStream spoken;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() * 1000000 / BASE_HERTZ);
}

static bool is(enum Kind kind) {
	return hw.machine == &machines[kind];
}

static void combine(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- r2dx_v33's MSM6295 ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	at = (at % OKI_BANK) + board.voices * OKI_BANK;
	return m && at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) r2dxOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.okiClock, ticks), each = r2dxOkiDivider(&board.oki);
	for (; board.okiAt + each <= until; board.okiAt += each) {
		int32_t level = 0;
		if (!r2dxOkiRun(hw.samples, &board.oki, &level, 1)) {
			level = 0;
		}
		arcStreamAdd(&spoken, level, level);
	}
}

// --- The memory, as the chip that makes the sprites' list sees it ---

static uint16_t busRead(uint32_t at) {
	at &= 0xFFFFE;
	const uint8_t* const page = bus.read[at >> 10];
	return page ? (uint16_t) (page[at & 0x3FE] | page[(at & 0x3FE) + 1] << 8) : 0;
}

static void busWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFE;
	uint8_t* const page = bus.write[at >> 10];
	(void) mask;                         // (it writes nothing but whole words)
	if (page) {
		page[at & 0x3FE] = (uint8_t) data, page[(at & 0x3FE) + 1] = (uint8_t) (data >> 8);
	}
}

static const struct SeibuCopBus objectBus = { .read = busRead, .write = busWrite };

// --- The V33's bus ---

static void bankSet(void) {
	if (is(R2DX)) {
		const uint8_t* const game = hw.program + board.second * GAME;
		arcNecMap(&bus, 0x20000, 0x2FFFF, game + 0x100000 + board.bank * 0x10000, NULL);
		arcNecMap(&bus, 0x30000, 0xFFFFF, game + 0x30000, NULL);
	}
}

static uint16_t inputs(enum Port which, uint16_t kept) {  // with the EEPROM's bit in it, if that one is there
	uint16_t const value = (uint16_t) *hw.port[which];
	return kept ? (uint16_t) ((value & ~kept) | (eepromOut(&eeprom, microseconds()) ? kept : 0)) : value;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	uint16_t data = 0;
	(void) mask;
	if (at >> 10 != 1) {
		return 0;
	}
	if (at >= 0x600 && at < 0x640) {
		return seibuPictureRead(&board.picture, at & 0x3E);
	}
	if (at >= 0x780 && at < 0x7A0 && !is(R2DX)) {
		return seibuSoundRead(nowTicks(), at >> 2 & 7);
	}
	unsigned const sine = SINES + (board.angle & 0xFFu) * 4;
	switch (at) {
	case 0x430: return hw.math[(board.down & 0xFF) << 8 | (board.across & 0xFF)];
	case 0x432: return (uint16_t) sqrt((double) board.square);
	case 0x434: return (uint16_t) (hw.math[sine] | hw.math[sine + 1] << 8);
	case 0x436: return (uint16_t) (hw.math[sine + 2] | hw.math[sine + 3] << 8);
	case 0x740: return is(R2DX) ? 0xFFFF : inputs(is(ZEROTM2K) ? MORE_PLAYERS : DSW, 0);
	case 0x744: return inputs(PLAYERS, is(ZEROTM2K) ? 0x8000 : 0);
	case 0x74C: return inputs(SYSTEM, is(R2DX) ? 0x0010 : 0);
	case 0x780:
		okiTo(nowTicks());
		return r2dxOkiRead(&board.oki);
	default: return is(R2DX) && seibuObjectsRead(&board.objects, at, &data) ? data : 0;
	}
}

// The transfers, whose places the program doesn't choose here
static void transfer(uint16_t* to, unsigned count, uint32_t from) {
	for (unsigned i = 0; i < count; i++) {
		to[i] = (uint16_t) (board.ram[from + 2 * i] | board.ram[from + 2 * i + 1] << 8);
	}
}

static void gameSet(uint8_t data) {
	eepromSet(&eeprom, data & 8, data & 16, data & 32, microseconds());
	okiTo(nowTicks());
	board.second = data >> 2 & 1, board.voices = data & 3;
	board.picture.banks[SEIBU_TEXT] = board.second;
	bankSet();
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >> 10 != 1) {
		return;
	}
	if (at >= 0x600 && at < 0x640) {
		seibuPictureWrite(&board.picture, at & 0x3E, data, mask);
		return;
	}
	if (at >= 0x780 && at < 0x7A0 && !is(R2DX)) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), at >> 2 & 7, (uint8_t) data);
		}
		return;
	}
	switch (at) {
	case 0x400: transfer(board.picture.cells, SEIBU_CELLS, MAPS); return;
	case 0x402: transfer(board.picture.colors, SEIBU_COLORS, HUES); return;
	case 0x420: combine(&board.across, data, mask); return;
	case 0x422: combine(&board.down, data, mask); return;
	case 0x424: board.square = (board.square & ~(uint32_t) mask) | (data & mask); return;
	case 0x426: board.square = (board.square & ~((uint32_t) mask << 16)) | (uint32_t) (data & mask) << 16; return;
	case 0x428: combine(&board.angle, data, mask); return;
	case 0x68E: memcpy(board.picture.bodies, board.ram + BODIES, sizeof(board.picture.bodies)); return;
	case 0x748:
		if (is(ZEROTM2K)) {
			eepromSet(&eeprom, data & 1, data & 2, data & 4, microseconds());
		}
		return;
	default: break;
	}
	if (!is(R2DX) || seibuObjectsWrite(&board.objects, &objectBus, at, data)) {
		return;
	}
	if (at == 0x404) {
		board.bank = data & 15;
		bankSet();
	} else if (at == 0x406 && mask & 0xFF) {
		board.picture.banks[SEIBU_BACK] = data >> 4 & 1, board.picture.banks[SEIBU_MID] = 2 + (data >> 5 & 1);
		board.picture.banks[SEIBU_FORE] = 4 | (data & 3);
	} else if (at == 0x700 && mask & 0xFF) {
		gameSet((uint8_t) data);
	} else if (at == 0x780 && mask & 0xFF) {
		okiTo(nowTicks());
		r2dxOkiWrite(hw.samples, &board.oki, (uint8_t) data);
	}
}

static uint8_t taken(void) {
	board.cpu.irq = 0;
	return VECTOR;
}

// --- The board's side ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.okiClock.hertz = OKI_HERTZ, board.okiClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.okiClock.rest %= board.okiClock.base;
	board.bank &= 15, board.second &= 1, board.voices &= 3;
	seibuPictureLoaded(&board.picture);
	r2dxOkiLoaded(&board.oki);
	eepromLoaded(&eeprom);
	bankSet();
	arcNecLoaded(&board.cpu, &bus);
}

static void unload(void) {
	seibuPictureFree();
	memset(&hw, 0, sizeof(hw));
}

// zerotm2k's ROM of the maps' tiles has two of its address lines the other way round
static void linesSwap(void) {
	struct ArcMemory* const m = (struct ArcMemory*) arcMemory("tiles");
	for (uint32_t at = 0x100000; m && at + 0x80 <= m->size && at < 0x180000; at += 0x80) {
		uint8_t kept[0x20];
		memcpy(kept, m->data + at + 0x20, sizeof(kept));
		memcpy(m->data + at + 0x20, m->data + at + 0x40, sizeof(kept));
		memcpy(m->data + at + 0x40, kept, sizeof(kept));
	}
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "DSW", "SYSTEM", "INPUT", "P3_P4" };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const math = arcMemory("math");
	const struct ArcMemory* const first = arcMemory("eeprom");
	if (is(ZEROTM2K)) {
		linesSwap();
	}
	if (!program || program->size < m->program || !math || math->size < MATH || !seibuPictureLoad(&m->picture)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = program->data, hw.math = math->data, hw.samples = arcMemory("oki");
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_V33, bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = taken;
	arcNecMap(&bus, 0x00000, RAM - 1, board.ram, board.ram);
	arcNecMap(&bus, 0x00400, 0x007FF, NULL, NULL);
	arcNecMap(&bus, 0x20000, 0xFFFFF, hw.program + 0x20000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = m->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = (struct ArcWork) { board.ram + 0x800, 0xB000, 0x800 };
	arcWatched[1] = (struct ArcWork) { board.ram + BODIES, 0x1000, BODIES };
	arcWatched[2] = (struct ArcWork) { board.ram + MAPS, 0x2800, MAPS };
	arcWatched[3] = (struct ArcWork) { board.ram + HUES, 0x1000, HUES };
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = is(NZEROTEAM) ? (struct ArcKept) { NULL, 0 } : (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (is(R2DX)) {
		arcOutput.soundRate = OKI_HERTZ / 132.0;
		arcStreamPart(&spoken);
		return true;
	}
	struct SeibuWires const wires = {
		.chip = SEIBU_YM3812, .hertz = SOUND_HERTZ, .okiHertz = OKI_HERTZ, .voices = 1, .bank = SOUND_BANK, .fm = 1.0, .spoken = 0.40,
	};
	if (!seibuSoundLoad(&wires, BASE_HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	seibuPicturePower(&board.picture);
	board.picture.banks[SEIBU_FORE] = hw.machine->fore, board.picture.banks[SEIBU_MID] = hw.machine->mid;
	eepromPower(&eeprom, true);
	bankSet();
	r2dxOkiPower(&board.oki, true);
	if (is(R2DX)) {
		arcStreamSet(&spoken, (double) OKI_HERTZ / r2dxOkiDivider(&board.oki), arcOutput.soundRate, 0.5 * 16);
	} else {
		seibuSoundPower();
	}
	arcNecPower(&board.cpu, &bus);
}

static void soundOut(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	okiTo(length);
	unsigned const n = spoken.count ? spoken.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	board.okiAt -= arcClockFrame(&board.okiClock, length);
}

// From one blank's end to the next one's, when the picture is made
static void frame(void) {
	uint32_t const length = board.late ? BLANK : TICKS_FRAME;
	clocksSet();
	if (!board.late) {
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, length - BLANK));
		board.cpu.irq = 1;
	}
	board.late = 0;
	arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, length));
	seibuPictureDraw(&board.picture);
	if (is(R2DX)) {
		soundOut(length);
	} else {
		seibuSoundFrame(length);
	}
	eepromFrame(&eeprom, (int32_t) ((uint64_t) length * 1000000 / BASE_HERTZ));
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, length));
}

static void mode(void) {
}

const struct ArcBoard r2dxBoard = { "Seibu's V33 boards of 1996", load, unload, power, frame, mode };
