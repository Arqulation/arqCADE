/* Copyright (c) Luca Elia, Mirko Buffoni, Takahiro Nogi, smf, AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tnzs.cpp, taito/tnzs_video.cpp and devices/machine/upd4701.cpp (BSD-3-Clause). */

// Seta's boards for Taito of 1987 to 1990 (their numbers start with P0): two Z80s that share RAM, and Seta's sprite chips for all of
// the picture. The second Z80 has the switches, most often through an 8742, and the sound: a YM2203, and on some a third Z80 for
// it. A processor that is behind catches up when another touches what they share.

#include "p0.h"
#include "../upi41.h"
#include "../x1001.h"
#include "../ym2203.h"

#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) p0Opm##x
#include "opm.inc"

enum {
	BASE_HERTZ = 70980000, FRAME_60 = BASE_HERTZ / 60, FRAME_59 = 1200000,  // (59.15 pictures a second)
	Z80_HERTZ = 6000000, SAMPLES_HERTZ = 3000000, FM_HERTZ = 3000000, GUARD_HERTZ = 6000000 / 15, SOUND_RATE = FM_HERTZ / 64,
	WIDTH = 256, TOP = 16, HEIGHT = 224, COLORS = 512, BACK_COLOR = 0x1F0, HALF = 0x800, SHARED = 0x1000, RAM = 0x2000, BANK = 0x4000,
	DC = 14,  // how slowly the capacitor after the DAC follows
};
enum Port { DSWA, DSWB, IN0, IN1, IN2, COIN1, COIN2, AN1, AN2, PORTS };
struct Machine {
	const char* name;
	uint32_t frame;               // in BASE_HERTZ, from a blank to the next
	enum Kind {
		PLAIN,                    // the switches are the second Z80's to read
		GUARD,                    // an 8742 has them, and the coins
		GUARD_LOST,               // whose program was never read out
		SAMPLES,                  // a third Z80 plays samples on a DAC
		SOUND, SOUND_BANKED,      // or has the YM2203; and a DAC, with more program
		COPY,                     // a copy, with a YM2151
	} kind;
	enum { ON_PROM, ON_FIRST, ON_SECOND } colors;  // where the colors are
	uint16_t colorsAt, colorsSize;
	bool dials;                   // a µPD4701 counts two dials
	double psgGain, fmGain;
	uint8_t locksAt;              // the first coin slot's lock is this bit of the 8742's port, or of the second Z80's register; 0 for none
	bool openLow, oneLock;        // it is open at 0, where the others' are at 1; it is both slots'
};
static const struct Machine machines[] = {
	{ "plumppop", FRAME_60, GUARD, ON_PROM, 0, 0, true, 0.3, 0.3, 6, false, false },
	{ "jpopnics", FRAME_60, COPY, ON_FIRST, 0xF800, 0x800, true, 0, 0.3, 0, false, false },
	{ "extrmatn", FRAME_60, GUARD, ON_PROM, 0, 0, false, 0.3, 0.3, 6, false, false },
	{ "arknoid2", FRAME_60, GUARD_LOST, ON_PROM, 0, 0, true, 0.3, 0.3, 0, false, false },
	{ "kageki", FRAME_60, SAMPLES, ON_FIRST, 0xF800, 0x400, false, 0.15, 0.35, 5, false, true },
	{ "tnzs", FRAME_59, GUARD, ON_FIRST, 0xF800, 0x400, false, 0.3, 0.3, 6, true, false },
	{ "tnzsb", FRAME_59, SOUND, ON_SECOND, 0xF000, 0x400, false, 1.0, 2.0, 4, false, false },
	{ "kabukiz", FRAME_59, SOUND_BANKED, ON_SECOND, 0xF800, 0x400, false, 1.0, 2.0, 4, false, false },
	{ "insectx", FRAME_60, PLAIN, ON_FIRST, 0xF800, 0x400, false, 0.3, 0.3, 2, false, false },
};

