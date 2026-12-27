/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Loops that wait, skipped (src/waits.h) and run: random programs that are full of them, on each processor both ways. Registers, clock, memory, and what the
// board was asked and when have to be the same. The Z80 has a test of its own (z80waittest.c).

#include "board.h"
#include "cpu2105.h"
#include "cpu6502.h"
#include "cpu6809.h"
#include "waits.h"

#include <stdio.h>
#include <string.h>

enum { PROGRAMS = 5000, RUNS = 5, RUN = 60000, RAM = 0x4000, PROGRAM = 0xC000 };

static uint32_t rolled;
static unsigned roll(unsigned below) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % below;
}

static uint8_t memory[65536], start[65536];
static union { struct Arc6809 m6809; struct Arc6502 m6502; } chip;
static struct Arc6809Bus bus6809;
static struct Arc6502Bus bus6502;
static uint64_t asked;
static uint32_t noise;
static unsigned every;

static unsigned next(void) {
	noise = noise * 1664525 + 1013904223;
	return noise >> 12;
}
static void note(uint64_t what) {
	asked = (asked ^ what) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
}
static uint8_t read6809(uint16_t address) {
	note(1u << 20 | address | (uint64_t) chip.m6809.clock << 24);
	if (next() % 7 == 0) {
		chip.m6809.irq = next() % 3 == 0, chip.m6809.firq = next() % 5 == 0;
	}
	return (uint8_t) (next() % 5 ? 0 : next());
}
static void write6809(uint16_t address, uint8_t data) {
	note(2u << 20 | address | (uint64_t) data << 56 | (uint64_t) chip.m6809.clock << 24);
	if (next() % 50 == 0) {
		arc6809Stop();
	}
}
static uint8_t read6502(uint16_t address) {
	note(1u << 20 | address | (uint64_t) chip.m6502.clock << 24);
	chip.m6502.cpu.irq = next() % 7 == 0 ? next() % 3 == 0 : chip.m6502.cpu.irq;
	return (uint8_t) (next() % 5 ? 0 : next());
}
static void write6502(uint16_t address, uint8_t data) {
	note(2u << 20 | address | (uint64_t) data << 56 | (uint64_t) chip.m6502.clock << 24);
	chip.m6502.cpu.nmi |= next() % 40 == 0;
	if (next() % 50 == 0) {
		arc6502Stop();
	}
}
static uint8_t portIn(unsigned port) {
	note(3u << 20 | port | (uint64_t) chip.m6502.clock << 24);
	return (uint8_t) next();
}
static void portOut(unsigned port, uint8_t data) {
	note(4u << 20 | port | (uint64_t) data << 56 | (uint64_t) chip.m6502.clock << 24);
}
static void event6502(int64_t now) {
	note(5u << 20 | (uint64_t) now << 24);
	memory[RAM + next() % 4] = (uint8_t) (next() % 3 ? next() : 0);
	chip.m6502.cpu.irq = next() % 3 == 0;
	chip.m6502.event = now + 1 + next() % every;
}

typedef const uint8_t Loop[12];     // how many bytes, and those; RAM's lower byte is put in where there is 0x40 for its upper one
static Loop loops6809[] = {
	{ 10, 0xC6, 3, 0x5A, 0x26, 0xFD, 0xB6, 0x40, 0, 0x27, 0xF6 },                                          // LDB #3, DECB BNE, LDA 4000 BEQ: a loop in a loop
	{ 10, 0x4C, 0x84, 3, 0x26, 0xFB, 0xF6, 0x40, 0, 0x27, 0xF6 },                                          // INCA, ANDA #3 BNE, LDB 4000 BEQ: every fourth time
	{ 5, 0xB6, 0x40, 0, 0x27, 0xFB }, { 5, 0xB6, 0x40, 0, 0x26, 0xFB }, { 5, 0x7D, 0x40, 0, 0x27, 0xFB },  // LDA or TST 4000, BEQ or BNE
	{ 2, 0x20, 0xFE }, { 1, 0x13 }, { 2, 0x3C, 0xEF }, { 5, 0xB6, 0x80, 0, 0x27, 0xFB },                  // BRA $, SYNC, CWAI, and what the board answers
	{ 6, 0x4C, 0xF6, 0x40, 0, 0x27, 0xFA }, { 4, 0x1C, 0xEF, 0x20, 0xFC }, { 3, 0x12, 0x20, 0xFD },        // one that counts, ANDCC BRA, NOP BRA
};
static Loop loops6502[] = {
	{ 10, 0xA2, 3, 0xCA, 0xD0, 0xFD, 0xAD, 0, 0x40, 0xF0, 0xF6 },                                          // LDX #3, DEX BNE, LDA 4000 BEQ
	{ 11, 0xE8, 0x8A, 0x29, 3, 0xD0, 0xFA, 0xAC, 0, 0x40, 0xF0, 0xF5 },                                    // INX TXA, AND #3 BNE, LDY 4000 BEQ
	{ 5, 0xAD, 0, 0x40, 0xF0, 0xFB }, { 5, 0xAD, 0, 0x40, 0xD0, 0xFB }, { 5, 0x2C, 0, 0x40, 0x10, 0xFB },  // LDA or BIT 4000, BEQ, BNE or BPL
	{ 3, 0x18, 0x90, 0xFE }, { 4, 0x18, 0xEA, 0x90, 0xFC }, { 5, 0xAD, 0, 0x80, 0xF0, 0xFB },             // CLC BCC, NOP, and what the board answers
	{ 6, 0xE8, 0xAD, 0, 0x40, 0xF0, 0xFA }, { 3, 0x58, 0x90, 0xFD }, { 4, 0xA5, 0x10, 0xF0, 0xFC },        // one that counts, CLI BCC, a zero page's
};

