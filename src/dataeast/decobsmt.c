/* Copyright (c) R. Belmont, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/decobsmt.cpp and sound/bsmt2000.cpp (BSD-3-Clause). */

#include "decobsmt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../board.h"
#include "../cpu6809.h"
#include "../tms32010.h"

enum {
	CRYSTAL = 24000000, HERTZ = CRYSTAL / 12, CHIP_HERTZ = CRYSTAL / TMS32010_CLOCKS,
	BEATS = 489,                 // the 6809's timer: so many a second, as measured on a table's board
	SAMPLE = 128,                // of the chip's cycles
	SLICE = 8,                   // of the 6809's: how long the two run by turns, as each waits for the other
	RAM = 0x2000, OWN_WORDS = 0x1000,
	RUNS = 0x80,                 // in the byte at 2000: the chip isn't in reset
	READY = 0x80,                // in the one at 2006
};

static struct {
	struct Arc6809 cpu;
	struct Tms32010 chip;
	struct ArcClock clock, chipClock;
	int64_t beatAt;              // when the timer's next interrupt is, in the 6809's cycles,
	uint32_t beatRest;           // and what is left over of one
	uint16_t select, data;       // the register that the 6809 writes to, and the word
	uint16_t address, bank;      // of the ROM
	int16_t left, right;         // the converters' levels
	int64_t heard;               // up to where the sound is made, in the chip's cycles
	int64_t sums[2];             // of the sample that isn't whole yet
	uint32_t whole;              // how many cycles of it have been
	uint8_t waits;               // the word hasn't been fetched
	uint8_t latch, control, comms;
	uint8_t ram[RAM];
} side;
static struct {
	const uint8_t *program, *samples;
	uint32_t samplesSize;
	uint16_t* own;               // the chip's program
	uint64_t base;
} hw;
static struct Arc6809Bus bus;
static struct ArcStream stream;

// --- The chip ---

static void hear(void) {
	while (side.heard < side.chip.clock) {
		int64_t const left = side.chip.clock - side.heard, room = SAMPLE - side.whole, some = left < room ? left : room;
		side.sums[0] += some * side.left, side.sums[1] += some * side.right;
		side.heard += some, side.whole += (uint32_t) some;
		if (side.whole == SAMPLE) {
			arcStreamAdd(&stream, (int32_t) (side.sums[0] / SAMPLE), (int32_t) (side.sums[1] / SAMPLE));
			side.sums[0] = side.sums[1] = 0, side.whole = 0;
		}
	}
}

static uint16_t chipIn(unsigned port) {
	switch (port) {
	case 0: return side.select;
	case 1:
		side.waits = 0, side.cpu.irq = 1;
		return side.data;
	case 2: {
		uint32_t const at = (uint32_t) side.bank << 16 | side.address;
		return at < hw.samplesSize ? (uint16_t) (hw.samples[at] << 8) : 0;
	}
	default: return 0;
	}
}

static void chipOut(unsigned port, uint16_t data) {
	switch (port) {
	case 0: side.address = data; break;
	case 1: side.bank = data; break;
	case 3: hear(), side.left = (int16_t) data; break;
	case 7: hear(), side.right = (int16_t) data; break;
	default: break;
	}
}

static bool chipBio(void) {
	return side.waits;
}

static struct Tms32010Bus chipBus = { .mask = OWN_WORDS - 1, .words = 256, .in = chipIn, .out = chipOut, .bio = chipBio };

static int64_t chipDue;           // up to where the chip has been put off

static void chipTo(int64_t until) {
	tms32010Run(&side.chip, &chipBus, until);
}

// --- The 6809 ---

static uint8_t readOther(uint16_t a) {
	switch (a) {
	case 0x2002: case 0x2003: return side.comms;
	case 0x2006: case 0x2007: return side.waits ? 0 : READY;
	default: return hw.program[a];
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a == 0x2000 || a == 0x2001) {
		if (side.control & ~data & RUNS) {
			chipTo(chipDue);
			tms32010Reset(&side.chip);
		}
		side.control = data;
	} else if (a == 0x6000) {
		side.latch = data;
	} else if (a >= 0xA000 && a < 0xA100) {
		chipTo(chipDue);
		side.select = (a & 0xFF) ^ 0xFF, side.data = (uint16_t) (side.latch << 8 | data);
		side.waits = 1, side.cpu.irq = 0;
	}
}

static void beat(void) {
	if (!side.cpu.held) {
		side.cpu.firq = 1;       // (until it is taken)
	}
	side.beatRest += HERTZ % BEATS;
	side.beatAt += HERTZ / BEATS + side.beatRest / BEATS;
	side.beatRest %= BEATS;
}

