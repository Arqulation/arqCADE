/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The SH-3's recompiler against the exact processor: random programs have to leave the same registers, clocks, cache, memory and questions to the board.
// sh3jittest [PROGRAMS [FIRST]]

#include "board.h"
#include "cpush3.h"
#include "sh3jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RAM = 0x20000, ROM = 0x10000, CODE_END = 0x3000, BASE = 0x0C000000, RUNS = 40, LENGTH = 40000 };

static uint32_t rom[ROM / 4], ram[RAM / 4], start[RAM / 4], left[RAM / 4];
static struct ArcSh3 chip, one, first;
static struct ArcSh3Bus bus;
static uint32_t rolled, noise;
static uint64_t asked, questions, all;

static uint32_t roll(uint32_t below) {
	rolled = rolled * 1664525 + 1013904223;
	return (uint32_t) ((uint64_t) (rolled ^ rolled >> 15) * below >> 32);
}
static uint32_t next(void) {                 // what the board does by itself: the same in both runs, as long as they ask the same
	noise = noise * 22695477 + 1;
	return noise >> 8;
}
static void note(uint64_t what) {
	asked = (asked ^ what ^ (uint64_t) arcSh3Now() << 20 ^ (uint64_t) arcSh3Pc() << 32) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
	questions++;
}

static uint32_t readBus(uint32_t address, int size) {
	note(address | (uint64_t) size << 60);
	return next();
}
static void writeBus(uint32_t address, uint32_t data, int size) {
	note(address ^ (uint64_t) data << 13 ^ (uint64_t) size << 59);
	if (next() % 8 == 0) {
		arcSh3Stop();
	}
}
static uint8_t pins(unsigned port) {
	note(port | UINT64_C(1) << 58);
	return (uint8_t) next();
}
static void latch(unsigned port, uint8_t data) {
	note(port | (uint64_t) data << 8 | UINT64_C(1) << 57);
}

static void half(uint32_t* memory, unsigned at, uint16_t op) {
	unsigned const shift = at & 2 ? 0 : 16;
	memory[at / 4] = (memory[at / 4] & ~(0xFFFFu << shift)) | (uint32_t) op << shift;
}
static void put(unsigned at, uint16_t op) {
	half(start, at, op);
}