// What answers for the 8742 that was never read out, from what the program expects of it: it counts coins and credits.
struct Lost {
	uint8_t starting;            // how many bytes are left of what it says after a reset
	uint8_t coinage[4], next;    // coins and credits, for each slot; and which the program sets next
	uint8_t command, credits, creditsRead;
	uint8_t coins[2], seen, report;
	uint8_t spare[3];
};
static struct {
	struct ArcZ80 first, second, third;
	struct ArcClock firstClock, secondClock, thirdClock, fmClock, guardClock;
	struct X1001 sprites;
	struct Ym2203 opn;
	struct Upi41 guard;
	struct Lost lost;
	int64_t dacAt, dacRest;      // the DAC, in the FM chip's clocks; and the level the capacitor after it is at
	int32_t dacSum;
	uint32_t from[2];            // the dials' counts when they were last set to 0
	uint8_t shared[SHARED], secondRam[SHARED], thirdRam[RAM], banked[2][BANK];
	uint8_t color[2 * HALF];
	uint8_t bank, secondBank, thirdBank, select, latch, dac;  // select: what a program or the 8742 looks at next
	uint8_t fmAsks, dialsHeld, late;
	uint8_t dacPart;             // how much of a sample dacSum has
	uint8_t spare[6];
} board;
static struct Opm opm;           // (the copy's)
static int64_t opmAt;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *secondProgram, *thirdProgram, *proms;
	uint32_t thirdSize;
	struct X1001Rom rom;
} hw;
static struct ArcZ80Bus firstBus, secondBus, thirdBus;
static struct Upi41Bus guardBus;
static struct ArcStream fm, psg, dac;
static uint8_t codes[2 * 0x1000];  // the sprite chip's as the first Z80 reads them, for arcrun to compare with MAME's

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// --- What time it is for each, and those that catch up ---

static uint64_t firstTicks(void) {
	return arcTicks(&board.firstClock, arcZ80Now());
}

static uint64_t secondTicks(void) {
	return arcTicks(&board.secondClock, arcZ80Now());
}

static uint64_t thirdTicks(void) {
	return arcTicks(&board.thirdClock, arcZ80Now());
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

static void thirdTo(uint64_t ticks) {
	if (hw.thirdProgram) {
		arcZ80Run(&board.third, &thirdBus, arcCycles(&board.thirdClock, ticks));
	}
}

static void guardTo(uint64_t ticks) {
	upi41Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
}

// The DAC has no clock of its own: a sample is what it gave on average for as long as one of the PSG's lasts.
static void dacTo(int64_t clock) {
	while (board.dacAt < clock) {
		int64_t const rest = YM2203_PSG - board.dacPart, some = clock - board.dacAt < rest ? clock - board.dacAt : rest;
		board.dacSum += (board.dac - 128) * 256 / YM2203_PSG * (int32_t) some;
		board.dacAt += some, board.dacPart = (uint8_t) (board.dacPart + some);
		if (some == rest) {
			int32_t const sound = board.dacSum - (int32_t) (board.dacRest >> DC);
			board.dacRest += sound;
			board.dacSum = 0, board.dacPart = 0;
			arcStreamAdd(&dac, sound, sound);
		}
	}
}

static void dacWrite(uint64_t ticks, uint8_t data) {
	dacTo(arcCycles(&board.fmClock, ticks));
	board.dac = data;
}

static int64_t opnTo(uint64_t ticks) {
	int64_t const now = arcCycles(&board.fmClock, ticks);
	ym2203To(&board.opn, now, &fm, &psg);
	return now;
}

static int64_t opmTo(uint64_t ticks) {
	static int16_t out[2 * 1024];
	int64_t const now = arcCycles(&board.fmClock, ticks);
	while (opmAt < now) {
		int64_t const some = now - opmAt < 64 * 1000 ? now - opmAt : 64 * 1000;
		unsigned const n = p0OpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const both = out[2 * i] + out[2 * i + 1];
			arcStreamAdd(&fm, both, both);  // (one speaker)
		}
		opmAt += some;
	}
	return now;
}

