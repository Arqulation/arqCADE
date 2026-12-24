/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The TMS34010 and TMS34020: a few things by hand, then many instructions at random, whose sums were taken when each had been compared with
// MAME's core

#include "cpu34010.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void equal(long long is, long long should, const char* what, int line) {
	checks++;
	if (is != should) {
		failures++;
		printf("line %d: %s is %llx, not %llx\n", line, what, is, should);
	}
}
#define EQUAL(is, should) equal((long long) (is), (long long) (should), #is, __LINE__)

enum { WORDS = 65536, PROGRAM = 0x80000, SCREEN = 0x20000, PITCH = 0x400 };
enum { SADDR = 30, SPTCH = 29, DADDR = 28, DPTCH = 27, OFFSET = 26, WSTART = 25, WEND = 24, DYDX = 23, COLOR0 = 22, COLOR1 = 21, COUNT = 20 };  // B0 to B10
enum { DPYCTL = 8, DPYSTRT, DPYINT, CONTROL, INTENB = 17, PSIZE = 21, DPYTAP = 27 };
static uint16_t memory[WORDS];
static struct Arc34010 chip;
static struct Arc34010Bus bus;
static struct ArcClock clock;

static uint16_t readOther(uint32_t at) {
	return memory[at >> 4 & (WORDS - 1)];
}
static void writeOther(uint32_t at, uint16_t data) {
	memory[at >> 4 & (WORDS - 1)] = data;
}
static void rowRead(uint32_t at, uint16_t* row) {
	memcpy(row, memory + (at >> 4 & 0xFF00), 512);
}
static void rowWrite(uint32_t at, const uint16_t* row) {
	memcpy(memory + (at >> 4 & 0xFF00), row, 512);
}

static void start(bool is34020) {
	memset(&bus, 0, sizeof(bus)), memset(&chip, 0, sizeof(chip)), memset(memory, 0, sizeof(memory));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.rowRead = rowRead, bus.rowWrite = rowWrite;
	bus.clock = &clock, bus.is34020 = is34020, bus.videoTicks = 8, bus.dots = 2;
	arcClockSet(&clock, 1, 1);
	arc34010Map(&bus, 0, WORDS * 16 - 1, memory, memory);
	arc34010Power(&chip, &bus);
}
static void registerIs(unsigned n, uint16_t data) {
	arc34010HostWrite(&chip, &bus, ARC_34010_CONTROL, 0, 0xFFFF);
	arc34010HostWrite(&chip, &bus, ARC_34010_HIGH, 0xC000, 0xFFFF);
	arc34010HostWrite(&chip, &bus, ARC_34010_LOW, (uint16_t) (n << 4), 0xFFFF);
	arc34010HostWrite(&chip, &bus, ARC_34010_DATA, data, 0xFFFF);
}
static void program(const uint16_t* words, unsigned count) {
	memcpy(memory + PROGRAM / 16, words, count * sizeof(words[0]));
	chip.pc = PROGRAM;
}
#define PROGRAM_IS(...) do { static const uint16_t words[] = { __VA_ARGS__ }; program(words, sizeof(words) / sizeof(words[0])); } while (0)
static void steps(unsigned count) {
	while (count--) {
		arc34010Run(&chip, &bus, chip.clock + 1);
	}
}