static void program(Loop* loops, unsigned count, bool isBig) {
	for (unsigned i = 0; i < 65536; i++) {
		start[i] = (uint8_t) roll(256);
	}
	for (unsigned at = PROGRAM; at < 0xFF00;) {
		uint8_t const low = (uint8_t) roll(4);
		if (roll(4) == 0) {
			const uint8_t* const loop = loops[roll(count)];
			for (unsigned i = 1; i <= loop[0]; i++) {
				bool const isLow = isBig ? i > 1 && loop[i - 1] == 0x40 : i < loop[0] && loop[i + 1] == 0x40;
				start[at++] = isLow ? low : loop[i];
			}
		} else {
			for (unsigned i = roll(6); i; i--) {
				start[at++] = (uint8_t) roll(256);
			}
		}
	}
	for (unsigned at = 0xFFF0; at < 0x10000; at += 2) {
		unsigned const to = PROGRAM + roll(0x3000);
		start[at] = (uint8_t) (isBig ? to >> 8 : to), start[at + 1] = (uint8_t) (isBig ? to : to >> 8);
	}
	memset(start + RAM, 0, 4);
	start[0x10] = 0;
}

static void go(uint32_t seed, bool isBig, bool runs) {
	arcWaitsRun = runs;
	memcpy(memory, start, sizeof(memory));
	memset(&chip, 0, sizeof(chip));
	noise = seed, asked = 0, every = 50 + (seed >> 5) % 4000;
	rolled = seed;
	if (isBig) {
		memset(&bus6809, 0, sizeof(bus6809));
		arc6809Map(&bus6809, 0, 0x7FFF, memory, memory);
		arc6809Map(&bus6809, PROGRAM, 0xFFFF, memory + PROGRAM, NULL);
		bus6809.readOther = read6809, bus6809.writeOther = write6809;
		arc6809Power(&chip.m6809, &bus6809);
	} else {
		memset(&bus6502, 0, sizeof(bus6502));
		arc6502Map(&bus6502, 0, 0x7FFF, memory, memory);
		arc6502Map(&bus6502, PROGRAM, 0xFFFF, memory + PROGRAM, NULL);
		bus6502.readOther = read6502, bus6502.writeOther = write6502, bus6502.event = event6502, bus6502.in = portIn, bus6502.out = portOut;
		bus6502.kind = (enum Arc6502Kind) (seed % 3 ? ARC_6502 : (seed >> 3) % 6);
		arc6502Power(&chip.m6502, &bus6502);
		chip.m6502.event = 100;
	}
	int64_t until = 0;
	for (unsigned i = 0; i < 5 * RUNS; i++) {
		until += 1 + roll(RUN / 5 / RUNS);
		if (isBig) {
			arc6809Run(&chip.m6809, &bus6809, until);
			chip.m6809.irq = roll(3) == 0, chip.m6809.firq = roll(5) == 0;
			if (roll(6) == 0) {
				arc6809Nmi(&chip.m6809);
			}
		} else {
			arc6502Run(&chip.m6502, &bus6502, until);
			chip.m6502.cpu.irq = roll(3) == 0, chip.m6502.cpu.nmi |= roll(9) == 0;
		}
		memory[RAM + roll(4)] = (uint8_t) (roll(3) ? roll(256) : 0);
	}
}

// The ADSP-2105, whose memories are of words
static uint32_t words[0x4000], startWords[0x4000];
static uint16_t data_[0x4000];
static struct Arc2105 dsp;
static struct Arc2105Bus dspBus;

