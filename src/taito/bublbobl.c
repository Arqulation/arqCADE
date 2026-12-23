/* Copyright (c) Chris Moore, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/bublbobl.cpp, taito/bublbobl_m.cpp and taito/bublbobl_v.cpp (BSD-3-Clause). */

// Two boards of Taito's of 1986, and copies of the second. Two Z80s share RAM, and a third has the sound: a YM2203, and on the second
// board a YM3526 too. The whole picture is objects: each is a column of the video RAM, 16 dots wide, and a PROM says which parts of
// the column are where. A microcontroller guards the board: on the first a 68705; on the second a 6801 that also reads the switches,
// puts them in RAM that it shares with the first Z80, and interrupts it. The copies have two PALs in its place, or a 68705.

#include "bublbobl.h"
#include "../cpu6801.h"
#include "../taitoguard.h"
#include "../ym2203.h"
#include "../ym3526.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE_TICKS = 384 * 4, LINES_ALL = 264, TICKS_FRAME = LINES_ALL * LINE_TICKS,
	Z80_HERTZ = 6000000, SOUND_HERTZ = 3000000, SOUND_RATE = SOUND_HERTZ / YM2203_PSG,
	WIDTH = 256, TOP = 16, HEIGHT = 224, BLANK_LINES = LINES_ALL - HEIGHT, LATE_LINES = LINES_ALL - TOP - HEIGHT, LINES = 256, COLORS = 256,
	BANK = 0x4000, BANKS = 8, VIDEO = 0x2000, OBJECTS = 0x1D00, SHARED = 0x1800, OWN = 0x400, SOUND_RAM = 0x1000, TILES = 0x4000,
	WATCHDOG = 128,  // blanks
	COPY_LINE = 16,  // milliseconds that a copy's 68705 has its interrupt asked for (MAME's authors' guess)
};
enum Port { DSW0, DSW1, IN0, IN1, IN2, PORTS };
struct Machine {
	const char* name;
	enum { FIRST, SECOND } board;
	enum Guard {
		GUARD_NONE,      // its socket is empty
		GUARD_RESISTOR,  // and one of its pins is held low
		GUARD_TAITO,     // a 68705, as Taito wired it on many boards
		GUARD_6801,
		GUARD_PALS,
		GUARD_COPY,      // a 68705 that does what the 6801 does
	} guard;
	uint32_t guardHertz;
	bool dogless;            // nothing resets it when its program stops saying that it runs
};
static const struct Machine machines[] = {
	{ "tokio", FIRST, GUARD_TAITO, 3000000 / 4, false },
	{ "tokiob", FIRST, GUARD_RESISTOR, 0, false },
	{ "bublboblp", FIRST, GUARD_NONE, 0, true },
	{ "bublbobl", SECOND, GUARD_6801, 4000000 / 4, false },
	{ "boblbobl", SECOND, GUARD_PALS, 0, false },
	{ "bub68705", SECOND, GUARD_COPY, 4000000 / 4, false },
};

static struct {
	struct ArcZ80 main, second, sound;
	struct ArcClock mainClock, secondClock, soundClock, guardClock;  // (the sound chips are on the third Z80's)
	struct Ym2203 opn;
	struct Ym3526 opl;
	struct TaitoGuard guard;
	struct Arc6801 own;
	struct Arc6805 copy;
	uint8_t video[VIDEO], shared[SHARED], color[2 * COLORS], ownRam[OWN], soundRam[SOUND_RAM];  // (the objects are the end of the video RAM)
	uint32_t random;
	uint8_t bank, shown, turned;
	uint8_t toSound, fromSound, toFull, fromFull;  // the latches between the first Z80 and the third, and whether each is still to be read
	uint8_t nmiOn, nmiWas;
	uint8_t port[4], from;                         // what the guard puts on its ports, and what it is given from the first Z80's side
	uint8_t pals[2];
	uint16_t address;                              // the copy's guard: where it reads or writes,
	uint8_t latch, pins;                           // what it read there, and what it has on its port A
	uint8_t late, quiet;                           // quiet: blanks since the program last said that it runs
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *plans;
	const uint32_t* tiles;   // eight lines to each, four bits to a dot
	uint32_t banks;
} hw;
static struct ArcZ80Bus mainBus, secondBus, soundBus;
static struct Arc6801Bus ownBus;
static struct Arc6805Bus copyBus;
static struct TaitoGuardWiring wiring;
static struct ArcStream fm, psg, opl;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint32_t chance(void) {  // (MAME's, so that comparisons with it stay in step)
	board.random = 1664525 * board.random + 1013904223;
	return board.random >> 16 | board.random << 16;
}

