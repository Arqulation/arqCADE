/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ARM2's loops that wait: random ones, run in one go, where rounds may be skipped, and an instruction at a time, where none can be.

#include "cpuarm2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WORDS = ARC_ARM2_PAGE / 4, AT = 0x100, DATA = 0x800, RUNS = 6 };
static uint32_t memory[2][WORDS];
static struct ArcArm2Bus bus[2];
static struct ArcArm2 cpu[2];
static uint64_t seed;

static uint32_t roll(uint32_t below) {
	seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
	return (uint32_t) (seed >> 33) % below;
}

static uint32_t instruction(void) {
	static const uint8_t tests[] = { 8, 9, 10, 11 }, sums[] = { 0, 1, 2, 4, 12, 13, 14 };
	uint32_t const one = roll(5), two = roll(5), to = roll(5), always = roll(8) ? 14u << 28 : roll(2) << 28;
	switch (roll(10)) {
	case 0: case 1:  // LDR, or LDRB, of one of a few places
		return always | 0x05900000 | (roll(3) == 0) << 22 | 10u << 16 | to << 12 | roll(3) * 4;
	case 2: case 3: case 4:  // one counts
		return (roll(12) ? 14u << 28 : 0) | 0x02000000 | (roll(2) ? 4u : 2u) << 21 | (roll(12) == 0) << 20 | one << 16 | (roll(12) ? one : to) << 12 | roll(16) << 8 | roll(256);
	case 5: case 6: case 7:
		return always | (uint32_t) tests[roll(4)] << 21 | 1 << 20 | one << 16 | two;
	case 8:
		return always | (uint32_t) sums[roll(7)] << 21 | roll(2) << 20 | one << 16 | to << 12 | roll(4) << 7 | two;
	default:
		return roll(4) ? 0xE1A00000 : 0xE5800000 | 10u << 16 | to << 12 | roll(3) * 4;  // nothing, or STR
	}
}

static void ready(void) {
	for (unsigned i = 0; i < 2; i++) {
		memset(&bus[i], 0, sizeof(bus[i]));
		arcArm2Map(&bus[i], 0, sizeof(memory[i]) - 1, memory[i], memory[i]);
		arcArm2Power(&cpu[i]);
		cpu[i].pc = AT;
	}
}

static uint32_t back(uint32_t condition, unsigned from, unsigned to) {
	return condition << 28 | 0x0A000000 | ((to - from - 2) & 0xFFFFFF);
}

static bool program(unsigned n) {
	unsigned const first = AT / 4, length = 1 + roll(5);
	memset(memory, 0, sizeof(memory));
	for (unsigned i = 0; i < length; i++) {
		memory[0][first + i] = instruction();
	}
	memory[0][first + length] = back(roll(15), first + length, first);
	memory[0][first + length + 1] = 0xE2855001;  // ADD R5, R5, #1
	memory[0][first + length + 2] = back(14, first + length + 2, first);
	for (unsigned i = 0; i < 3; i++) {
		memory[0][DATA / 4 + i] = roll(3);
	}
	memcpy(memory[1], memory[0], sizeof(memory[0]));
	ready();
	for (unsigned i = 0; i < 5; i++) {
		cpu[0].r[i] = cpu[1].r[i] = roll(2) ? roll(3) : roll(0x7FFFFFFF) * 2u;
	}
	cpu[0].r[10] = cpu[1].r[10] = DATA;
	int64_t until = 0;
	for (unsigned run = 0; run < RUNS; run++) {
		until += 1 + roll(run & 1 ? 60 : 3000);
		arcArm2Run(&cpu[0], &bus[0], until);
		while (cpu[1].clock < until) {
			arcArm2Run(&cpu[1], &bus[1], cpu[1].clock + 1);
		}
		if (memcmp(&cpu[0], &cpu[1], sizeof(cpu[0])) || memcmp(memory[0], memory[1], sizeof(memory[0]))) {
			printf("program %u isn't the same after run %u:", n, run);
			for (unsigned i = 0; i < length + 1; i++) {
				printf(" %08X", (unsigned) memory[1][first + i]);
			}
			printf("; clocks %lld, %lld\n", (long long) cpu[0].clock, (long long) cpu[1].clock);
			return false;
		}
		unsigned const word = DATA / 4 + roll(3);
		memory[0][word] = memory[1][word] = roll(3);
	}
	return true;
}

// Loops of real programs, for so long that they have to be skipped
static bool known(void) {
	static const uint32_t loops[][4] = { { 0xE2822008, 0xE59A1000, 0xE1310000, 0x0AFFFFFB }, { 0xE59A1000, 0xE1500001, 0xE2822001, 0x0AFFFFFB },
		{ 0xE2844008, 0xE5DA9000, 0xE3590000, 0x0AFFFFFB } };
	static const struct { unsigned is, by, cycles; } counts[] = { { 2, 8, 8 }, { 2, 1, 8 }, { 4, 8, 8 } };
	for (unsigned i = 0; i < 3; i++) {
		memset(memory, 0, sizeof(memory));
		memcpy(&memory[0][AT / 4], loops[i], sizeof(loops[i]));
		ready();
		cpu[0].r[10] = DATA;
		int64_t const before = cpu[0].clock, until = INT64_C(4000000000000);
		arcArm2Run(&cpu[0], &bus[0], until);
		uint32_t const rounds = (uint32_t) ((cpu[0].clock - before) / counts[i].cycles);
		if (cpu[0].clock < until || cpu[0].r[counts[i].is] - rounds * counts[i].by > counts[i].by) {
			printf("known loop %u: %u after %lld cycles\n", i, (unsigned) cpu[0].r[counts[i].is], (long long) cpu[0].clock);
			return false;
		}
	}
	return true;
}

int main(int count, char** words) {
	unsigned const programs = count > 1 ? (unsigned) atoi(words[1]) : 20000;
	seed = (count > 2 ? strtoull(words[2], NULL, 0) : 1) * UINT64_C(0x9E3779B97F4A7C15) | 1;
	if (!known()) {
		return 1;
	}
	for (unsigned n = 0; n < programs; n++) {
		if (!program(n)) {
			return 1;
		}
	}
	printf("%u programs: passed\n", programs);
	return 0;
}