static void cpuTo(int64_t until) {
	while (side.cpu.clock < until) {
		if (side.cpu.clock >= side.beatAt) {
			beat();
		}
		if (side.cpu.firq) {
			bool const takes = !(side.cpu.cpu.cc & M6809_F);
			arc6809Run(&side.cpu, &bus, side.cpu.clock + 1);
			side.cpu.firq = !takes;
		} else {
			arc6809Run(&side.cpu, &bus, side.beatAt < until ? side.beatAt : until);
		}
	}
}

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&side.clock, ticks), chipUntil = arcCycles(&side.chipClock, ticks);
	chipBus.program = hw.own, chipDue = side.chip.clock;
	for (int64_t left = until - side.cpu.clock; left > 0; left = until - side.cpu.clock) {
		cpuTo(side.cpu.clock + (left < SLICE ? left : SLICE));
		int64_t const behind = chipUntil - (until - side.cpu.clock) * (CHIP_HERTZ / HERTZ);
		chipDue = behind < chipUntil ? behind : chipUntil;
		if (side.waits || !side.cpu.irq) {  // else the 6809 can't tell when the chip does what: it is put off to the next write, or to the end
			chipTo(chipDue);
		}
	}
	chipTo(chipUntil);
}

// --- For the game's board ---

static void clocksSet(void) {
	side.clock.hertz = HERTZ, side.chipClock.hertz = CHIP_HERTZ;
	side.clock.base = side.chipClock.base = hw.base;
}

static void stateLoaded(void) {
	enum { LONGEST = HERTZ / BEATS + 1 };
	arc6809Loaded(&side.cpu);
	tms32010Loaded(&side.chip);
	clocksSet();
	side.clock.rest %= hw.base, side.chipClock.rest %= hw.base;
	side.beatAt = side.beatAt < 0 || side.beatAt > LONGEST ? 0 : side.beatAt, side.beatRest %= BEATS;
	side.heard = side.heard > side.chip.clock || side.heard < side.chip.clock - SAMPLE ? side.chip.clock : side.heard;
	side.whole %= SAMPLE, side.waits &= 1;
	arcStreamLoaded(&stream);
}

bool decoBsmtLoad(uint64_t base, char* problem, size_t size) {
	enum { OWN_CRC = 0xC2A265AF, PROGRAM_BYTES = 0x10000 };
	const struct ArcMemory *const program = arcMemory("decobsmt:soundcpu"), *const samples = arcMemory("decobsmt:bsmt");
	decoBsmtUnload();
	uint8_t* const own = arcChipFile("bsmt2000", OWN_CRC, 2 * OWN_WORDS);
	hw.own = own ? malloc(OWN_WORDS * sizeof(*hw.own)) : NULL;
	if (!hw.own || !program || program->size < PROGRAM_BYTES || !samples) {
		free(own);
		decoBsmtUnload();
		snprintf(problem, size, "the BSMT2000 needs its own ROM: bsmt2000.zip, with bsmt2000.bin, beside the set or in the system folder");
		return false;
	}
	for (unsigned i = 0; i < OWN_WORDS; i++) {
		hw.own[i] = (uint16_t) (own[2 * i] << 8 | own[2 * i + 1]);
	}
	free(own);
	hw.program = program->data, hw.samples = samples->data, hw.samplesSize = (uint32_t) samples->size, hw.base = base;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0, RAM - 1, side.ram, side.ram);
	arc6809Map(&bus, 0x2100, 0xFFFF, hw.program + 0x2100, NULL);
	arcOutput.soundRate = (double) CHIP_HERTZ / SAMPLE;
	arcStreamSet(&stream, 1, 1, 1);
	arcStreamPart(&stream);
	arcStatePart(&side, sizeof(side), stateLoaded);
	return true;
}

void decoBsmtUnload(void) {
	free(hw.own);
	memset(&hw, 0, sizeof(hw));
}

void decoBsmtPower(void) {
	memset(&side, 0, sizeof(side));
	clocksSet();
	arc6809Power(&side.cpu, &bus);
	tms32010Power(&side.chip);
	side.beatAt = HERTZ / BEATS, side.beatRest = HERTZ % BEATS;
	arcStreamSet(&stream, 1, 1, 1);
}

void decoBsmtLatch(uint64_t ticks, uint8_t data) {
	runTo(ticks);
	side.comms = (uint8_t) ((data & 0xF6) | (data & 1) << 3 | (data >> 3 & 1));  // (two of its lines are crossed on this board)
}

void decoBsmtHold(uint64_t ticks, bool held) {
	if (side.cpu.held != held) {
		runTo(ticks);
		if (!held) {
			arc6809Reset(&side.cpu, &bus);
		}
		side.cpu.held = held;
	}
}

unsigned decoBsmtFrame(uint64_t ticks, int32_t* sums) {
	runTo(ticks);
	hear();
	unsigned const n = stream.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&stream, sums, n);
	int64_t const cycles = arcClockFrame(&side.clock, ticks), chipCycles = arcClockFrame(&side.chipClock, ticks);
	side.cpu.clock -= cycles, side.beatAt -= cycles;
	side.chip.clock -= chipCycles, side.heard -= chipCycles;
	return n;
}
