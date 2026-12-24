/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/kikikai.cpp (BSD-3-Clause). */

// A board of Taito's of 1986 whose picture is objects alone, each a column of the RAM that two Z80s share: the game's, and the sound's,
// with a YM2203. A 6801 guards it: it reads the switches and puts them in RAM that it shares with the first Z80, and chooses its
// interrupt's vector. The copies have a 68705 in its place, or nothing. A second board, for four players, has a third Z80.

#include "kikikai.h"
#include "cells.h"
#include "../cpu6801.h"
#include "../cpu6805.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE_TICKS = 384 * 4, LINES_ALL = 264, TICKS_FRAME = LINES_ALL * LINE_TICKS, BLANK_LINES = LINES_ALL - CELLS_HEIGHT,
	Z80_HERTZ = 6000000, THIRD_HERTZ = 4000000, CHIP_HERTZ = Z80_HERTZ / 2, SOUND_RATE = CHIP_HERTZ / YM2203_PSG,
	RAM = 0x2800, SHARED = 0x100, OWN = 0x700, COMMON = 0x800, SOUND_RAM = 0x1800, THIRD_RAM = 0x800,
	OBJECTS = 0x1500, OBJECTS_END = 0x1800, SCORES = 0x1980, SCORES_END = 0x19C0, BANK = 0x4000, COLORS = 256, TILES = 0x2000,
};
enum Port { IN0, IN1, IN2, IN3, IN4, IN5, IN6, IN7, DSW0, DSW1, PORTS };
struct Machine {
	const char* name;
	enum { GUARD_6801, GUARD_68705, GUARD_NONE } guard;
	bool four;               // the board for four players, whose tiles are also colored in another way, and may be mirrored
};
static const struct Machine machines[] = {
	{ "kikikai", GUARD_6801, false }, { "kicknrun", GUARD_6801, true }, { "knightb", GUARD_68705, false }, { "mexico86", GUARD_68705, true },
	{ "knightba", GUARD_NONE, false },
};