// --- The switches ---

// The µPD4701: two counts of 12 bits, and three switches of its own, which one board has the coins on
static uint8_t dialRead(unsigned n) {
	if (!hw.machine->dials) {
		return 0;
	}
	unsigned const count = board.dialsHeld ? 0 : (*hw.port[AN1 + (n >> 1)] - board.from[n >> 1]) & 0xFFF;
	unsigned on = 0;
	if (hw.machine->kind == GUARD_LOST) {
		on = (input(COIN1) & 1 ? 0 : 4) | (input(COIN2) & 1 ? 0 : 2) | (input(IN2) & 1 ? 0 : 1);
	}
	return (uint8_t) (n & 1 ? count >> 8 | (on ? on | 8 : 0) << 4 : count);
}

static void dialsReset(bool held) {
	if (held || board.dialsHeld) {
		board.from[0] = *hw.port[AN1], board.from[1] = *hw.port[AN2];
	}
	board.dialsHeld = held;
}

static uint8_t guardIn(unsigned port) {
	return port == 2 ? input(IN2) : board.select == 0x0A ? input(IN2) : board.select == 0x0C ? input(IN0) : board.select == 0x0D ? input(IN1) : 0xFF;
}

static void locksWrite(uint8_t data) {
	const struct Machine* const m = hw.machine;
	if (m->locksAt) {
		unsigned const closed = (unsigned) (m->openLow ? data : ~data) >> m->locksAt;
		arcCoinLocks(3, m->oneLock ? closed & 1 ? 3 : 0 : closed);
	}
}

static void guardOut(unsigned port, uint8_t data) {
	if (port == 2) {
		board.select = data & 15;
		locksWrite(data);  // (and two coin counters)
	}
}

static bool guardTest(unsigned n) {
	return input(COIN1 + n) & 1;
}

static void lostReset(void) {
	uint8_t const seen = board.lost.seen, creditsRead = board.lost.creditsRead;
	board.lost = (struct Lost) { .starting = 3, .coinage = { 1, 1, 1, 1 }, .seen = seen, .creditsRead = creditsRead };
}

// At each blank: bits 0 and 1 are the coin slots, 2 the service switch and 3 the tilt switch.
static void lostCoins(void) {
	struct Lost* const l = &board.lost;
	uint8_t const now = (uint8_t) ((input(COIN1) & 1) | (input(COIN2) & 1) << 1 | (~input(IN2) & 3) << 2);
	if (now & 8) {
		l->report = now;
	} else if (now && now != l->seen) {
		for (unsigned slot = 0; slot < 2; slot++) {
			if ((now >> slot & 1) && ++l->coins[slot] >= l->coinage[2 * slot]) {
				l->coins[slot] -= l->coinage[2 * slot];
				l->credits += l->coinage[2 * slot + 1];
				l->credits = l->credits > 9 ? 9 : l->credits;
			}
		}
		l->credits += now >> 2 & 1;
		l->report = now;
	} else {
		l->report = 0;
	}
	l->seen = now;
	arcCoinLocks(3, l->credits < 9 ? 0 : 3);
}

static uint8_t lostRead(unsigned a0) {
	static const uint8_t hello[4] = { 0, 0x5A, 0xAA, 0x55 };
	struct Lost* const l = &board.lost;
	if (a0) {
		return l->report & 8 ? 0xE1 : l->report & 1 ? 0x11 : l->report & 2 ? 0x21 : l->report & 4 ? 0x31 : 0x01;
	} else if (l->starting) {
		return hello[l->starting--];
	} else if (l->command == 0x41) {
		return l->credits;
	} else if (l->command != 0xC1) {
		return 0xFF;
	} else if (l->creditsRead) {
		return input(IN0);
	}
	l->creditsRead = 1;
	if (l->report & 8) {
		l->starting = 3;
		return 0xEE;
	}
	return l->credits;
}