// --- What time it is for each, and those that catch up ---

static uint64_t mainTicks(void) {
	return arcTicks(&board.mainClock, arcZ80Now());
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void guardTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.guardClock, ticks);
	switch (hw.machine->guard) {
	case GUARD_TAITO: taitoGuardRun(until); break;
	case GUARD_6801: arc6801Run(&board.own, &ownBus, until); break;
	case GUARD_COPY: arc6805Run(&board.copy, &copyBus, until); break;
	default: break;
	}
}

static void chipsTo(int64_t clock) {
	ym2203To(&board.opn, clock, &fm, &psg);
	if (hw.machine->board == SECOND) {
		ym3526To(&board.opl, clock, &opl);
	}
}

static void chipPins(void) {
	bool const both = hw.machine->board == SECOND;
	int64_t const first = ym2203Next(&board.opn), second = both ? ym3526Next(&board.opl) : INT64_MAX;
	board.sound.irq = ym2203Irq(&board.opn) || (both && ym3526Irq(&board.opl));
	board.sound.event = first < second ? first : second;
}

// --- Between the first Z80 and the third ---

static void soundAsk(void) {  // its NMI is for a byte that waits, once it has said that it wants to be told
	bool const now = board.nmiOn && board.toFull;
	board.sound.nmi |= now && !board.nmiWas;
	board.nmiWas = now;
}

static uint8_t waiting(void) {
	return (uint8_t) (0xFC | (board.toFull ? 2 : 0) | (board.fromFull ? 1 : 0));
}

static void soundHold(bool hold) {
	if (hold && !board.sound.held) {  // (the chips are reset with it)
		int64_t const at = board.opn.fmAt, psgAt = board.opn.psgAt, rest = board.opn.rest, oplAt = board.opl.at;
		ym2203Power(&board.opn);
		ym3526Power(&board.opl);
		board.opn.fmAt = at, board.opn.psgAt = psgAt, board.opn.rest = rest, board.opl.at = oplAt;
		board.fromFull = 0, board.nmiOn = 0;
		soundAsk();
		chipPins();
	} else if (!hold && board.sound.held) {
		arcZ80Reset(&board.sound);
	}
	board.sound.held = hold;
}

static uint8_t latchRead(void) {
	soundTo(mainTicks());
	board.fromFull = 0;
	return board.fromSound;
}

static void latchWrite(uint8_t data) {
	soundTo(mainTicks());
	board.toSound = data, board.toFull = 1;
	soundAsk();
}

// --- The guards ---

// What the 6801, or the copy's 68705, finds at an address: the switches, or the RAM it shares
static uint8_t ownRead(unsigned address, uint8_t otherwise) {
	static const uint8_t switches[4] = { DSW0, DSW1, IN1, IN2 };
	return !(address & 0x800) ? input(switches[address & 3]) : (address & 0xC00) == 0xC00 ? board.ownRam[address & 0x3FF] : otherwise;
}

static void ownWrite(unsigned address, uint8_t data) {
	if ((address & 0xC00) == 0xC00) {
		board.ownRam[address & 0x3FF] = data;
	}
}

static void mainAsk(void) {
	board.main.irq = 1, board.main.vector = board.ownRam[0];
}

static uint8_t ownIn(unsigned port) {
	return port == 0 ? input(IN0) : port == 2 ? board.from : 0xFF;
}

static void coinLock(bool locked) {  // (there is one, for both slots)
	arcCoinLocks(3, locked ? 3 : 0);
}