static struct {
	struct ArcZ80 main, sound, third;
	struct ArcClock mainClock, soundClock, thirdClock, guardClock;
	struct Ym2203 opn;       // (its clock is half the second Z80's)
	struct Arc6801 own;
	struct Arc6805 copy;
	uint8_t ram[RAM], shared[SHARED], rest[OWN], common[COMMON], soundRam[SOUND_RAM], thirdRam[THIRD_RAM];
	uint8_t bank, late;
	uint8_t port[4], from;   // what the guard puts on its ports, and what it is given from the first Z80's side
	uint8_t address, latch;  // the copy's: where it reads or writes, and what it read there
	uint8_t pins;            // and what is on its port A
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	unsigned banks;
	const struct ArcMemory* tiles;
	uint32_t colors[COLORS + 1];  // the last is black, for where there is nothing
} hw;
static struct ArcZ80Bus mainBus, soundBus, thirdBus;
static struct Arc6801Bus ownBus;
static struct Arc6805Bus copyBus;
static struct ArcStream fm, psg;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t mainTicks(void) {
	return arcTicks(&board.mainClock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.guardClock, ticks);
	if (hw.machine->guard == GUARD_6801) {
		arc6801Run(&board.own, &ownBus, until);
	} else if (hw.machine->guard == GUARD_68705) {
		arc6805Run(&board.copy, &copyBus, until);
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The guards ---

static void sharedWrite(unsigned at, uint8_t data) {
	board.shared[at] = data;
	board.main.vector = board.shared[0];  // (its first byte is on the bus when the first Z80 takes an interrupt)
}

static uint8_t outside(bool ram, unsigned address) {  // what the guard sees at an address
	return ram ? board.shared[address] : input(address & 1 ? IN2 : IN1);
}

static uint8_t ownIn(unsigned port) {
	return port == 0 ? (uint8_t) ~input(IN0) : port == 2 ? board.from : 0xFF;
}

static void ownOut(unsigned port, uint8_t data, uint8_t driven) {
	uint8_t const was = board.port[port];
	(void) driven;
	board.port[port] = data;
	if (port == 0) {
		arcCoinLocks(3, ~data >> 4 & 3);
	} else if (port == 1 && was & ~data & 4) {
		if (data & 0x10) {
			board.from = outside(data & 1, board.port[3]);
			arc6801Strobe(&board.own, &ownBus);
		} else {
			sharedWrite(board.port[3], board.port[2]);
		}
	}
}

static uint8_t copyIn(unsigned port) {
	return port == 0 ? board.pins : port == 2 ? input(IN0) : 0xFF;
}

static void copyOut(unsigned port, uint8_t data, uint8_t driven) {
	if (port != 1) {
		board.port[port & 3] = data;
		return;
	}
	uint8_t const was = board.port[1], rises = driven & data & ~was, falls = driven & ~data & was;
	uint8_t const lines = board.port[0] & (was & 1 ? 0xFF : board.latch);
	if (falls & 8) {
		if (was & 0x10) {
			board.latch = outside(was & 4, board.address);
		} else {
			sharedWrite(board.address, lines);
		}
	}
	board.pins = driven & ~data & 1 ? board.latch : 0xFF;
	board.address = falls & 2 ? lines : board.address;
	if (rises & 0x20) {
		board.main.irq = 1;
		arc6805Line(&board.copy, false);
	}
	board.port[1] = data;
}

// --- The first Z80's bus ---

static void bankSet(void) {
	arcZ80Map(&mainBus, 0x8000, 0xBFFF, hw.program + 0x8000 + (size_t) ((board.bank & 7) % hw.banks) * BANK, NULL);
}

static void soundHold(bool held) {
	if (board.sound.held && !held) {
		arcZ80Reset(&board.sound);
	}
	board.sound.held = held;
}

static void guardHold(bool held) {
	if (hw.machine->guard == GUARD_6801) {
		if (board.own.held && !held) {
			arc6801Reset(&board.own, &ownBus);
		}
		board.own.held = held;
	} else {
		if (board.copy.held && !held) {
			arc6805Reset(&board.copy, &copyBus);
		}
		board.copy.held = held;
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0xE800 && at < 0xE900) {
		guardTo(mainTicks());
		return board.shared[at & 0xFF];
	}
	return at == 0xF010 ? input(IN3) : at == 0xF019 && hw.machine->guard == GUARD_NONE ? input(IN1) : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE800 && at < 0xE900) {
		guardTo(mainTicks());
		sharedWrite(at & 0xFF, data);
	} else if (at == 0xF000) {
		board.bank = data;
		bankSet();
	} else if (at == 0xF008 && hw.machine->guard != GUARD_NONE) {
		soundTo(mainTicks());
		soundHold(!(data & 4));
		guardTo(mainTicks());
		guardHold(!(data & 2));
	}
}

static void mainTaken(void) {
	board.main.irq = 0;
}

// --- The second's, which has the sound ---

static void chipTo(int64_t clock) {
	ym2203To(&board.opn, clock / 2, &fm, &psg);
}

static uint8_t soundRead(uint16_t at) {
	if ((at & ~1) != 0xC000) {
		return 0;
	} else if (at & 1 && (board.opn.address & 0xFE) == 0x0E) {
		return input(DSW0 + (board.opn.address & 1));
	}
	chipTo(arcZ80Now());
	return ym2203Read(&board.opn, at & 1, arcZ80Now() / 2);
}

static void soundWrite(uint16_t at, uint8_t data) {
	if ((at & ~1) == 0xC000) {
		chipTo(arcZ80Now());
		ym2203Write(&board.opn, at & 1, data, arcZ80Now() / 2);
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The third's, on the board for four ---

static uint8_t thirdRead(uint16_t at) {
	return at >= 0xC000 && at < 0xC004 ? input(IN4 + (at & 3)) : 0;
}

static void thirdWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void thirdTaken(void) {
	board.third.irq = 0;
}

// --- The picture ---

static void objects(void) {
	bool const four = hw.machine->four;
	unsigned across = 0;
	for (unsigned at = OBJECTS; at < (four ? SCORES_END : OBJECTS_END); at += 4) {
		const uint8_t* const o = board.ram + at;
		bool const tall = o[1] & 0x80;
		if ((at >= OBJECTS_END && at < SCORES) || !(o[0] | o[1] | o[2] | o[3]) || (!four && !tall && !(o[0] && o[2]))) {
			continue;
		}
		unsigned const height = tall ? 32 : 2, from = tall ? (o[1] & 0x3Fu) * 0x80 : (o[1] & 0x1Fu) * 0x80 + ((o[1] & 0x60u) >> 1) + 12;
		across = tall && o[1] & 0x40 ? across + 16 : o[2];  // (or it is beside the one before)
		for (unsigned i = 0; i < 2 * height; i++) {
			const uint8_t* const t = board.ram + from + i / height * 0x40 + i % height * 2;
			int const x = (int) ((across + i / height * 8) & 0xFF), y = (int) ((256 - height * 8 - o[0] + i % height * 8) & 0xFF);
			if (four) {
				unsigned const tile = t[0] | (t[1] & 7u) << 8 | (t[1] & 0x80u) << 4 | (board.bank & 0x20u) << 7;
				cellsDraw(hw.tiles, tile, (t[1] & 0x38u) << 1 | (o[3] & 2u) << 6, t[1] & 0x40, false, x, y);
			} else {
				cellsDraw(hw.tiles, t[0] | (t[1] & 0x1Fu) << 8, (t[1] & 0xE0u) >> 1, false, false, x, y);
			}
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.mainClock.hertz = (uint64_t) Z80_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = Z80_HERTZ, board.thirdClock.hertz = THIRD_HERTZ;
	board.guardClock.hertz = hw.machine->guard == GUARD_6801 ? 3000000 / 4 : 4000000 / 4;
	board.mainClock.base = board.soundClock.base = board.thirdClock.base = board.guardClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.sound);
	if (hw.machine->four) {
		arcZ80Loaded(&board.third);
	}
	board.mainClock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.thirdClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	ym2203Loaded(&board.opn);
	if (hw.machine->guard == GUARD_6801) {
		arc6801Loaded(&board.own);
	} else if (hw.machine->guard == GUARD_68705) {
		arc6805Loaded(&board.copy);
	}
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	board.late &= 1;
	bankSet();
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "IN4", "IN5", "IN6", "IN7", "DSW0", "DSW1" };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu"), *const third = arcMemory("sub");
	const struct ArcMemory* const proms = arcMemory("proms");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	if (!m || !program || program->size < 0x8000 + BANK || !sound || sound->size < 0x8000 || !tiles || tiles->size < TILES * 32 || !proms || proms->size < 3 * COLORS
			|| (m->guard != GUARD_NONE && (!guard || guard->size < (m->guard == GUARD_6801 ? 0x1000u : 0x800u))) || (m->four && (!third || third->size < 0x4000))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (!cellsReady(tiles)) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.tiles = tiles, hw.program = program->data, hw.banks = (unsigned) (program->size - 0x8000) / BANK;
	cellsColors(hw.colors, proms->data, COLORS);

	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite, mainBus.acknowledge = mainTaken;
	arcZ80Map(&mainBus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&mainBus, 0xC000, 0xE7FF, board.ram, board.ram);
	arcZ80Map(&mainBus, 0xE900, 0xEFFF, board.rest, board.rest);
	if (m->guard == GUARD_NONE) {
		arcZ80Map(&mainBus, 0xE800, 0xE8FF, board.shared, board.shared);
	} else {
		arcZ80Map(&mainBus, 0xF800, 0xFFFF, board.common, board.common);
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0xA7FF, board.ram, board.ram);
	arcZ80Map(&soundBus, 0xA800, 0xBFFF, board.soundRam, board.soundRam);
	memset(&thirdBus, 0, sizeof(thirdBus));
	thirdBus.readOther = thirdRead, thirdBus.writeOther = thirdWrite, thirdBus.acknowledge = thirdTaken;
	if (m->four) {
		arcZ80Map(&thirdBus, 0x0000, 0x3FFF, third->data, NULL);
		arcZ80Map(&thirdBus, 0x4000, 0x47FF, board.thirdRam, board.thirdRam);
		arcZ80Map(&thirdBus, 0x8000, 0x87FF, board.common, board.common);
	}
	ownBus = (struct Arc6801Bus) { .kind = ARC_6801U4, .program = m->guard == GUARD_6801 ? guard->data : NULL, .size = 0x1000, .in = ownIn, .out = ownOut };
	copyBus = (struct Arc6805Bus) { m->guard == GUARD_68705 ? guard->data : NULL, false, copyIn, copyOut };

	arcOutput.width = CELLS_WIDTH, arcOutput.height = CELLS_HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.shared, sizeof(board.shared), 0xE800 };
	arcWatched[2] = (struct ArcWork) { board.rest, sizeof(board.rest), 0xE900 };
	arcWatched[3] = (struct ArcWork) { board.common, sizeof(board.common), 0xF800 };
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.main);
	arcZ80Power(&board.sound);
	arcZ80Power(&board.third);
	board.main.vector = hw.machine->guard == GUARD_NONE ? 0xFF : 0, board.sound.vector = board.third.vector = 0xFF;
	board.third.held = !hw.machine->four || input(DSW1) & 0x80;  // (a switch says whether there are players for it)
	ym2203Power(&board.opn);
	arcStreamSet(&fm, (double) CHIP_HERTZ / YM2203_FM, SOUND_RATE, 1.0);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, 0.30);
	board.port[0] = board.port[1] = board.pins = 0xFF;
	if (hw.machine->guard == GUARD_6801) {
		memset(board.port, 0, sizeof(board.port));
		arc6801Power(&board.own, &ownBus);
	} else if (hw.machine->guard == GUARD_68705) {
		arc6805Power(&board.copy, &copyBus);
	}
	bankSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void show(void) {
	cellsStart(hw.machine->four ? COLORS - 1 : COLORS);
	objects();
	cellsShow(hw.colors);
}

// From one blank's start to the next
static void frame(void) {
	enum { SIDE_STEPS = 2 };
	bool const late = board.late;
	clocksSet();
	board.late = 0;
	if (!late) {
		board.sound.irq |= !board.sound.held, board.third.irq |= !board.third.held;
		board.main.irq |= hw.machine->guard != GUARD_68705;
		if (hw.machine->guard == GUARD_68705 && !board.copy.held) {
			arc6805Line(&board.copy, true);
		}
	}
	for (unsigned i = 0; i < SIDE_STEPS * LINES_ALL; i++) {  // (they share RAM: none gets further ahead of another than this)
		uint64_t const end = (uint64_t) (i + 1) * (LINE_TICKS / SIDE_STEPS);
		if (hw.machine->guard == GUARD_6801) {
			arc6801Line(&board.own, !late && i < SIDE_STEPS * BLANK_LINES);
		}
		arcZ80Run(&board.main, &mainBus, arcCycles(&board.mainClock, end));
		guardTo(end);
		soundTo(end);
		if (hw.machine->four) {
			arcZ80Run(&board.third, &thirdBus, arcCycles(&board.thirdClock, end));
		}
	}
	chipTo(arcCycles(&board.soundClock, TICKS_FRAME));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME), guard = arcClockFrame(&board.guardClock, TICKS_FRAME);
	arcZ80Frame(&board.main, arcClockFrame(&board.mainClock, TICKS_FRAME));
	arcZ80Frame(&board.sound, passed);
	if (hw.machine->four) {
		arcZ80Frame(&board.third, arcClockFrame(&board.thirdClock, TICKS_FRAME));
	}
	ym2203Frame(&board.opn, passed / 2);
	if (hw.machine->guard == GUARD_6801) {
		arc6801Frame(&board.own, guard);
	} else {
		board.copy.clock -= hw.machine->guard == GUARD_68705 ? guard : 0;
	}
}

static void mode(void) {
}

const struct ArcBoard kikikaiBoard = { "Taito boards of 1986 with two Z80s and a guard", load, unload, power, frame, mode };
