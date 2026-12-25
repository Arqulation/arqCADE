/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Z80's waiting loops, skipped and not: random programs that wait, run in long runs, where src/cpuz80.c skips what it can, and an instruction at a time,
// where it never does. Registers, clock, memory, and what the board was asked and when have to be the same.

#include "board.h"

#include <stdio.h>
#include <string.h>

enum { PROGRAMS = 6000, RUN = 60000, RUNS = 4 };

static uint32_t rolled;
static unsigned roll(unsigned below) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % below;
}

static uint8_t memory[65536], start[65536];
static struct ArcZ80 z80;
static struct ArcZ80Bus bus;
static uint64_t asked;           // a sum of everything that the board was asked, and when
static uint32_t noise;
static unsigned every;

static void note(uint64_t what) {
	asked = (asked ^ what ^ (uint64_t) arcZ80Now() << 24) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
}
static unsigned next(void) {
	noise = noise * 1664525 + 1013904223;
	return noise >> 12;
}
static uint8_t readOther(uint16_t address) {
	note(1u << 20 | address);
	z80.irq = next() % 9 == 0 ? !z80.irq : z80.irq;
	return (uint8_t) (next() % 5 ? 0 : next());
}
static void writeOther(uint16_t address, uint8_t data) {
	note(2u << 20 | address | (uint32_t) data << 24);
	if (next() % 16 == 0) {
		arcZ80Wait(next() % 40);
	}
}
static uint8_t in(uint16_t port) {
	note(3u << 20 | port);
	return (uint8_t) next();
}
static void out(uint16_t port, uint8_t data) {
	note(4u << 20 | port | (uint32_t) data << 24);
	z80.nmi = next() % 20 == 0;
}
static void acknowledge(void) {
	note(5u << 20);
	z80.irq = 0;
}
static void event(int64_t now) {
	note(6u << 20);
	memory[0x4000 + next() % 4] = (uint8_t) (next() % 3 ? next() : 0);
	z80.irq = next() % 3 == 0;
	z80.nmi = next() % 7 == 0;
	z80.event = now + 1 + next() % every;
}

// A program out of random instructions and of loops that wait, in ways that programs do
static void program(void) {
	for (unsigned i = 0; i < 65536; i++) {
		start[i] = (uint8_t) roll(256);
	}
	unsigned at = 0;
	while (at < 0x3F00) {
		uint8_t const low = (uint8_t) roll(4);
		static const uint8_t loops[][12] = {
			{ 5, 0x3A, 0, 0x40, 0xB7, 0x28, 0xFA }, { 5, 0x3A, 0, 0x40, 0xB7, 0x20, 0xFA },            // LD A,(4000) OR A JR Z or NZ
			{ 1, 0x76 }, { 2, 0xFB, 0x76 }, { 2, 0x18, 0xFE },                                        // HALT, EI HALT, JR $
			{ 8, 0xED, 0x5F, 0xE6, 0x10, 0x3E, 0, 0x28, 0xF8 },                                       // LD A,R AND 10 LD A,0 JR Z
			{ 6, 0x21, 0, 0x40, 0xBE, 0x28, 0xFA }, { 7, 0xDD, 0x21, 0, 0x40, 0x00, 0x18, 0xF9 },     // LD HL,4000 CP (HL) JR Z; LD IX,4000 NOP JR
			{ 6, 0xDB, 0x10, 0xE6, 1, 0x28, 0xFA }, { 6, 0x3A, 0, 0x80, 0xB7, 0x28, 0xFA },           // IN A,(10) AND 1 JR Z; and from what the board answers
			{ 2, 0x10, 0xFE }, { 6, 0x3C, 0x3A, 0, 0x40, 0x18, 0xFA }, { 3, 0xFB, 0x18, 0xFD },       // DJNZ $, one that counts, EI JR
		};
		if (roll(4) == 0) {
			const uint8_t* const loop = loops[roll(sizeof(loops) / sizeof(loops[0]))];
			for (unsigned i = 1; i <= loop[0]; i++) {
				start[at++] = loop[i] == 0 && i > 1 && loop[i + 1] == 0x40 ? low : loop[i];
			}
		} else {
			for (unsigned i = roll(6); i; i--) {
				start[at++] = (uint8_t) roll(256);
			}
		}
	}
	for (unsigned i = 0; i < 0x40; i++) {
		start[0x38 + i] = i ? start[0x38 + i] : 0xC9;                // (interrupts mostly come back)
		start[0x66] = 0xC9;
	}
	start[0x4000] = start[0x4001] = 0;
}

static void begin(uint32_t seed) {
	memcpy(memory, start, sizeof(memory));
	memset(&bus, 0, sizeof(bus));
	arcZ80Map(&bus, 0x0000, 0x7FFF, memory, NULL);
	arcZ80Map(&bus, 0x4000, 0x7FFF, memory + 0x4000, memory + 0x4000);
	if (seed & 1) {
		for (unsigned page = 0; page < 128; page++) {
			bus.fetch[page] = memory + page * 256;
		}
		bus.longer = seed & 2 ? 1 : 0, bus.longerOf = seed & 2 ? (uint8_t) (1 + (seed >> 2 & 3)) : 0;
	}
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.event = event, bus.acknowledge = acknowledge;
	arcZ80Power(&z80);
	z80.cpu.sp = 0x7F00;
	noise = seed, asked = 0, every = 50 + (seed >> 5) % 4000;
	z80.event = 100;
}

int main(void) {
	unsigned apart = 0;
	double skipped = 0;
	for (unsigned n = 0; n < PROGRAMS && apart < 5; n++) {
		rolled = n * 7919 + 1;
		program();
		uint32_t const seed = roll(1u << 20);
		int64_t ends[RUNS];
		static struct ArcZ80 one;
		static uint8_t left[65536];
		begin(seed);
		int64_t until = 0;
		for (unsigned i = 0; i < RUNS; i++) {
			until += 1 + roll(RUN / RUNS);
			arcZ80Run(&z80, &bus, until);
			ends[i] = until;
		}
		one = z80;
		uint64_t const is = asked;
		memcpy(left, memory, sizeof(left));
		begin(seed);
		for (unsigned i = 0; i < RUNS; i++) {
			while (z80.clock < ends[i]) {
				arcZ80Run(&z80, &bus, z80.clock + 1);
				skipped++;
			}
		}
		if (memcmp(&one, &z80, sizeof(one)) || is != asked || memcmp(left, memory, sizeof(left))) {
			printf("program %u: clock %lld and %lld, PC %04X and %04X, R %02X and %02X, asked %s\n", n, (long long) one.clock, (long long) z80.clock, one.cpu.pc, z80.cpu.pc,
				one.cpu.ir.byte.lo, z80.cpu.ir.byte.lo, is == asked ? "the same" : "otherwise");
			apart++;
		}
	}
	printf("%u programs, %.0f instructions: %s\n", PROGRAMS, skipped, apart ? "FAILED" : "passed");
	return apart != 0;
}