static void lostWrite(unsigned a0, uint8_t data) {
	struct Lost* const l = &board.lost;
	if (!a0) {
		l->credits += l->command == 0x41 ? data : 0;
		return;
	}
	if (l->starting) {
		l->coinage[l->next] = data;
		l->next = (l->next + 1) & 3;
	}
	l->creditsRead = data == 0xC1 ? 0 : l->creditsRead;
	l->credits -= data == 0x15 && l->credits ? 1 : 0;
	l->command = data;
}

// The board whose YM2203 has the sixteen DIP switches on four pins, two of each eight at a time
static uint8_t fourSwitches(void) {
	static const uint8_t which[4] = { 0, 2, 1, 3 };
	unsigned const n = which[board.select & 3], a = input(DSWA) >> n, b = input(DSWB) >> n;
	return (uint8_t) ((b >> 4 & 1) << 3 | (b & 1) << 2 | (a >> 4 & 1) << 1 | (a & 1));
}

// --- The YM2203 ---

// On two boards its timers are the third Z80's NMI.
static void opnPins(void) {
	if (hw.machine->kind != SOUND && hw.machine->kind != SOUND_BANKED) {
		return;
	}
	bool const asks = ym2203Irq(&board.opn);
	int64_t const next = ym2203Next(&board.opn);
	board.third.nmi |= asks && !board.fmAsks;
	board.fmAsks = asks;
	board.third.event = next == INT64_MAX ? next : arcCycles(&board.thirdClock, arcTicks(&board.fmClock, next));
}

static uint8_t opnRead(unsigned port, uint64_t ticks) {
	int64_t const now = opnTo(ticks);
	enum Kind const kind = hw.machine->kind;
	if (port && board.opn.address == 0x0E && kind != SOUND && kind != SOUND_BANKED) {
		return kind == SAMPLES ? fourSwitches() : input(DSWA);
	} else if (port && board.opn.address == 0x0F && (kind == PLAIN || kind == GUARD || kind == GUARD_LOST)) {
		return input(DSWB);
	}
	uint8_t const data = ym2203Read(&board.opn, port, now);
	opnPins();
	return data;
}

static void thirdBankSet(void) {
	arcZ80Map(&thirdBus, 0x8000, 0xBFFF, hw.thirdProgram + (size_t) board.thirdBank * BANK % hw.thirdSize, NULL);
}

static void opnWrite(unsigned port, uint64_t ticks, uint8_t data) {
	int64_t const now = opnTo(ticks);
	ym2203Write(&board.opn, port, data, now);
	opnPins();
	unsigned const reg = board.opn.address;
	if (!port || (reg & 0xFE) != 0x0E || !(board.opn.psg.regs[7] >> (reg == 0x0E ? 6 : 7) & 1)) {
		return;  // (its two ports, where the program has made them outputs)
	}
	if (hw.machine->kind == SAMPLES && reg == 0x0F) {
		thirdTo(ticks);
		board.select = data;
		board.third.nmi |= !(data & 0x40);
	} else if (hw.machine->kind == SOUND_BANKED && reg == 0x0E) {
		if (data != 0xFF) {  // (what a program sets both to at its start)
			board.thirdBank = data & 7;
			thirdBankSet();
		}
	} else if (hw.machine->kind == SOUND_BANKED) {
		dacWrite(ticks, data);
	}
}

// --- The first Z80's bus ---

static void bankSet(void) {
	uint8_t* const ram = board.bank < 2 ? board.banked[board.bank] : NULL;
	arcZ80Map(&firstBus, 0x8000, 0xBFFF, ram ? ram : hw.program + (size_t) board.bank * BANK, ram);
}

static uint8_t firstRead(uint16_t at) {
	unsigned const n = at & 0xFFF;
	switch (at >> 12) {
	case 0xC:
		return (uint8_t) board.sprites.codes[n];
	case 0xD:
		return (uint8_t) (board.sprites.codes[n] >> 8);
	case 0xE:
		secondTo(firstTicks());
		return board.shared[n];
	default:
		return at >= 0xF000 && n < X1001_LINES ? board.sprites.lines[n] : 0;
	}
}