static void ownOut(unsigned port, uint8_t data, uint8_t driven) {
	uint8_t const was = board.port[port];
	(void) driven;
	board.port[port] = data;
	if (port == 0) {
		coinLock(!(data & 0x10));
	}
	if (port == 0 && (was & ~data & 0x40)) {
		mainAsk();
	} else if (port == 1 && (data & ~was & 0x10)) {
		unsigned const address = board.port[3] | (data & 15u) << 8;
		if (board.port[0] & 0x80) {
			board.from = ownRead(address, board.from);
			arc6801Strobe(&board.own, &ownBus);
		} else {
			ownWrite(address, board.port[2]);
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
	uint8_t const rises = driven & data & ~board.port[1], falls = driven & ~data & board.port[1];
	board.pins = falls & 1 ? board.latch : board.pins;
	board.address = rises & 2 ? (uint16_t) ((board.address & 0xFF00) | board.port[0]) : board.address;
	board.address = rises & 4 ? (uint16_t) ((board.address & 0x00FF) | (board.port[0] & 15) << 8) : board.address;
	if ((falls & 0x10) && (data & 8)) {
		board.latch = ownRead(board.address, board.latch);
	} else if (falls & 0x10) {
		ownWrite(board.address, board.port[0]);
	}
	if (falls & 0x20) {
		board.ownRam[0x7C] = (uint8_t) (chance() % 6);  // (which letter comes next: what is to choose it isn't known)
		mainAsk();
	}
	board.port[1] = data;
}

// Two PALs of a copy's, which its program checks: each step turns the first one's four bits into others
static uint8_t palRead(unsigned n) {
	return n & 0x80 ? n & 3 ? 0xFF : (uint8_t) (board.pals[1] << 4) : n & 3 ? (uint8_t) chance() : (uint8_t) (board.pals[0] << 4);
}

static void palWrite(unsigned n, uint8_t data) {
	static const uint8_t steps[4][4] = { { 0x6, 0x4, 0x8, 0x1 }, { 0x4, 0x1, 0x8, 0x3 }, { 0x8, 0x4, 0x9, 0x2 }, { 0x8, 0x1, 0x2, 0x6 } };  // by bit
	static const uint8_t turns[4] = { 4, 1, 8, 2 };
	if (n & 0x80) {
		board.pals[1] = (data >> 4) ^ turns[n & 3];
		return;
	}
	uint8_t now = 0;
	for (unsigned bit = 0; bit < 4; bit++) {
		now ^= board.pals[0] >> bit & 1 ? 0 : steps[n & 3][bit];
	}
	board.pals[0] = now;
}

// --- The first Z80's bus ---

static void bankSet(void) {
	arcZ80Map(&mainBus, 0x8000, 0xBFFF, hw.program + 0x10000 + (size_t) (board.bank % hw.banks) * BANK, NULL);
}

static void hold(struct ArcZ80* p, bool now) {
	if (p->held && !now) {
		arcZ80Reset(p);
	}
	p->held = now;
}

static void control(uint8_t data) {  // the second board's
	board.bank = (data ^ 4) & 7, board.shown = data >> 6 & 1, board.turned = data >> 7;
	bankSet();
	secondTo(mainTicks());
	hold(&board.second, !(data & 0x10));
	if (hw.machine->guard == GUARD_6801) {
		bool const held = !(data & 0x20);
		guardTo(mainTicks());
		if (board.own.held && !held) {
			arc6801Reset(&board.own, &ownBus);
		}
		board.own.held = held;
	} else if (hw.machine->guard == GUARD_COPY) {
		bool const held = !(data & 0x20);
		guardTo(mainTicks());
		if (board.copy.held && !held) {
			arc6805Reset(&board.copy, &copyBus);
		}
		board.copy.held = held;
	}
}

static uint8_t firstRead(uint16_t at) {
	switch (at) {
	case 0xFA05:
		if (hw.machine->guard == GUARD_TAITO) {  // (two of its pins are the guard's: is a byte still to be read, on either side?)
			guardTo(mainTicks());
			return (uint8_t) ((input(IN0) & ~0x30) | (board.guard.toFull ? 0 : 0x10) | (board.guard.fromFull ? 0 : 0x20));
		}
		return input(IN0);
	case 0xFA03: case 0xFA04: case 0xFA06: case 0xFA07:
		return input(DSW0 + (at - 0xFA03));
	case 0xFC00:
		return latchRead();
	case 0xFE00:
		if (hw.machine->guard == GUARD_TAITO) {
			guardTo(mainTicks());
			return taitoGuardRead();
		}
		return hw.machine->guard == GUARD_RESISTOR ? 0xBF : 0;
	default:
		return 0;
	}
}

static void firstWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xFA00:
		board.quiet = 0;
		break;
	case 0xFA80:
		board.bank = data & 7, board.shown = data >> 6 & 1;
		bankSet();
		break;
	case 0xFB00:
		board.turned = data >> 7;
		coinLock(!(data & 0x10));
		break;
	case 0xFB80:
		secondTo(mainTicks());
		board.second.nmi = 1;
		break;
	case 0xFC00:
		latchWrite(data);
		break;
	case 0xFE00:
		if (hw.machine->guard == GUARD_TAITO) {
			guardTo(mainTicks());
			taitoGuardWrite(data);
		}
		break;
	default:
		break;
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at < 0xFA80) {
		return !(at & 3) ? latchRead() : (at & 3) == 1 ? soundTo(mainTicks()), waiting() : 0;
	} else if (at < 0xFE00) {
		return 0;
	}
	return (at & 0x7C) || at >= 0xFF80 ? 0 : at >= 0xFF00 ? input(DSW0 + (at & 3)) : palRead(at & 0x83);  // (only the copies come here)
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at < 0xFA80) {
		if (!(at & 3)) {
			latchWrite(data);
		} else if ((at & 3) == 3) {
			soundTo(mainTicks());
			chipsTo(arcCycles(&board.soundClock, mainTicks()));
			soundHold(data);
		}
	} else if (at < 0xFB00) {
		board.quiet = 0;
	} else if (at < 0xFB40) {
		secondTo(mainTicks());
		board.second.nmi = 1;
	} else if (at < 0xFB80) {
		control(data);
	} else if (at >= 0xFE00 && at < 0xFF00 && !(at & 0x7C)) {
		palWrite(at & 0x83, data);
	}
}

