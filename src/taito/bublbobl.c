/* Copyright (c) Chris Moore, Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/bublbobl.cpp, taito/bublbobl_m.cpp, taito/bublbobl_v.cpp and taito/missb2.cpp (BSD-3-Clause). */

// Two boards of Taito's of 1986, and copies of the second. Two Z80s share RAM, and a third has the sound: a YM2203, and on the second
// board a YM3526 too. The whole picture is objects: each is a column of the video RAM, 16 dots wide, and a PROM says which parts of
// the column are where. A microcontroller guards the board: on the first a 68705; on the second a 6801 that also reads the switches,
// puts them in RAM that it shares with the first Z80, and interrupts it. The copies have two PALs in its place, or a 68705. A later one, of
// 1996, has nothing there; its objects have 256 colors, there are whole pictures behind them, and an MSM6295 for the YM2203.

#include "bublbobl.h"
#include "../cpu6801.h"
#include "../taitoguard.h"
#include "../ym2203.h"
#include "../ym3526.h"

#include "msm6295.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Samples {
	const uint8_t* rom;
	uint32_t size;
};
#define MSM6295_NAME(x) bubbleOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) ((a) < (m)->size ? (m)->rom[(a)] : 0)
#include "msm6295.inc"

enum {
	BASE_HERTZ = 24000000, LINE_TICKS = 384 * 4, LINES_ALL = 264, TICKS_FRAME = LINES_ALL * LINE_TICKS,
	Z80_HERTZ = 6000000, SOUND_HERTZ = 3000000, SOUND_RATE = SOUND_HERTZ / YM2203_PSG,
	WIDTH = 256, TOP = 16, HEIGHT = 224, BLANK_LINES = LINES_ALL - HEIGHT, LINES = 256, COLORS = 256,
	BANK = 0x4000, BANKS = 8, VIDEO = 0x2000, OBJECTS = 0x1D00, SHARED = 0x1800, OWN = 0x400, SOUND_RAM = 0x1000, TILES = 0x4000,
	WATCHDOG = 128,  // blanks
	LATE_TICKS = BASE_HERTZ / 60, OKI_RATE = 1056000 / 132, PICTURE = 0x1000, SECOND_RAM = 0x800,  // the copy of 1996's (MAME's frame: a guess)
	COPY_LINE = 16,  // milliseconds that a copy's 68705 has its interrupt asked for (MAME's authors' guess)
};
enum Port { DSW0, DSW1, IN0, IN1, IN2, PORTS };
struct Machine {
	const char* name;
	enum { FIRST, SECOND, LATE } board;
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
	{ "missb2", LATE, GUARD_NONE, 0, false },
	{ "bublpong", LATE, GUARD_NONE, 0, false },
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
	uint8_t secondBank, back;                      // the copy of 1996's: which picture is behind,
	uint8_t spare[3];
	uint8_t backColors[2 * COLORS], secondRam[SECOND_RAM];  // and in what colors
	struct Msm6295 oki;
	struct ArcClock okiClock;                      // in its samples
	int64_t okiAt;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *plans;
	const uint32_t* tiles;   // eight lines to each, four bits to a dot
	uint32_t banks;
	uint32_t ticks;          // to a frame
	const uint8_t *deep, *secondProgram;  // the copy of 1996's tiles, eight bits to a dot
	const uint8_t* pictures;
	uint16_t across[WIDTH];  // where each dot of a picture's line is
	struct Samples samples;
} hw;
static struct ArcZ80Bus mainBus, secondBus, soundBus;
static struct Arc6801Bus ownBus;
static struct Arc6805Bus copyBus;
static struct TaitoGuardWiring wiring;
static struct ArcStream fm, psg, opl, spoken;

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
	ym2203To(&board.opn, clock, &fm, &psg);  // (silent on the copy of 1996, which hasn't one)
	if (hw.machine->board != FIRST) {
		ym3526To(&board.opl, clock, &opl);
	}
}

static void okiTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.okiClock, ticks);
	while (board.okiAt < until) {
		int32_t out[64];
		uint32_t const n = until - board.okiAt < 64 ? (uint32_t) (until - board.okiAt) : 64;
		if (!bubbleOkiRun(&hw.samples, &board.oki, out, n)) {
			memset(out, 0, sizeof(out));
		}
		for (uint32_t i = 0; i < n; i++) {
			arcStreamAdd(&spoken, out[i], out[i]);
		}
		board.okiAt += n;
	}
}