static void firstWrite(uint16_t at, uint8_t data) {
	unsigned const n = at & 0xFFF;
	switch (at >> 12) {
	case 0xC:
		board.sprites.codes[n] = (uint16_t) ((board.sprites.codes[n] & 0xFF00) | data);
		break;
	case 0xD:
		board.sprites.codes[n] = (uint16_t) ((board.sprites.codes[n] & 0x00FF) | data << 8);
		break;
	case 0xE:
		secondTo(firstTicks());
		board.shared[n] = data;
		break;
	case 0xF:
		if (n < X1001_LINES) {
			board.sprites.lines[n] = data;
		} else if (n < 0x400) {
			board.sprites.control[n & 3] = data;
		} else if (n == 0x400) {
			board.sprites.opaque = data;
		} else if (n == 0x600) {
			secondTo(firstTicks());
			if (board.second.held && (data & 0x10)) {
				arcZ80Reset(&board.second);
			}
			board.second.held = !(data & 0x10);
			board.bank = data & 7;
			bankSet();
		}
		break;
	default:
		break;
	}
}

static void firstAcknowledge(void) {
	board.first.irq = 0;
}

// --- The second's ---

static void secondBankSet(void) {
	arcZ80Map(&secondBus, 0x8000, 0x9FFF, hw.secondProgram + 0x8000 + board.secondBank * 0x2000, NULL);
}

static uint8_t secondRead(uint16_t at) {
	enum Kind const kind = hw.machine->kind;
	if (kind == COPY) {
		switch (at) {
		case 0xB001: {
			int64_t const now = arcCycles(&board.fmClock, secondTicks());
			return p0OpmStatus(&opm, (uint32_t) (now > opmAt ? now - opmAt : 0));
		}
		case 0xC000: case 0xC001:
			return input(IN1 + (at & 1));
		case 0xC600: case 0xC601:
			return input(DSWA + (at & 1));
		default:
			return at >= 0xF000 && at < 0xF004 ? dialRead(at & 3) : at == 0xB000 ? 0xFF : 0;
		}
	}
	bool const own = kind != SOUND && kind != SOUND_BANKED;
	if (at >= 0xB000 && at < 0xB004) {
		return own ? at < 0xB002 ? opnRead(at & 1, secondTicks()) : 0 : at >= 0xB002 ? input(DSWA + (at & 1)) : 0;
	} else if (at >= 0xC000 && at < 0xC003) {
		if (kind == GUARD && at < 0xC002) {
			guardTo(secondTicks());
			return upi41Read(&board.guard, &guardBus, at & 1);
		}
		return kind == GUARD_LOST ? at < 0xC002 ? lostRead(at & 1) : 0 : kind == GUARD ? 0 : input(IN0 + (at & 3));
	}
	return at >= 0xF000 && at < 0xF004 ? dialRead(at & 3) : 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	enum Kind const kind = hw.machine->kind;
	if (at == 0xA000) {
		board.secondBank = data & 3;
		secondBankSet();
		if (kind != GUARD) {
			locksWrite(data);
		}
		if (hw.machine->dials) {
			dialsReset(data & 0x20);
		}
		if (kind == GUARD && (data & 4)) {
			guardTo(secondTicks());
			upi41Reset(&board.guard, &guardBus);
		} else if (kind == GUARD_LOST && (data & 4)) {
			lostReset();
		}
	} else if (at == 0xB000 || at == 0xB001) {
		if (kind == COPY) {
			opmTo(secondTicks());
			(at & 1 ? p0OpmWrite : p0OpmAddress)(&opm, data);
		} else if (kind != SOUND && kind != SOUND_BANKED) {
			opnWrite(at & 1, secondTicks(), data);
		}
	} else if (at == 0xB004 && (kind == SOUND || kind == SOUND_BANKED)) {
		thirdTo(secondTicks());
		board.latch = data;
		board.third.irq = 1;
	} else if ((at == 0xC000 || at == 0xC001) && kind == GUARD) {
		guardTo(secondTicks());
		upi41Write(&board.guard, &guardBus, at & 1, data);
	} else if ((at == 0xC000 || at == 0xC001) && kind == GUARD_LOST) {
		lostWrite(at & 1, data);
	}
}