static void mainAcknowledge(void) {
	board.main.irq = 0;
}

// --- The second's ---

static uint8_t nothingRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nothingWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void secondAcknowledge(void) {
	board.second.irq = 0;
}

// --- The third's ---

static uint8_t chipRead(unsigned chip, unsigned port) {
	int64_t const now = arcZ80Now();
	chipsTo(now);
	uint8_t const data = chip ? ym3526Read(&board.opl, port) : ym2203Read(&board.opn, port, now);
	chipPins();
	return data;
}

static void chipWrite(unsigned chip, unsigned port, uint8_t data) {
	int64_t const now = arcZ80Now();
	chipsTo(now);
	if (chip) {
		ym3526Write(&board.opl, port, data);
	} else {
		ym2203Write(&board.opn, port, data, now);
	}
	chipPins();
}

static uint8_t fromMain(void) {
	uint8_t const data = board.toSound;
	board.toFull = 0;
	soundAsk();
	return data;
}

static void toMain(uint8_t data) {
	board.fromSound = data, board.fromFull = 1;
}

static void nmiSet(bool on) {
	board.nmiOn = on;
	soundAsk();
}

static uint8_t soundRead(uint16_t at) {
	if (hw.machine->board == FIRST) {
		return at == 0x9000 ? fromMain() : at == 0x9800 ? waiting() : (at & ~1) == 0xB000 ? chipRead(0, at & 1) : 0;
	}
	switch (at >> 12) {
	case 0x9: case 0xA:
		return chipRead(at >> 12 == 0xA, at & 1);
	case 0xB:
		return !(at & 3) ? fromMain() : (at & 3) == 1 ? waiting() : 0;
	default:
		return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (hw.machine->board == FIRST) {
		if (at == 0x9000) {
			toMain(data);
		} else if (at == 0xA000 || at == 0xA800) {
			nmiSet(at == 0xA800);
		} else if ((at & ~1) == 0xB000) {
			chipWrite(0, at & 1, data);
		}
		return;
	}
	if (at >> 12 == 0x9 || at >> 12 == 0xA) {
		chipWrite(at >> 12 == 0xA, at & 1, data);
	} else if (at >> 12 == 0xB && !(at & 3)) {
		toMain(data);
	} else if (at >> 12 == 0xB && (at & 3) < 3) {
		nmiSet((at & 3) == 1);
	}
}

static void soundEvent(int64_t now) {
	chipsTo(now);
	chipPins();
}

// --- Loading ---

static void clocksSet(void) {
	board.mainClock.hertz = (uint64_t) Z80_HERTZ * arcCpuPercent / 100, board.secondClock.hertz = Z80_HERTZ, board.soundClock.hertz = SOUND_HERTZ;
	board.guardClock.hertz = hw.machine->guardHertz ? hw.machine->guardHertz : 1;
	board.mainClock.base = board.secondClock.base = board.soundClock.base = board.guardClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.second);
	arcZ80Loaded(&board.sound);
	board.mainClock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	ym2203Loaded(&board.opn);
	ym3526Loaded(&board.opl);
	taitoGuardLoaded();
	arc6801Loaded(&board.own);
	arc6805Loaded(&board.copy);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&opl);
	board.bank &= 7, board.shown &= 1, board.turned &= 1, board.late &= 1, board.pals[0] &= 15, board.pals[1] &= 15;
	bankSet();
}