static void byHand(void) {
	// A field of five bits over two words, and back with its sign
	start(false);
	PROGRAM_IS(0x0545, 0x8001, 0x0565, 0x8402);  // SETF 5,0,0; MOVE A0,*A1,0; SETF 5,1,0; MOVE *A0,A2,0
	chip.r[0] = 0x15, chip.r[1] = SCREEN + 13;
	steps(2);
	EQUAL(memory[SCREEN / 16], 0xA000);
	EQUAL(memory[SCREEN / 16 + 1], 0x0002);
	chip.r[0] = SCREEN + 13;
	steps(2);
	EQUAL(chip.r[2], 0xFFFFFFF5);

	// Two lines of three dots of 4 bits, cut by a window
	start(false);
	PROGRAM_IS(0x0FE0);  // FILL XY
	registerIs(PSIZE, 4), registerIs(CONTROL, 0x00C0);
	registerIs(20, 0x15);  // (CONVDP for a pitch of 400)
	chip.r[DPTCH] = PITCH, chip.r[OFFSET] = SCREEN, chip.r[DADDR] = 0x00010002, chip.r[DYDX] = 0x00020003, chip.r[COLOR1] = 0x77777777;
	chip.r[WSTART] = 0x00000003, chip.r[WEND] = 0x00010008;
	steps(1);
	EQUAL(memory[(SCREEN + PITCH) / 16], 0x7000);
	EQUAL(memory[(SCREEN + PITCH) / 16 + 1], 0x0007);
	EQUAL(memory[(SCREEN + 2 * PITCH) / 16], 0);

	// Bits to dots of 8 bits in two colors
	start(false);
	PROGRAM_IS(0x0F80);  // PIXBLT B,L
	registerIs(PSIZE, 8);
	memory[SCREEN / 16 + 0x800] = 0x0005;
	chip.r[SADDR] = SCREEN + 0x8000, chip.r[SPTCH] = 16, chip.r[DADDR] = SCREEN, chip.r[DPTCH] = PITCH, chip.r[DYDX] = 0x00010004;
	chip.r[COLOR0] = 0x11111111, chip.r[COLOR1] = 0x22222222;
	steps(1);
	EQUAL(memory[SCREEN / 16], 0x1122);
	EQUAL(memory[SCREEN / 16 + 1], 0x1122);
}

// A picture of 20 lines, 3 to 18 of them seen, whose program counts the display's interrupts
static int drawn, first, row;
static void draw(const struct Arc34010Line* line) {
	first = drawn++ ? first : line->line, row = line->row;
}
static void runTo(int64_t ticks) {
	arc34010Run(&chip, &bus, ticks);
}
static void picture(void) {
	start(false);
	bus.draw = draw, drawn = 0;
	PROGRAM_IS(0x0D60, 0xC0FF);  // EINT; JRUC to itself
	static const uint16_t counts[] = { 0x1025, 0x0586, 0x0120, 0xC000, 0x0940 };  // ADDK 1,A5; MOVE A6,@INTPEND; RETI
	memcpy(memory + PROGRAM / 16 + 16, counts, sizeof(counts));
	arc34010Map(&bus, 0xFFFF0000u, 0xFFFFFFFFu, memory + 0xF000, memory + 0xF000);
	memory[0xFFEA] = (PROGRAM + 0x100) & 0xFFFF, memory[0xFFEB] = (PROGRAM + 0x100) >> 16;
	static const uint16_t sides[8] = { 2, 5, 45, 49, 1, 3, 19, 19 };
	for (unsigned i = 0; i < 8; i++) {
		registerIs(i, sides[i]);
	}
	registerIs(DPYSTRT, 0xFFFC), registerIs(DPYINT, 10), registerIs(DPYTAP, 0), registerIs(DPYCTL, 0xE010), registerIs(INTENB, 0x0400);
	struct Arc34010Screen screen;
	arc34010ScreenSet(&screen, 50 * 8, 100, 10, 90, 20, 3, 19);
	chip.r[15] = SCREEN;
	for (unsigned i = 0; i < 2; i++) {
		int64_t const ticks = arc34010Picture(&chip, &bus, &screen, runTo);
		EQUAL(ticks, 20 * 50 * 8);
		arc34010Frame(&chip, ticks, ticks);
	}
	EQUAL(drawn, 32);
	EQUAL(chip.r[5], 2);
	EQUAL(first, 3);
	EQUAL(screen.left, 10);
	EQUAL(screen.bottom, 18);
	EQUAL(row, 15);
}