static void secondAcknowledge(void) {
	board.second.irq = 0;
}

// --- The third's ---

static uint8_t thirdRead(uint16_t at) {
	(void) at;
	return 0;
}

static void thirdWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t thirdIn(uint16_t port) {
	port &= 0xFF;
	return hw.machine->kind == SAMPLES ? board.select : port < 2 ? opnRead(port, thirdTicks()) : port == 2 ? board.latch : 0;
}

static void thirdOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (hw.machine->kind == SAMPLES) {
		dacWrite(thirdTicks(), data);
	} else if (port < 2) {
		opnWrite(port, thirdTicks(), data);
	}
}

static void thirdEvent(int64_t now) {
	opnTo(arcTicks(&board.thirdClock, now));
	opnPins();
}

static void thirdAcknowledge(void) {
	board.third.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.firstClock.hertz = (uint64_t) Z80_HERTZ * arcCpuPercent / 100;
	board.secondClock.hertz = Z80_HERTZ, board.fmClock.hertz = FM_HERTZ, board.guardClock.hertz = GUARD_HERTZ;
	board.thirdClock.hertz = hw.machine->kind == SAMPLES ? SAMPLES_HERTZ : Z80_HERTZ;
	board.firstClock.base = board.secondClock.base = board.thirdClock.base = board.fmClock.base = board.guardClock.base = BASE_HERTZ;
}

static void banksSet(void) {
	bankSet();
	secondBankSet();
	if (hw.machine->kind == SOUND_BANKED) {
		thirdBankSet();
	}
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.first);
	arcZ80Loaded(&board.second);
	arcZ80Loaded(&board.third);
	board.firstClock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ, board.thirdClock.rest %= BASE_HERTZ;
	board.fmClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	if (hw.machine->kind == GUARD) {
		upi41Loaded(&board.guard);
	}
	ym2203Loaded(&board.opn);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&dac);
	if (hw.machine->kind == COPY) {
		p0OpmLoaded(&opm);
		opmAt = opmAt < -100000 || opmAt > 100000 ? 0 : opmAt;
	}
	int64_t const most = (int64_t) 1 << (15 + DC);
	board.dacAt = board.dacAt < -100000 || board.dacAt > 100000 ? 0 : board.dacAt;
	board.dacRest = board.dacRest < -most || board.dacRest > most ? 0 : board.dacRest;
	board.dacSum = board.dacSum < -32768 || board.dacSum > 32768 ? 0 : board.dacSum;
	board.dacPart &= YM2203_PSG - 1;
	board.lost.starting &= 3, board.lost.next &= 3;
	board.bank &= 7, board.secondBank &= 3, board.thirdBank &= 7, board.fmAsks &= 1, board.dialsHeld &= 1, board.late &= 1;
	banksSet();
}