// Eight dots to a line, their upper two bits in the first half's two bytes and the lower two in the second's, each byte's in two halves
static bool straighten(struct ArcMemory* m) {
	uint8_t* const from = malloc(m->size);
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	size_t const half = m->size / 2;
	for (size_t n = 0; n < half / 2; n++) {  // (a line)
		uint32_t dots = 0;
		for (unsigned x = 0; x < 8; x++) {
			unsigned const upper = from[2 * n + (x >> 2)] >> (4 + (x & 3)), lower = from[half + 2 * n + (x >> 2)] >> (4 + (x & 3));
			unsigned const upper2 = from[2 * n + (x >> 2)] >> (x & 3), lower2 = from[half + 2 * n + (x >> 2)] >> (x & 3);
			dots |= (uint32_t) ((upper & 1) << 3 | (upper2 & 1) << 2 | (lower & 1) << 1 | (lower2 & 1)) << (4 * x);
		}
		memcpy(m->data + 4 * n, &dots, 4);
	}
	free(from);
	return true;
}

// A copy with its picture ROMs' wires in another order
static void unscramble(struct ArcMemory* m) {
	for (size_t i = 0; i < m->size; i++) {
		unsigned const d = m->data[i];
		bool const first = i < m->size / 2;
		unsigned const low = (d & 1) << (first ? 3 : 2) | (d >> 1 & 1) << (first ? 2 : 1) | (d >> 2 & 1) << (first ? 1 : 0) | (d >> 3 & 1) << (first ? 0 : 3);
		unsigned const high = first ? d & 0xF0 : (d & 0x80) | (d >> 4 & 1) << 6 | (d & 0x20) | (d >> 6 & 1) << 4;
		m->data[i] = (uint8_t) (high | low);
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("subcpu"), *const third = arcMemory("audiocpu"), *const plans = arcMemory("proms");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x10000 + BANK || !second || second->size < 0x8000 || !third || third->size < 0x10000 || !plans
			|| plans->size < 0x100 || !tiles || tiles->size < TILES * 32) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* const guard = m->guardHertz ? arcMemory(m->guard == GUARD_TAITO ? "bmcu:mcu" : "mcu") : NULL;
	if (m->guardHertz && (!guard || guard->size < (m->guard == GUARD_6801 ? 0x1000u : 0x800u))) {
		snprintf(problem, size, "This set lacks a ROM that arqCADE needs");
		return false;
	}
	static const char* const tags[PORTS] = { "DSW0", "DSW1", "IN0", "IN1", "IN2" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (!strcmp(set->init, "dland")) {
		unscramble(tiles);
	}
	if (!straighten(tiles)) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.tiles = (const uint32_t*) (const void*) tiles->data, hw.program = program->data, hw.plans = plans->data;
	hw.banks = (uint32_t) ((program->size - 0x10000) / BANK), hw.banks = hw.banks > BANKS ? BANKS : hw.banks;

	bool const firstBoard = m->board == FIRST;
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = firstBoard ? firstRead : mainRead, mainBus.writeOther = firstBoard ? firstWrite : mainWrite, mainBus.acknowledge = mainAcknowledge;
	arcZ80Map(&mainBus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&mainBus, 0xC000, 0xDFFF, board.video, board.video);
	arcZ80Map(&mainBus, 0xE000, 0xF7FF, board.shared, board.shared);
	arcZ80Map(&mainBus, 0xF800, 0xF9FF, board.color, board.color);
	if (!firstBoard) {
		arcZ80Map(&mainBus, 0xFC00, m->guard == GUARD_PALS ? 0xFDFF : 0xFFFF, board.ownRam, board.ownRam);
	}
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = nothingRead, secondBus.writeOther = nothingWrite, secondBus.acknowledge = secondAcknowledge;
	arcZ80Map(&secondBus, 0x0000, 0x7FFF, second->data, NULL);
	arcZ80Map(&secondBus, firstBoard ? 0x8000 : 0xE000, firstBoard ? 0x97FF : 0xF7FF, board.shared, board.shared);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, third->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x8FFF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE000, 0xFFFF, third->data + 0xE000, NULL);
	wiring = (struct TaitoGuardWiring) { .program = m->guard == GUARD_TAITO ? guard->data : NULL };
	taitoGuardWire(&board.guard, &wiring);
	ownBus = (struct Arc6801Bus) { .kind = ARC_6801U4, .program = m->guard == GUARD_6801 ? guard->data : NULL, .size = 0x1000, .in = ownIn, .out = ownOut };
	copyBus = (struct Arc6805Bus) { m->guard == GUARD_COPY ? guard->data : NULL, false, copyIn, copyOut };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.color, sizeof(board.color), 0xF800 };
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&opl);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// Its reset button's part: the watchdog's too
static void reset(void) {
	arcZ80Reset(&board.main);
	arcZ80Reset(&board.second);
	board.main.irq = board.second.irq = 0, board.second.nmi = 0;
	soundHold(true);
	soundHold(false);
	board.quiet = 0, board.shown = 0, board.turned = 0;
	if (hw.machine->board == FIRST) {
		board.bank = 0;
		coinLock(true);
	} else {  // (the latch is cleared: that holds the second Z80, and the guard)
		board.bank = 4, board.second.held = board.own.held = board.copy.held = 1;
		memset(board.port, 0, sizeof(board.port));
		board.from = 0, board.pals[0] = board.pals[1] = 0;
	}
	bankSet();
	if (hw.machine->guard == GUARD_TAITO) {
		taitoGuardPower();
	}
	board.address = 0, board.latch = 0;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.main);
	arcZ80Power(&board.second);
	arcZ80Power(&board.sound);
	ym2203Power(&board.opn);
	ym3526Power(&board.opl);
	bool const firstBoard = hw.machine->board == FIRST;
	double const psgGain = firstBoard ? 0.08 : 0.25, fmGain = firstBoard ? 1.0 : 0.25;
	arcStreamSet(&fm, (double) SOUND_HERTZ / YM2203_FM, SOUND_RATE, fmGain);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, psgGain * 2 / 3);  // (a PSG channel's most is half the whole here, and a third on MAME)
	arcStreamSet(&opl, (double) SOUND_HERTZ / YM3526_SAMPLE, SOUND_RATE, 0.5);
	if (hw.machine->guard == GUARD_6801) {
		arc6801Power(&board.own, &ownBus);
	} else if (hw.machine->guard == GUARD_COPY) {
		arc6805Power(&board.copy, &copyBus);
		board.pins = 0xFF;
	}
	board.random = 0x9D14ABD7;
	reset();
	if (hw.machine->guard == GUARD_COPY) {
		board.port[0] = board.port[1] = 0xFF;
	}
	if (arcMameLike) {  // (its screen starts at the picture's first line)
		uint64_t const ticks = (uint64_t) LATE_LINES * LINE_TICKS;
		board.late = 1;
		board.main.clock = arcCycles(&board.mainClock, ticks), board.second.clock = arcCycles(&board.secondClock, ticks);
		board.sound.clock = arcCycles(&board.soundClock, ticks), board.opn.fmAt = board.opn.psgAt = board.opl.at = board.sound.clock;
	}
}