// Anything that isn't a jump. R0 to R7 are numbers, R8 to R14 mostly stay addresses, R15 is the stack
static uint16_t plain(void) {
	static const uint16_t on2[] = { 0x2007, 0x2008, 0x2009, 0x200A, 0x200B, 0x200C, 0x200D, 0x200E, 0x200F, 0x3000, 0x3002, 0x3003, 0x3004, 0x3004, 0x3005, 0x3006, 0x3007, 0x3008,
		0x300A, 0x300B, 0x300C, 0x300D, 0x300E, 0x300F, 0x6003, 0x6007, 0x6008, 0x6009, 0x600A, 0x600B, 0x600C, 0x600D, 0x600E, 0x600F, 0x0007, 0x400C, 0x400D };
	static const uint16_t on1[] = { 0x0029, 0x000A, 0x001A, 0x002A, 0x0002, 0x0012, 0x0032, 0x0042, 0x0082, 0x00F2, 0x4000, 0x4010, 0x4020, 0x4001, 0x4011, 0x4021, 0x4004, 0x4024, 0x4005,
		0x4015, 0x4025, 0x4008, 0x4018, 0x4028, 0x4009, 0x4019, 0x4029, 0x400A, 0x401A, 0x403E, 0x400E, 0x404E, 0x409E, 0x40CE };
	static const uint16_t on0[] = { 0x0008, 0x0018, 0x0028, 0x0048, 0x0058, 0x0019, 0x0009, 0x0009 };
	static const uint16_t numbers[] = { 0x8800, 0xC800, 0xC900, 0xCA00, 0xCB00 };
	static const uint16_t downs[] = { 0x4002, 0x4012, 0x4022, 0x4003, 0x4013, 0x4033, 0x4043, 0x4083, 0x40D3 };
	static const uint16_t ups[] = { 0x4006, 0x4016, 0x4037, 0x4047, 0x4087, 0x40B7 };
	static const uint16_t byGbr[] = { 0xC000, 0xC100, 0xC200, 0xC400, 0xC500, 0xC600, 0xCC00, 0xCD00, 0xCE00, 0xCF00 };
	unsigned const n = roll(8), m = roll(8), base = 8 + roll(7), size = roll(3), kind = roll(100);
#define SOME(list) list[roll(sizeof(list) / sizeof(*list))]
	if (kind < 34) {
		return (uint16_t) (SOME(on2) | n << 8 | m << 4);
	} else if (kind < 46) {
		return (uint16_t) (SOME(on1) | n << 8);
	} else if (kind < 49) {
		return SOME(on0);
	} else if (kind < 54) {
		return (uint16_t) (SOME(numbers) | roll(256));
	} else if (kind < 59) {
		return (uint16_t) ((roll(2) ? 0x7000 : 0xE000) | n << 8 | roll(256));
	} else if (kind < 64) {
		return (uint16_t) (0x6000 | size | n << 8 | base << 4);
	} else if (kind < 69) {
		return (uint16_t) (0x2000 | size | base << 8 | m << 4);
	} else if (kind < 73) {
		return (uint16_t) (0x6004 | size | n << 8 | base << 4);   // on, and down again: they stay near
	} else if (kind < 77) {
		return (uint16_t) (0x2004 | size | base << 8 | m << 4);
	} else if (kind < 81) {
		return (uint16_t) ((roll(2) ? 0x5000 | n << 8 | base << 4 : 0x1000 | base << 8 | m << 4) | roll(16));
	} else if (kind < 85) {
		return (uint16_t) (0x8000 | roll(2) << 8 | roll(2) << 10 | base << 4 | roll(16));
	} else if (kind < 88) {
		return (uint16_t) (SOME(byGbr) | roll(256));
	} else if (kind < 91) {
		return (uint16_t) (SOME(downs) | 15 << 8);
	} else if (kind < 94) {
		return (uint16_t) (SOME(ups) | 15 << 8);
	} else if (kind < 96) {
		return (uint16_t) ((roll(2) ? 0x9000 | n << 8 : 0xD000 | n << 8) | roll(64));
	} else if (kind < 97) {
		return (uint16_t) (0xC700 | roll(64));
	} else if (kind < 98) {
		return (uint16_t) (0x0083 | base << 8);
	} else if (kind < 99) {
		return (uint16_t) (roll(2) ? 0x401B | base << 8 : (roll(2) ? 0x000F : 0x400F) | base << 8 | (8 + roll(7)) << 4);
	}
	return (uint16_t) (roll(3) ? 0x0024 | base << 8 | m << 4 : roll(65536));
#undef SOME
}

static void program(void) {
	for (unsigned i = 0; i < RAM / 4; i++) {
		start[i] = roll(1u << 16) << 16 | roll(1u << 16);
	}
	unsigned at = 0x40, loop = 0x40, function = 0x40;
	for (; at < CODE_END - 0x40; ) {
		unsigned const kind = roll(40);
		if (kind < 3) {                      // forward, by one of the four
			static const uint16_t by[4] = { 0x8900, 0x8B00, 0x8D00, 0x8F00 };
			put(at, (uint16_t) (by[roll(4)] | roll(14))), at += 2;
		} else if (kind == 3) {
			put(at, (uint16_t) (0xA000 | roll(12))), put(at + 2, plain()), at += 4;
		} else if (kind == 4 && at > function + 0x20) {  // a call back to something that returns
			put(at, (uint16_t) (0xB000 | ((((int) function - (int) at - 4) / 2) & 0xFFF))), put(at + 2, plain()), at += 4;
		} else if (kind == 5) {              // something that returns, passed by
			unsigned const length = 1 + roll(9);
			put(at, (uint16_t) (0xA000 | (length + 1))), put(at + 2, plain()), at += 4;
			function = at;
			for (unsigned i = 0; i < length; i++, at += 2) {
				put(at, plain());
			}
			put(at - 2, 0x000B), put(at, plain()), at += 2;
		} else if (kind == 6 && at - loop < 200) {  // round again, a few times
			unsigned const n = roll(8);
			put(at, (uint16_t) (0xE000 | n << 8 | (2 + roll(30)))), at += 2;
			loop = at;
		} else if (kind < 9 && at > loop + 2 && at - loop < 200) {
			static const uint16_t by[2] = { 0x8B00, 0x8F00 };
			put(at, (uint16_t) (0x4010 | roll(8) << 8)), at += 2;
			put(at, (uint16_t) (by[roll(2)] | ((((int) loop - (int) at - 4) / 2) & 0xFF))), at += 2;
			put(at, plain()), at += 2;
			loop = at;
		} else {
			put(at, plain()), at += 2;
		}
	}
	while (at < CODE_END) {                  // and from the start
		put(at, (uint16_t) (0xAF00 | roll(256))), put(at + 2, 0x0009), at += 4;
	}
}