// Four bits to a dot, a bit of each in a quarter of the ROMs; or in two halves, with two bits' bytes in turns
static bool straighten(struct ArcMemory* m, bool halves) {
	uint8_t* const from = malloc(m->size);
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	size_t const half = m->size / 2, quarter = m->size / 4;
	for (size_t n = 0; n < m->size / 128; n++) {
		uint64_t lines[16];
		for (unsigned y = 0; y < 16; y++) {
			lines[y] = 0;
			for (unsigned x = 0; x < 16; x++) {
				size_t const at = (y >> 3) * 16 + (x >> 3) * 8 + (y & 7);  // in the 32 bytes that have one bit of each dot
				unsigned const bit = 7 - (x & 7);
				for (unsigned plane = 0; plane < 4; plane++) {
					const uint8_t* const p = halves ? from + (plane & 2 ? 0 : half) + n * 64 + at * 2 + (plane & 1) : from + plane * quarter + n * 32 + at;
					// (Of the halves, the first has the upper two bits, and of its bytes the second the upper one.)
					lines[y] |= (uint64_t) (*p >> bit & 1) << (4 * x + plane);
				}
			}
		}
		memcpy(m->data + n * 128, lines, sizeof(lines));
	}
	free(from);
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	const struct ArcMemory* const second = arcMemory("sub");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x20000 || !second || second->size < 0x10000 || !tiles || tiles->size < 128) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	bool const third = m->kind == SAMPLES || m->kind == SOUND || m->kind == SOUND_BANKED;
	const struct ArcMemory* const thirdProgram = third ? arcMemory(m->kind == SAMPLES ? "samples" : "audiocpu") : NULL;
	const struct ArcMemory* const guard = m->kind == GUARD ? arcMemory("mcu") : NULL;
	const struct ArcMemory* const proms = m->colors == ON_PROM ? arcMemory("proms") : NULL;
	if ((third && (!thirdProgram || thirdProgram->size < 0x10000)) || (m->kind == GUARD && (!guard || guard->size < 0x800))
			|| (m->colors == ON_PROM && (!proms || proms->size < 2 * COLORS))) {
		snprintf(problem, size, "This set lacks a ROM that arqCADE needs");
		return false;
	}
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "IN0", "IN1", "IN2", "COIN1", "COIN2", "AN1", "AN2" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	if (!straighten(tiles, m->kind == PLAIN)) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.rom = (struct X1001Rom) { .tiles = (const uint64_t*) (const void*) tiles->data, .count = (uint32_t) (tiles->size / 128), .bank = 0x800, .top = TOP,
		.bottom = TOP + HEIGHT, .width = WIDTH, .down = 0x0E, .downTurned = -0x12, .backDown = -1, .backDownTurned = 1 };
	hw.program = program->data, hw.secondProgram = second->data, hw.proms = proms ? proms->data : NULL;
	hw.thirdProgram = third ? thirdProgram->data : NULL, hw.thirdSize = third ? (uint32_t) thirdProgram->size : 0;

	memset(&firstBus, 0, sizeof(firstBus));
	firstBus.readOther = firstRead, firstBus.writeOther = firstWrite, firstBus.acknowledge = firstAcknowledge;
	arcZ80Map(&firstBus, 0x0000, 0x7FFF, program->data, NULL);
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.acknowledge = secondAcknowledge;
	arcZ80Map(&secondBus, 0x0000, 0x7FFF, second->data, NULL);
	arcZ80Map(&secondBus, 0xD000, 0xDFFF, board.secondRam, board.secondRam);
	arcZ80Map(&secondBus, 0xE000, 0xEFFF, board.shared, board.shared);
	if (m->colors != ON_PROM) {
		arcZ80Map(m->colors == ON_FIRST ? &firstBus : &secondBus, m->colorsAt, (uint16_t) (m->colorsAt + m->colorsSize - 1), board.color, board.color);
	}
	memset(&thirdBus, 0, sizeof(thirdBus));
	thirdBus.readOther = thirdRead, thirdBus.writeOther = thirdWrite, thirdBus.in = thirdIn, thirdBus.out = thirdOut;
	thirdBus.event = thirdEvent, thirdBus.acknowledge = thirdAcknowledge;
	if (third) {
		arcZ80Map(&thirdBus, 0x0000, m->kind == SAMPLES ? 0xFFFF : 0x7FFF, thirdProgram->data, NULL);
		if (m->kind != SAMPLES) {
			uint16_t const at = m->kind == SOUND ? 0xC000 : 0xE000;
			arcZ80Map(&thirdBus, at, at + RAM - 1, board.thirdRam, board.thirdRam);
		}
	}
	guardBus = (struct Upi41Bus) { guard ? guard->data : NULL, guardIn, guardOut, guardTest };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / m->frame;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.sprites.lines, sizeof(board.sprites.lines), 0xF000 };
	arcWatched[2] = (struct ArcWork) { codes, sizeof(codes), 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.color, 0x400, 0xF800 };
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&dac);
	if (m->kind == COPY) {
		arcStatePart(&opm, sizeof(opm), NULL);
		arcStatePart(&opmAt, sizeof(opmAt), NULL);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	x1001Power(&board.sprites);
	board.bank = 2;
	banksSet();
	arcZ80Power(&board.first);
	arcZ80Power(&board.second);
	arcZ80Power(&board.third);
	ym2203Power(&board.opn);
	arcStreamSet(&fm, (double) FM_HERTZ / (m->kind == COPY ? 64 : YM2203_FM), SOUND_RATE, m->fmGain);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, m->psgGain);
	arcStreamSet(&dac, SOUND_RATE, SOUND_RATE, 0.5);
	board.dac = 128;
	if (m->kind == COPY) {
		opmAt = 0;
		p0OpmPower(&opm);
		p0OpmReset(&opm);
	} else if (m->kind == GUARD) {
		upi41Power(&board.guard, &guardBus);
	} else if (m->kind == GUARD_LOST) {
		lostReset();
	}
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t picture[X1001_HEIGHT][X1001_WIDTH];
	uint32_t shown[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		if (hw.machine->kind == COPY) {
			unsigned const c = (unsigned) board.color[2 * i] << 8 | board.color[2 * i + 1];
			shown[i] = (c >> 4 & 15) * 0x11 << 16 | (c >> 12) * 0x11 << 8 | (c >> 8 & 15) * 0x11;
			continue;
		}
		unsigned const c = hw.proms ? (unsigned) hw.proms[i] << 8 | hw.proms[i + COLORS] : board.color[2 * i] | (unsigned) board.color[2 * i + 1] << 8;
		shown[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c);
	}
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			picture[y][x] = BACK_COLOR;
		}
	}
	x1001Draw(&board.sprites, &hw.rom, picture);
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = shown[picture[y][x] & (COLORS - 1)];
		}
	}
}