// --- The picture ---

static uint8_t picture[LINES][WIDTH];

static void tile(unsigned code, unsigned color, bool flipX, bool flipY, int x, int y) {
	if (board.turned) {
		x = 248 - x, y = 248 - y, flipX = !flipX, flipY = !flipY;
	}
	if (x <= -8 || x >= WIDTH || y <= TOP - 8 || y >= TOP + HEIGHT) {
		return;
	}
	const uint32_t* const from = hw.tiles + (size_t) code * 8;
	for (int j = 0; j < 8; j++) {
		uint32_t const dots = from[flipY ? 7 - j : j];
		if (y + j < 0 || y + j >= LINES || dots == 0xFFFFFFFF) {
			continue;
		}
		for (int i = 0; i < 8; i++) {
			unsigned const dot = dots >> (4 * (flipX ? 7 - i : i)) & 15;
			if (dot != 15 && x + i >= 0 && x + i < WIDTH) {
				picture[y + j][x + i] = (uint8_t) (color | dot);
			}
		}
	}
}

static void objects(void) {
	int across = 0;
	for (unsigned at = OBJECTS; at < VIDEO; at += 4) {
		const uint8_t* const o = board.video + at;
		if (!(o[0] | o[1] | o[2] | o[3])) {
			continue;
		}
		const uint8_t* const plan = hw.plans + 0x80 + ((o[1] & 0xE0) >> 1);
		unsigned const from = (o[1] & 0x1Fu) * 0x80 + ((o[1] & 0xA0) == 0xA0 ? 0x1000 : 0);
		for (unsigned row = 0; row < 32; row++) {
			unsigned const how = plan[row / 2];
			if (how & 8) {
				continue;
			}
			across = how & 4 ? across : o[2] - (o[3] & 0x40 ? 256 : 0);  // (or it goes on beside the object before)
			for (unsigned x = 0; x < 2; x++) {
				const uint8_t* const t = board.video + ((from + x * 0x40 + (row & 7) * 2 + (how & 3) * 0x10) & (VIDEO - 1));
				tile(t[0] | (t[1] & 3u) << 8 | (o[3] & 15u) << 10, (t[1] & 0x3Cu) << 2, t[1] & 0x40, t[1] & 0x80, across + 8 * (int) x,
					(int) (row * 8 - o[0]) & 0xFF);
			}
		}
		across += 16;
	}
}