// Many at random
static uint64_t state;
static uint32_t any(void) {
	state ^= state << 13, state ^= state >> 7, state ^= state << 17;
	return (uint32_t) (state >> 16);
}
static uint32_t below(uint32_t n) {
	return any() % n;
}
static uint32_t value(void) {
	switch (below(6)) {
		case 0: return below(64);
		case 1: return 0u - below(64);
		case 2: return below(64) << 16 | below(64);
		case 3: return 0x40000 + below(0x4000);
		case 4: return 1u << below(32);
		default: return any();
	}
}
static uint64_t sum;
static void add(const void* data, size_t size) {
	for (const uint8_t* at = data; size--; at++) {
		sum = (sum ^ *at) * 0x100000001B3u;
	}
}
static uint64_t atRandom(bool is34020, unsigned count) {
	start(is34020);
	state = 0x9E3779B97F4A7C15u, sum = 0xCBF29CE484222325u;
	for (unsigned i = 0; i < WORDS; i++) {
		memory[i] = (uint16_t) any();
	}
	while (count--) {
		unsigned op = any() & 0xFFFF;
		if (below(4) == 0) {
			op = 0x0F00 | (below(8) << 5);
		}
		bool const area = (op & 0xFF00) == 0x0F00 || (op & 0xFFE0) == 0x00E0 || (op & 0xFF00) == 0xDF00;
		for (unsigned i = 0; i < 31; i++) {
			chip.r[i] = value();
		}
		unsigned const dot = below(5), pitch = 7 + below(4);
		registerIs(PSIZE, (uint16_t) (1u << dot));
		registerIs(CONTROL, (uint16_t) (below(3) ? below(4) << 6 : below(22) << 10 | below(2) << 5 | below(4) << 8 | below(4) << 6));
		registerIs(DPYCTL, below(16) ? 0 : 0x0800);
		if (area) {  // of a size and at a place that a program could mean
			chip.r[SPTCH] = 1u << pitch, chip.r[DPTCH] = 1u << (7 + below(4)), chip.r[OFFSET] = below(2) ? 0 : SCREEN;
			chip.r[DYDX] = below(20) << 16 | below(40), chip.r[WSTART] = below(10) << 16 | below(20), chip.r[WEND] = (5 + below(30)) << 16 | (10 + below(50));
			chip.r[SADDR] = op & 0x40 || op & 0x80 ? 0x60000 + below(0x4000) : below(30) << 16 | below(60);
			chip.r[DADDR] = op & 0x20 ? below(30) << 16 | below(60) : 0x30000 + (below(0x800) << dot);
		}
		bool const free = is34020 && below(4) == 0;  // (0: a pitch that needn't be a power of two)
		registerIs(19, (uint16_t) (free ? 0 : 31 - pitch)), registerIs(20, (uint16_t) (free || !chip.r[DPTCH] ? 0 : __builtin_clz(chip.r[DPTCH])));
		chip.st = (any() & 0xF0000FFF) | below(2) << 21, chip.busy = 0, chip.pc = PROGRAM + (below(0x100) << 4);
		uint16_t* const at = memory + chip.pc / 16;
		at[0] = (uint16_t) op;
		for (unsigned i = 1; i < 6; i++) {
			at[i] = area ? 0x0300 : (uint16_t) (below(2) ? any() : value());  // (NOPs)
		}
		int64_t const from = chip.clock;
		arc34010Run(&chip, &bus, from + 1);
		int64_t const took = chip.clock - from;
		add(chip.r, sizeof(chip.r)), add(&chip.pc, 4), add(&chip.st, 4), add(&chip.busy, 4), add(&took, 8);
	}
	add(memory, sizeof(memory));
	return sum;
}

int main(void) {
	byHand();
	picture();
	uint64_t const old = atRandom(false, 400000), new = atRandom(true, 400000);
	EQUAL(old, 0x43CCB097F59692AB);
	EQUAL(new, 0x6B35A91D2BF0238E);
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}