static void setUp(uint32_t seed) {
	memset(&first, 0, sizeof(first));
	bus = (struct ArcSh3Bus) { rom, ROM, ram, RAM, readBus, writeBus, pins, latch, false };
	arcSh3Power(&first, &bus);
	first.pc = (seed & 7 ? BASE : 0x8C000000) + 0x40;
	first.sr = 0x40000000 | (roll(3) ? 0 : 0xF0);
	first.low[0x1EC + 3] = seed & 24 ? 1 : 0;    // the cache
	for (unsigned i = 0; i < 8; i++) {
		first.r[i] = roll(3) ? roll(200) - 100 : roll(1u << 16) << 16 | roll(1u << 16);
		first.bank[i] = roll(1u << 16);
	}
	for (unsigned i = 8; i < 15; i++) {
		unsigned const kind = roll(22);
		first.r[i] = kind < 14 ? BASE + 0x4000 + roll(0x18000) / 4 * 4 : kind == 14 ? BASE + 0x40 + roll(CODE_END) / 4 * 4 : kind == 15 ? 0x8C004000 + roll(0x10000) / 4 * 4
			: kind == 16 ? 0xAC004000 + roll(0x10000) / 4 * 4 : kind == 17 ? roll(ROM) / 4 * 4 : kind == 18 ? 0x18000000 + roll(64) * 4
			: kind == 19 ? 0xA4000120 : 0xF0000000 + roll(0x1000) * 4;  // (the cache's own lines: by number, or by the address that is stored)
	}
	if (seed & 32) {                         // lines that are there from before
		for (unsigned i = 0; i < ARC_SH3_SETS * ARC_SH3_WAYS; i++) {
			uint32_t const line = ((BASE + 0x4000 + roll(0x18) * 0x1000) >> 4 | i / ARC_SH3_WAYS) << 2 | roll(4);
			first.cache[i / ARC_SH3_WAYS][i % ARC_SH3_WAYS] = line & 1 ? line : 0;  // (one that isn't valid is 0 altogether)
		}
	}
	first.r[15] = BASE + 0x1C000, first.gbr = BASE + 0x8000, first.pr = BASE + 0x40;
}

static unsigned runs = RUNS;  // to find where a program goes apart: how many, and the last one's clocks (0: as they come)
static int64_t lastRun;

static void go(uint32_t seed, bool compiled) {
	sh3JitOn = compiled;
	memcpy(ram, start, sizeof(ram));
	chip = first;
	arcSh3Loaded(&chip, &bus);
	noise = seed, asked = questions = 0, rolled = seed;
	int64_t until = 0;
	for (unsigned i = 0; i < runs; i++) {
		int64_t const next = 1 + roll(roll(3) ? 60 : 4 * LENGTH / RUNS);
		if (i + 1 == runs && lastRun) {
			arcSh3Run(&chip, &bus, until + lastRun);
			return;
		}
		until += next;
		arcSh3Run(&chip, &bus, until);
		if (roll(9) == 0) {
			arcSh3Pin(&chip, roll(6), roll(2));
		}
		if (roll(12) == 0) {
			arcSh3Frame(&chip, chip.clock);
			until = 0;
		}
	}
}