static void show(void) {
	memset(picture, 0xFF, sizeof(picture));
	if (board.shown) {
		objects();
	}
	uint32_t shown[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = (unsigned) board.color[2 * i] << 8 | board.color[2 * i + 1];
		shown[i] = (c >> 12) * 0x11 << 16 | (c >> 8 & 15) * 0x11 << 8 | (c >> 4 & 15) * 0x11;
	}
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = shown[picture[y][x]];
		}
	}
}

// --- A frame, from one blank's start to the next ---

static void blank(void) {
	if (++board.quiet >= WATCHDOG && !hw.machine->dogless) {
		reset();
	}
	board.second.irq |= !board.second.held;
	if (hw.machine->guard != GUARD_6801 && hw.machine->guard != GUARD_COPY) {
		board.main.irq = 1, board.main.vector = 0xFF;
	}
}

static void frame(void) {
	enum Guard const guard = hw.machine->guard;
	clocksSet();
	bool const late = board.late;
	board.late = 0;
	if (!late) {
		blank();
	}
	for (unsigned line = late ? LATE_LINES : 0; line < LINES_ALL; line++) {  // (they share RAM: none gets ahead of another by more than a line)
		uint64_t const end = (uint64_t) (line + 1) * LINE_TICKS;
		if (guard == GUARD_6801) {
			arc6801Line(&board.own, !late && line < BLANK_LINES);
		} else if (guard == GUARD_COPY) {
			arc6805Line(&board.copy, !late && (uint64_t) line * LINE_TICKS < (uint64_t) COPY_LINE * (BASE_HERTZ / 1000));
		}
		board.main.vector = guard == GUARD_6801 || guard == GUARD_COPY ? board.ownRam[0] : 0xFF;
		arcZ80Run(&board.main, &mainBus, arcCycles(&board.mainClock, end));
		secondTo(end);
		guardTo(end);
	}
	soundTo(TICKS_FRAME);
	chipsTo(arcCycles(&board.soundClock, TICKS_FRAME));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	if (hw.machine->board == SECOND) {
		arcStreamMix(&opl, sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME), guardPassed = arcClockFrame(&board.guardClock, TICKS_FRAME);
	arcZ80Frame(&board.main, arcClockFrame(&board.mainClock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	arcZ80Frame(&board.sound, passed);
	ym2203Frame(&board.opn, passed);
	ym3526Frame(&board.opl, passed);
	if (guard == GUARD_TAITO) {
		board.guard.cpu.clock -= guardPassed;
	} else if (guard == GUARD_6801) {
		arc6801Frame(&board.own, guardPassed);
	} else if (guard == GUARD_COPY) {
		board.copy.clock -= guardPassed;
	}
}

static void mode(void) {
}

const struct ArcBoard bublboblBoard = { "Taito boards of 1986 with three Z80s", load, unload, power, frame, mode };