static uint8_t okiWires(uint8_t data) {  // two pairs are crossed
	return (uint8_t) ((data & 0x99) | (data & 0x20) << 1 | (data & 0x40) >> 1 | (data & 2) << 1 | (data & 4) >> 1);
}

static void chipPins(void) {
	bool const both = hw.machine->board == SECOND;
	int64_t const first = ym2203Next(&board.opn), second = both ? ym3526Next(&board.opl) : INT64_MAX;
	if (hw.machine->board == LATE) {  // (its interrupt is the blank's)
		board.sound.event = ym3526Next(&board.opl);
		return;
	}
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
		int64_t const oplAt = board.opl.at;
		ym2203Reset(&board.opn);
		ym3526Power(&board.opl);
		board.opl.at = oplAt;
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
	} else if (hw.machine->board == LATE) {
		return at >= 0xFF00 ? at < 0xFF04 ? input(DSW0 + (at & 3)) : 0 : at & 0x7C ? 0 : board.ownRam[0x200 + (at & 0x83)];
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
		board.second.nmi |= hw.machine->board != LATE;
	} else if (at < 0xFB80) {
		if (hw.machine->board != LATE || at == 0xFB40) {
			control(data);
		}
	} else if (hw.machine->board == LATE) {
		if (at >= 0xFE00 && at < 0xFF00 && !(at & 0x7C)) {
			board.ownRam[0x200 + (at & 0x83)] = data;
		}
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

static void secondBankSet(void) {
	arcZ80Map(&secondBus, 0x9000, 0xAFFF, hw.secondProgram + 0x8000 + (size_t) board.secondBank * 0x1000, NULL);
}

static uint8_t pictureRead(uint16_t at) {  // the copy of 1996's second Z80 chooses the pictures, whose colors it has in its ROM
	return at == 0xD003 ? board.back : 0;
}

static void pictureWrite(uint16_t at, uint8_t data) {
	if (at == 0xD000) {
		board.secondBank = (data >> 1 & 1) | (data & 1) << 2;
		secondBankSet();
	} else if (at == 0xD003) {
		board.back = data;
	}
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
	if (hw.machine->board == LATE && at >> 12 == 0x9) {
		okiTo(arcTicks(&board.soundClock, arcZ80Now()));
		return at == 0x9000 ? okiWires(bubbleOkiRead(&board.oki)) : 0;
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
	if (hw.machine->board == LATE && at >> 12 == 0x9) {
		if (at == 0x9000) {
			okiTo(arcTicks(&board.soundClock, arcZ80Now()));
			bubbleOkiWrite(&hw.samples, &board.oki, okiWires(data));
		}
	} else if (at >> 12 == 0x9 || at >> 12 == 0xA) {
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

static void soundAcknowledge(void) {
	board.sound.irq = hw.machine->board == LATE ? 0 : board.sound.irq;
}

// --- Loading ---

static void clocksSet(void) {
	board.mainClock.hertz = (uint64_t) Z80_HERTZ * arcCpuPercent / 100, board.secondClock.hertz = Z80_HERTZ, board.soundClock.hertz = SOUND_HERTZ;
	board.guardClock.hertz = hw.machine->guardHertz ? hw.machine->guardHertz : 1;
	board.mainClock.base = board.secondClock.base = board.soundClock.base = board.guardClock.base = board.okiClock.base = BASE_HERTZ;
	board.okiClock.hertz = OKI_RATE;
	hw.ticks = hw.machine->board == LATE && arcMameLike ? LATE_TICKS : TICKS_FRAME;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.second);
	arcZ80Loaded(&board.sound);
	board.mainClock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	ym2203Loaded(&board.opn);
	if (hw.machine->board != FIRST) {
		ym3526Loaded(&board.opl);
	}
	if (hw.machine->board == LATE) {
		bubbleOkiLoaded(&board.oki);
		board.okiClock.rest %= BASE_HERTZ, board.secondBank &= 5;
		board.okiAt = board.okiAt < 0 || board.okiAt > OKI_RATE ? 0 : board.okiAt;
		secondBankSet();
	}
	taitoGuardLoaded();
	if (hw.machine->guard == GUARD_6801) {
		arc6801Loaded(&board.own);
	} else if (hw.machine->guard == GUARD_COPY) {
		arc6805Loaded(&board.copy);
	}
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&opl);
	arcStreamLoaded(&spoken);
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

// The same for the copy of 1996: two bits of the eight in each quarter
static bool straightenDeep(struct ArcMemory* m) {
	uint8_t* const from = malloc(m->size);
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	size_t const quarter = m->size / 4;
	for (size_t i = 0; i < m->size; i++) {
		size_t const at = i / 8 * 2 + (i >> 2 & 1);
		unsigned dot = 0;
		for (unsigned q = 0; q < 4; q++) {
			unsigned const byte = from[q * quarter + at] >> (i & 3);
			dot = dot << 2 | (byte >> 4 & 1) << 1 | (byte & 1);
		}
		m->data[i] = (uint8_t) dot;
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
	static const char* const tags[2][PORTS] = { { "DSW0", "DSW1", "IN0", "IN1", "IN2" }, { "DSW1", "DSW2", "P1", "P2", "" } };  // (the second the copies' of 1996)
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[m->board == LATE][i]);
	}
	if (!strcmp(set->init, "dland")) {
		unscramble(tiles);
	}
	bool const late = m->board == LATE;
	const struct ArcMemory *const pictures = late ? arcMemory("gfx2") : NULL, *const samples = late ? arcMemory("oki") : NULL;
	if (late && (tiles->size < TILES * 64 || !pictures || pictures->size < 0x200 * PICTURE || !samples || second->size < 0xE000)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	if (!(late ? straightenDeep(tiles) : straighten(tiles))) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	if (late) {
		bool const plain = !strcmp(set->machine, "bublpong");
		hw.deep = tiles->data, hw.pictures = pictures->data, hw.secondProgram = second->data;
		hw.samples = (struct Samples) { samples->data, (uint32_t) samples->size };
		for (unsigned x = 0; x < WIDTH; x++) {
			static const uint16_t weights[8] = { 1, 2048, 8, 4, 256, 1024, 512, 2 };
			for (unsigned bit = 0; bit < 8; bit++) {
				hw.across[x] = (uint16_t) (hw.across[x] + (x >> bit & 1) * (plain ? 1u << (bit < 4 ? bit : bit + 4) : weights[bit]));
			}
		}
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
		arcZ80Map(&mainBus, 0xFC00, m->guard == GUARD_PALS || late ? 0xFDFF : 0xFFFF, board.ownRam, board.ownRam);
	}
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = nothingRead, secondBus.writeOther = nothingWrite, secondBus.acknowledge = secondAcknowledge;
	arcZ80Map(&secondBus, 0x0000, 0x7FFF, second->data, NULL);
	arcZ80Map(&secondBus, firstBoard ? 0x8000 : 0xE000, firstBoard ? 0x97FF : 0xF7FF, board.shared, board.shared);
	if (late) {
		secondBus.readOther = pictureRead, secondBus.writeOther = pictureWrite;
		arcZ80Map(&secondBus, 0xB000, 0xB1FF, second->data + 0xB000, NULL);
		arcZ80Map(&secondBus, 0xC000, 0xC1FF, board.backColors, board.backColors);
		arcZ80Map(&secondBus, 0xC800, 0xCFFF, board.secondRam, board.secondRam);
		secondBankSet();
	}
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent, soundBus.acknowledge = soundAcknowledge;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, third->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x8FFF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE000, late ? 0xEFFF : 0xFFFF, third->data + 0xE000, NULL);
	wiring = (struct TaitoGuardWiring) { .program = m->guard == GUARD_TAITO ? guard->data : NULL };
	taitoGuardWire(&board.guard, &wiring);
	ownBus = (struct Arc6801Bus) { .kind = ARC_6801U4, .program = m->guard == GUARD_6801 ? guard->data : NULL, .size = 0x1000, .in = ownIn, .out = ownOut };
	copyBus = (struct Arc6805Bus) { m->guard == GUARD_COPY ? guard->data : NULL, false, copyIn, copyOut };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / (late && arcMameLike ? LATE_TICKS : TICKS_FRAME);
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.color, sizeof(board.color), 0xF800 };
	if (late) {
		arcWatched[3] = (struct ArcWork) { board.backColors, sizeof(board.backColors), 0xC000 };
		arcStreamPart(&spoken);
	}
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
	if (hw.machine->board == LATE) {
		bubbleOkiReset(&board.oki);
		board.sound.irq = 0;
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
	bubbleOkiPower(&board.oki, true);
	double const psgGain = firstBoard ? 0.08 : 0.25, fmGain = firstBoard ? 1.0 : 0.25;
	arcStreamSet(&fm, (double) SOUND_HERTZ / YM2203_FM, SOUND_RATE, fmGain);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, psgGain);
	arcStreamSet(&opl, (double) SOUND_HERTZ / YM3526_SAMPLE, SOUND_RATE, hw.machine->board == LATE ? 0.4 : 0.5);
	arcStreamSet(&spoken, OKI_RATE, SOUND_RATE, 0.4 * 16);
	if (hw.machine->guard == GUARD_6801) {
		arc6801Power(&board.own, &ownBus);
	} else if (hw.machine->guard == GUARD_COPY) {
		arc6805Power(&board.copy, &copyBus);
		board.pins = 0xFF;
	}
	board.random = 0x9D14ABD7;
	if (hw.machine->board == LATE) {
		secondBankSet();
	}
	reset();
	if (hw.machine->guard == GUARD_COPY) {
		board.port[0] = board.port[1] = 0xFF;
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// --- The picture ---

static uint8_t picture[LINES][WIDTH];
static uint32_t hues[COLORS];  // the objects' colors

static uint32_t hue(const uint8_t* at) {
	return (at[0] >> 4) * 0x110000u + (at[0] & 15) * 0x1100u + (at[1] >> 4) * 0x11u;
}

static void tile(unsigned code, unsigned color, bool flipX, bool flipY, int x, int y) {
	if (arcPictureSkipped) {
		return;
	}
	if (board.turned) {
		x = 248 - x, y = 248 - y, flipX = !flipX, flipY = !flipY;
	}
	if (x <= -8 || x >= WIDTH || y <= TOP - 8 || y >= TOP + HEIGHT) {
		return;
	}
	if (hw.machine->board == LATE) {
		const uint8_t* const deep = hw.deep + (size_t) code * 64;
		for (int j = 0; j < 8; j++) {
			for (int i = 0; i < 8; i++) {
				unsigned const dot = deep[(flipY ? 7 - j : j) * 8 + (flipX ? 7 - i : i)];
				if (dot != 0xFF && x + i >= 0 && x + i < WIDTH && y + j >= TOP && y + j < TOP + HEIGHT) {
					arcPicture[(y + j - TOP) * WIDTH + x + i] = hues[dot];
				}
			}
		}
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
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hues[i] = hue(board.color + 2 * i);
	}
	if (hw.machine->board == LATE) {
		uint32_t* to = arcPicture;
		for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
			const uint8_t* const from = hw.pictures + ((size_t) (board.back & 0x1F) << 4 | y >> 4) * PICTURE + (y & 15) * 16;
			for (unsigned x = 0; x < WIDTH; x++) {
				*to++ = !board.shown ? arcMameLike ? 0xFF : hues[COLORS - 1] : hue(board.backColors + 2 * from[hw.across[x]]);
			}
		}
		if (board.shown) {
			objects();
		}
		return;
	}
	memset(picture, 0xFF, sizeof(picture));
	if (board.shown) {
		objects();
	}
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = hues[picture[y][x]];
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
	board.sound.irq |= hw.machine->board == LATE && !board.sound.held;
}

static void frame(void) {
	enum Guard const guard = hw.machine->guard;
	clocksSet();
	bool const late = board.late;
	board.late = 0;
	if (!late) {
		blank();
	}
	for (unsigned line = 0; line < LINES_ALL; line++) {  // (they share RAM: none gets ahead of another by more than a line)
		uint64_t const end = (uint64_t) (line + 1) * hw.ticks / LINES_ALL;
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
	soundTo(hw.ticks);
	chipsTo(arcCycles(&board.soundClock, hw.ticks));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	if (hw.machine->board != FIRST) {
		arcStreamMix(&opl, sums, n);
	}
	if (hw.machine->board == LATE) {
		okiTo(hw.ticks);
		arcStreamMix(&spoken, sums, n);
		board.okiAt -= arcClockFrame(&board.okiClock, hw.ticks);
	}
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.soundClock, hw.ticks), guardPassed = arcClockFrame(&board.guardClock, hw.ticks);
	arcZ80Frame(&board.main, arcClockFrame(&board.mainClock, hw.ticks));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, hw.ticks));
	arcZ80Frame(&board.sound, passed);
	ym2203Frame(&board.opn, passed);
	if (hw.machine->board != FIRST) {
		ym3526Frame(&board.opl, passed);
	}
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