static uint16_t readDsp(uint16_t at) {
	note(1u << 20 | at | (uint64_t) dsp.clock << 24);
	if (next() % 9 == 0) {
		arc2105Irq(&dsp, ARC_2105_IRQ2, next() % 2);
	}
	return (uint16_t) (next() % 5 ? 0 : next());
}
static void writeDsp(uint16_t at, uint16_t data) {
	note(2u << 20 | at | (uint64_t) data << 48 | (uint64_t) dsp.clock << 24);
	if (next() % 30 == 0) {
		arc2105Stop();
	}
}
static void sent(unsigned port, uint16_t data) {
	note(3u << 20 | port | (uint64_t) data << 48 | (uint64_t) dsp.clock << 24);
}
static void timer(bool on) {
	note(4u << 20 | on | (uint64_t) dsp.clock << 24);
}

static void dspProgram(void) {
	for (unsigned at = 0; at < 0x4000;) {
		if (roll(5) == 0 && at < 0x3FF0) {
			unsigned const from = at;
			startWords[at++] = 0x800000 | (roll(6) ? 0x2000 + roll(4) : 0x3000) << 4 | roll(16);  // a register from data memory,
			for (unsigned i = roll(3); i; i--) {
				startWords[at++] = 0x200000 | roll(0x100000);                                    // something calculated,
			}
			startWords[at++] = 0x180000 | from << 4 | roll(16);                                 // and back, if
		} else {
			startWords[at++] = roll(0x1000000);
		}
	}
}

static void goDsp(uint32_t seed, bool runs) {
	arcWaitsRun = runs;
	memcpy(words, startWords, sizeof(words));
	memset(data_, 0, sizeof(data_));
	memset(&dspBus, 0, sizeof(dspBus));
	for (unsigned page = 0; page < ARC_2105_PAGES; page++) {
		size_t const at = (size_t) page << ARC_2105_PAGE;
		dspBus.program[page] = words + at;
		dspBus.read[page] = at < 0x3000 ? data_ + at : NULL, dspBus.write[page] = at < 0x3000 ? data_ + at : NULL;
	}
	dspBus.readOther = readDsp, dspBus.writeOther = writeDsp, dspBus.sent = sent, dspBus.timer = timer;
	noise = seed, asked = 0, rolled = seed;
	arc2105Power(&dsp);
	int64_t until = 0;
	for (unsigned i = 0; i < 5 * RUNS; i++) {
		until += 1 + roll(RUN / 5 / RUNS);
		arc2105Run(&dsp, &dspBus, until);
		data_[0x2000 + roll(4)] = (uint16_t) (roll(3) ? roll(65536) : 0);
		arc2105Irq(&dsp, (enum Arc2105Line) roll(6), roll(2));
	}
}

int main(void) {
	unsigned apart = 0;
	for (unsigned n = 0; n < PROGRAMS && apart < 5; n++) {
		static uint32_t left[0x4000];
		static uint16_t leftData[0x4000];
		rolled = n * 7919 + 5;
		dspProgram();
		uint32_t const seed = roll(1u << 20);
		goDsp(seed, true);
		struct Arc2105 const one = dsp;
		uint64_t const is = asked;
		memcpy(left, words, sizeof(left)), memcpy(leftData, data_, sizeof(leftData));
		goDsp(seed, false);
		if (memcmp(&one, &dsp, sizeof(one)) || is != asked || memcmp(left, words, sizeof(left)) || memcmp(leftData, data_, sizeof(leftData))) {
			printf("ADSP-2105, program %u: parts from the one that was run\n", n);
			apart++;
		}
	}
	for (unsigned big = 0; big < 2; big++) {
		for (unsigned n = 0; n < PROGRAMS && apart < 5; n++) {
			static uint8_t left[65536];
			rolled = n * 7919 + 1;
			program(big ? loops6809 : loops6502, big ? sizeof(loops6809) / sizeof(Loop) : sizeof(loops6502) / sizeof(Loop), big);
			uint32_t const seed = roll(1u << 20);
			go(seed, big, true);
			__typeof__(chip) const one = chip;
			uint64_t const is = asked;
			memcpy(left, memory, sizeof(left));
			go(seed, big, false);
			if (memcmp(&one, &chip, sizeof(one)) || is != asked || memcmp(left, memory, sizeof(left))) {
				printf("%s, program %u (%u): parts from the one that was run\n", big ? "6809" : "6502", n, big ? 0 : (unsigned) bus6502.kind);
				apart++;
			}
		}
	}
	arcWaitsRun = false;
	printf("%u programs on each: %s\n", PROGRAMS, apart ? "FAILED" : "passed");
	return apart != 0;
}