static void frame(void) {
	const struct Machine* const m = hw.machine;
	uint32_t const length = m->frame;
	clocksSet();
	if (!board.late) {
		x1001Blank(&board.sprites, &hw.rom);
		if (m->kind == GUARD_LOST) {
			lostCoins();
		}
		board.first.irq = 1;
		board.second.irq |= !board.second.held;
	}
	board.late = 0;
	arcZ80Run(&board.first, &firstBus, arcCycles(&board.firstClock, length));
	secondTo(length);
	thirdTo(length);
	if (m->kind == GUARD) {
		guardTo(length);
		board.guard.clock -= arcClockFrame(&board.guardClock, length);
	}
	show();
	for (unsigned i = 0; arcMameLike && i < 0x1000; i++) {
		codes[i] = (uint8_t) board.sprites.codes[i], codes[0x1000 + i] = (uint8_t) (board.sprites.codes[i] >> 8);
	}

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n;
	if (m->kind == COPY) {
		opmTo(length);
		n = fm.count - 1;
	} else {
		opnTo(length);
		n = psg.count - 1;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	if (m->kind != COPY) {
		arcStreamMix(&psg, sums, n);
	}
	if (m->kind == SAMPLES || m->kind == SOUND_BANKED) {
		dacTo(board.opn.ssg.at);  // (to as many samples as the PSG's)
		arcStreamMix(&dac, sums, n);
	}
	int64_t const passed = arcClockFrame(&board.fmClock, length);
	if (m->kind == COPY) {
		opmAt -= passed;
	} else {
		ym2203Frame(&board.opn, passed);
	}
	board.dacAt -= m->kind == SAMPLES || m->kind == SOUND_BANKED ? passed : 0;
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.first, arcClockFrame(&board.firstClock, length));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, length));
	if (hw.thirdProgram) {
		arcZ80Frame(&board.third, arcClockFrame(&board.thirdClock, length));
	}
}

static void mode(void) {
}

const struct ArcBoard p0Board = { "Taito P0 boards", load, unload, power, frame, mode };