static bool apartNow(uint32_t seed) {
	go(seed, false);
	one = chip;
	memcpy(left, ram, sizeof(left));
	go(seed, true);
	return memcmp(&one, &chip, sizeof(one)) || memcmp(left, ram, sizeof(left));
}

// Where a program goes apart first, and what is there
static void why(uint32_t seed) {
	for (runs = 1; runs < RUNS && !apartNow(seed); runs++) {
	}
	for (lastRun = 1; lastRun < 8 * LENGTH / RUNS && !apartNow(seed); lastRun++) {
	}
	printf("apart in run %u after %lld clocks: clock %lld and %lld, PC %08X and %08X\n", runs, (long long) lastRun, (long long) one.clock, (long long) chip.clock, one.pc, chip.pc);
	for (size_t at = 0; at < sizeof(one); at += 4) {
		uint32_t a, b;
		memcpy(&a, (const uint8_t*) &one + at, 4), memcpy(&b, (const uint8_t*) &chip + at, 4);
		if (a != b) {
			printf("  state %zu: %08X and %08X\n", at, a, b);
		}
	}
	for (unsigned at = 0; at < RAM / 4; at++) {
		if (left[at] != ram[at]) {
			printf("  memory %05X: %08X and %08X\n", at * 4, left[at], ram[at]);
		}
	}
	lastRun -= lastRun > 1;
	apartNow(seed);
	printf("one clock less: clock %lld, PC %08X, SR %08X;", (long long) one.clock, one.pc, one.sr);
	for (unsigned i = 0; i < 16; i++) {
		printf(" %08X", one.r[i]);
	}
	printf("\n");
	uint32_t const from = (one.pc & (RAM - 1) & ~15u) - 32;
	for (unsigned i = 0; i < 48 && from < RAM - 96; i++) {
		printf("%s%04X", i % 8 ? " " : i ? "\n  " : "  ", start[(from + 2 * i) / 4] >> (i & 1 ? 0 : 16) & 0xFFFF);
	}
	printf("\n  (from %05X)\n", from);
	runs = RUNS, lastRun = 0;
}

int main(int argc, char** argv) {
	unsigned const programs = argc > 1 ? (unsigned) atoi(argv[1]) : 600, from = argc > 2 ? (unsigned) atoi(argv[2]) : 0;
	unsigned apart = 0;
	for (unsigned i = 0; i < ROM / 4; i++) {
		rom[i] = 0x00090009;
	}
	static const uint16_t faults[] = { 0x0042, 0x7002, 0x404E, 0x002B, 0x0009 };  // behind what failed (R0 is the other bank's)
	for (unsigned i = 0; i < sizeof(faults) / 2; i++) {
		half(rom, 0x100 + 2 * i, faults[i]);
	}
	half(rom, 0x600, 0x002B), half(rom, 0x602, 0x0009);
	half(rom, 0xFFF0, 0xAFFE);
	for (unsigned n = from; n < from + programs && apart < 5; n++) {
		rolled = n * 7919 + 11;
		program();
		uint32_t const seed = roll(1u << 20);
		setUp(seed);
		go(seed, false);
		one = chip;
		uint64_t const is = asked;
		all += questions;
		memcpy(left, ram, sizeof(left));
		go(seed, true);
		if (memcmp(&one, &chip, sizeof(one)) || is != asked || memcmp(left, ram, sizeof(left))) {
			unsigned at = 0;
			while (at < sizeof(one) && ((const uint8_t*) &one)[at] == ((const uint8_t*) &chip)[at]) {
				at++;
			}
			printf("program %u: clock %lld and %lld, PC %08X and %08X, asked %s, memory %s, the state from byte %u on\n", n, (long long) one.clock, (long long) chip.clock, one.pc,
				chip.pc, is == asked ? "the same" : "otherwise", memcmp(left, ram, sizeof(left)) ? "apart" : "the same", at);
			apart++;
			if (argc > 3) {
				why(seed);
			}
		}
	}
	printf("%u programs, %llu questions to the board: %s\n", programs, (unsigned long long) all, apart ? "FAILED" : "passed");
	return apart != 0;
}
