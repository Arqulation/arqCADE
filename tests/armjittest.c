/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ARM946E-S's recompiler against the exact processor: random programs have to leave the same registers, clocks, memory and questions to the board.
// armjittest [PROGRAMS [FIRST [why]]]

#include "armjit.h"
#include "board.h"
#include "cpuarm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE = 0x20000, LOW = 0x1000, ARM_FROM = 0x100, ARM_END = 0x2000, THUMB_FROM = 0x2000, THUMB_END = 0x3000, RAM_AT = 0x20000000, ROM_AT = 0x08000000, IO = 0x30000000, RUNS = 40,
	LENGTH = 40000 };

static uint8_t low[LOW], rom[2][SIZE], ram[SIZE], start[SIZE], left[SIZE];
static struct ArcArm chip, one, first;
static struct ArcArmBus bus;
static uint32_t rolled, noise, code;         // code: where the program lies
static unsigned image;
static uint32_t steady;                      // what the registers answer that only change by an event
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
	asked = (asked ^ what ^ (uint64_t) arcArm9Now() << 20 ^ (uint64_t) arcArm9Pc() << 32) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
	questions++;
}
static void turnImage(void) {
	image ^= 1;
	arcArmMap(&bus, ROM_AT, rom[image], NULL, SIZE);
	arcArm9Mapped();
}
static uint32_t readBus(uint32_t address, uint32_t mask) {
	if (address >> 12 != IO >> 12 || chip.cpu.r[15] >> 12 == IO >> 12) {  // (instructions there aren't noted: only a program that went astray has them)
		return 0;
	}
	if (address & 0x400) {
		arcArm9Steady();
		return steady * (address | 1);
	}
	note(address ^ (uint64_t) mask << 29);
	uint32_t const n = next();
	if (n % 64 == 0) {
		turnImage();
	} else if (n % 64 == 1) {
		chip.irq = 1;
	} else if (n % 8 == 2) {
		steady += 0x9E3779B9;
	}
	return next() ^ next() << 16;
}
static void writeBus(uint32_t address, uint32_t data, uint32_t mask) {
	note(address ^ (uint64_t) data << 13 ^ (uint64_t) mask << 27 ^ UINT64_C(1) << 60);
	uint32_t const n = next() % 32;
	steady += n & 1 ? 0x9E3779B9 : 0;
	if (address == IO + 0xFFC) {             // the interrupt's handler
		chip.irq = 0;
	} else if (n < 4) {
		arcArm9Stop();
	} else if (n == 4) {
		chip.irq = 1;
	} else if (n == 5) {
		turnImage();
	}
}

static void put4(uint8_t* to, unsigned at, uint32_t op) {
	to[at] = (uint8_t) op, to[at + 1] = (uint8_t) (op >> 8), to[at + 2] = (uint8_t) (op >> 16), to[at + 3] = (uint8_t) (op >> 24);
}
static void put2(uint8_t* to, unsigned at, uint32_t op) {
	to[at] = (uint8_t) op, to[at + 1] = (uint8_t) (op >> 8);
}

// R0 to R5 are numbers, R6 to R12 mostly stay addresses, R13 is the stack
static uint32_t number(void) { return roll(6); }
static uint32_t base(void) { return 6 + roll(7); }

static uint32_t shifter(void) {
	unsigned const kind = roll(10);
	return kind < 4 ? 1u << 25 | roll(16) << 8 | roll(256) : kind < 6 ? number() : kind < 9 ? roll(32) << 7 | roll(4) << 5 | (roll(20) ? number() : 15) : number() << 8 | roll(4) << 5 | 1u << 4 | number();
}

static uint32_t armPlain(void) {
	uint32_t const cond = roll(4) ? 14u << 28 : roll(14) << 28, kind = roll(100);
	if (kind < 48) {
		uint32_t const op = roll(16), sets = op >> 2 == 2 || roll(2);
		return cond | op << 21 | sets << 20 | (roll(12) ? number() : roll(16)) << 16 | number() << 12 | shifter();
	} else if (kind < 64) {                  // LDR, STR and theirs for bytes
		uint32_t const moves = roll(6) == 0, up = roll(2);
		return cond | 1u << 26 | (roll(6) != 0) << 24 | up << 23 | roll(2) << 22 | moves << 21 | roll(2) << 20 | (roll(12) ? base() : 13) << 16 | number() << 12
			| (roll(6) ? roll(64) << (roll(8) ? 2 : 0) >> 2 << (roll(8) ? 2 : 0) : 1u << 25 | roll(8) << 7 | roll(4) << 5 | number());
	} else if (kind < 67) {                  // near the PC
		return cond | 0x059F0000 | number() << 12 | roll(64) << 2;
	} else if (kind < 75) {                  // halfwords, signed ones and doublewords
		uint32_t const by = roll(32) << (roll(8) != 0);
		return cond | (roll(5) != 0) << 24 | roll(2) << 23 | 1u << 22 | (roll(6) == 0) << 21 | roll(2) << 20 | base() << 16 | number() << 12 | (by >> 4) << 8 | (1 + roll(3)) << 5 | 0x90 | (by & 15);
	} else if (kind < 82) {                  // LDM and STM
		return cond | 1u << 27 | roll(4) << 23 | (roll(25) == 0) << 22 | (roll(3) == 0) << 21 | roll(2) << 20 | (roll(3) ? base() : 13) << 16 | (roll(10) ? roll(64) : roll(1u << 13)) | (roll(12) ? 1 : 0);
	} else if (kind < 87) {
		return cond | roll(4) << 20 | number() << 16 | number() << 12 | number() << 8 | 0x90 | number();
	} else if (kind < 91) {
		return cond | 1u << 23 | roll(8) << 20 | number() << 16 | number() << 12 | number() << 8 | 0x90 | number();
	} else if (kind < 92) {
		return cond | 0x016F0F10 | number() << 12 | number();
	} else if (kind < 94) {                  // for signals
		return cond | 0x01000080 | roll(4) << 21 | number() << 16 | number() << 12 | number() << 8 | roll(4) << 5 | number();
	} else if (kind < 95) {
		return cond | 0x01000050 | roll(4) << 21 | number() << 16 | number() << 12 | number();
	} else if (kind < 96) {
		return cond | 0x01000090 | roll(2) << 22 | base() << 16 | number() << 12 | number();
	} else if (kind < 97) {
		return cond | 0x010F0000 | number() << 12;
	} else if (kind < 98) {                  // the flags
		return cond | 0x0128F000 | number();
	} else if (kind < 99) {
		static const uint32_t rare[] = { 0x0F000011, 0x0321F09F, 0x0321F01F, 0x0321F013, 0x0EE10F10, 0x0E071F90 };
		return cond | rare[roll(6)];
	}
	return roll(1u << 16) << 16 | roll(1u << 16);
}

static uint32_t thumbPlain(void) {
	uint32_t const kind = roll(100), d = number(), s = number(), at = 6 + roll(2);
	if (kind < 14) {
		return roll(3) << 11 | roll(32) << 6 | s << 3 | d;
	} else if (kind < 26) {
		return 0x1800 | roll(4) << 9 | number() << 6 | s << 3 | d;
	} else if (kind < 40) {
		return 0x2000 | roll(4) << 11 | d << 8 | roll(256);
	} else if (kind < 62) {
		return 0x4000 | roll(16) << 6 | s << 3 | d;
	} else if (kind < 67) {                  // with the upper ones
		return 0x4400 | roll(3) << 8 | (8 + roll(8)) << 3 | d;
	} else if (kind < 70) {
		return 0x4800 | d << 8 | roll(64);
	} else if (kind < 75) {
		return 0x5000 | roll(8) << 9 | number() << 6 | at << 3 | d;
	} else if (kind < 87) {
		return 0x6000 | roll(6) << 11 | roll(32) << 6 | at << 3 | d;
	} else if (kind < 90) {
		return 0x9000 | roll(2) << 11 | d << 8 | roll(64);
	} else if (kind < 92) {
		return 0xA000 | roll(2) << 11 | d << 8 | roll(256);
	} else if (kind < 93) {
		return 0xB000 | roll(2) << 7 | roll(4);
	} else if (kind < 95) {
		return (roll(2) ? 0xB400 : 0xBC00) | roll(64);
	} else if (kind < 98) {
		return 0xC000 | roll(2) << 11 | at << 8 | (roll(64) | 1);
	} else if (kind < 99) {
		return 0xDF00 | roll(256);
	}
	return roll(65536);
}

static void armProgram(void) {
	unsigned at = ARM_FROM, loop = at, function = 0;
	while (at < ARM_END - 0x80) {
		unsigned const kind = roll(44);
		if (kind < 3) {                      // forward
			put4(start, at, (roll(5) ? roll(14) : 14u) << 28 | 0x0A000000 | roll(12)), at += 4;
		} else if (kind == 3 && function) {
			put4(start, at, (roll(3) ? 14u : roll(14)) << 28 | 0x0B000000 | (((int) function - (int) at - 8) / 4 & 0xFFFFFF)), at += 4;
		} else if (kind == 4) {              // something that returns, passed by
			unsigned const length = 1 + roll(9), way = roll(3);
			put4(start, at, 0xEA000000 | (length + (way ? 1 : 0))), at += 4;
			function = at;
			if (way) {
				put4(start, at, 0xE92D4000 | (way == 1 ? 0x30 : 0)), at += 4;
			}
			for (unsigned i = 0; i + 1 < length; i++, at += 4) {
				put4(start, at, armPlain());
			}
			put4(start, at, !way ? (roll(2) ? 0xE12FFF1E : 0xE1A0F00E) : way == 1 ? 0xE8BD8030 : 0xE49DF004), at += 4;
		} else if (kind < 7) {               // round again, a few times
			put4(start, at, 0xE3A00000 | (roll(6) << 12) | (2 + roll(30))), at += 4;
			loop = at;
		} else if (kind < 10 && at > loop && at - loop < 160) {
			unsigned const n = number();
			put4(start, at, 0xE2500001 | n << 16 | n << 12), at += 4;
			put4(start, at, (roll(2) ? 0x1A000000 : 0xCA000000) | (((int) loop - (int) at - 8) / 4 & 0xFFFFFF)), at += 4;
			loop = at;
		} else if (kind == 10 && roll(2)) {  // waits
			put4(start, at, 0xE5900000 | base() << 16 | roll(16) << 2), put4(start, at + 4, 0xE3100000 | (1u << roll(8))), put4(start, at + 8, 0x1AFFFFFC), at += 12;
		} else if (kind == 11 && roll(3) == 0) {  // to the other program
			put4(start, at, 0xFA000000 | roll(2) << 24 | (((int) (THUMB_FROM + roll((THUMB_END - THUMB_FROM) / 4) * 4) - (int) at - 8) / 4 & 0xFFFFFF)), at += 4;
		} else if (kind == 12 && roll(3) == 0) {
			put4(start, at, 0xE28FE000 | roll(64) << 2), put4(start, at + 4, 0xE12FFF1E | roll(2) << 5), at += 8;
		} else {
			put4(start, at, armPlain()), at += 4;
		}
	}
	for (; at < ARM_END; at += 4) {
		put4(start, at, 0xEA000000 | (((int) (ARM_FROM + roll(64) * 4) - (int) at - 8) / 4 & 0xFFFFFF));
	}
}

static void thumbProgram(void) {
	unsigned at = THUMB_FROM, loop = at, function = 0;
	while (at < THUMB_END - 0x80) {
		unsigned const kind = roll(44);
		if (kind < 3) {
			put2(start, at, roll(5) ? 0xD000 | roll(14) << 8 | roll(12) : 0xE000 | roll(12)), at += 2;
		} else if (kind == 3 && function) {
			uint32_t const by = function - at - 4;
			put2(start, at, 0xF000 | (by >> 12 & 0x7FF)), put2(start, at + 2, 0xF800 | (by >> 1 & 0x7FF)), at += 4;
		} else if (kind == 4) {
			unsigned const length = 1 + roll(9);
			bool const keeps = roll(2);
			put2(start, at, 0xE000 | (length + keeps - 1)), at += 2;
			function = at;
			if (keeps) {
				put2(start, at, 0xB510), at += 2;
			}
			for (unsigned i = 0; i + 1 < length; i++, at += 2) {
				put2(start, at, thumbPlain());
			}
			put2(start, at, keeps ? 0xBD10 : roll(2) ? 0x4770 : 0x46F7), at += 2;
		} else if (kind < 7) {
			put2(start, at, 0x2000 | roll(6) << 8 | (2 + roll(30))), at += 2;
			loop = at;
		} else if (kind < 10 && at > loop && at - loop < 160) {
			put2(start, at, 0x3801 | number() << 8), at += 2;
			put2(start, at, (roll(2) ? 0xD100 : 0xDC00) | (((int) loop - (int) at - 4) / 2 & 0xFF)), at += 2;
			loop = at;
		} else if (kind == 10 && roll(2)) {
			put2(start, at, 0x6800 | roll(8) << 6 | (6 + roll(2)) << 3 | 1), put2(start, at + 2, 0x4201 | roll(6) << 3), put2(start, at + 4, 0xD1FC), at += 6;
		} else if (kind == 11 && roll(3) == 0) {  // to the other one
			uint32_t const by = ARM_FROM + roll((ARM_END - ARM_FROM) / 4) * 4 - (at & ~3u) - 4;
			put2(start, at, 0xF000 | (by >> 12 & 0x7FF)), put2(start, at + 2, 0xE800 | (by >> 1 & 0x7FE)), at += 4;
		} else {
			put2(start, at, thumbPlain()), at += 2;
		}
	}
	for (; at < THUMB_END; at += 2) {
		put2(start, at, 0xE000 | (((int) (THUMB_FROM + THUMB_END - THUMB_FROM - 0x700 + roll(64) * 2) - (int) at - 4) / 2 & 0x7FF));
	}
}

static void setUp(uint32_t seed) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readBus, bus.writeOther = writeBus;
	arcArmMap(&bus, 0, low, NULL, LOW);
	arcArmMap(&bus, RAM_AT, ram, ram, SIZE);
	arcArmMap(&bus, ROM_AT, rom[0], NULL, SIZE);
	code = seed & 3 ? RAM_AT : ROM_AT;
	arcArm9Power(&first, &bus);
	struct ArcArmCpu* const c = &first.cpu;
	for (unsigned i = 0; i < 6; i++) {
		c->bank[i][0] = RAM_AT + 0x10000 + i * 0x1000;
	}
	for (unsigned i = 0; i < 6; i++) {
		c->r[i] = roll(3) ? roll(200) - 100 : roll(1u << 16) << 16 | roll(1u << 16);
	}
	for (unsigned i = 6; i < 13; i++) {
		unsigned const kind = roll(20);
		c->r[i] = (kind < 13 ? RAM_AT + 0x4000 + roll(0x8000) : kind == 13 ? RAM_AT + ARM_FROM + roll(THUMB_END) : kind == 14 ? RAM_AT + SIZE - roll(64) : kind == 15 ? ROM_AT + roll(SIZE)
			: kind == 16 ? roll(LOW) : IO + roll(0x800)) & ~3u;
	}
	c->r[13] = RAM_AT + 0x1C000, c->r[14] = code + ARM_FROM;
	c->mode = 0x1F, c->cpsr = 0x1F | (roll(3) ? 0 : 0x80);
}

static void enterProgram(bool thumb) {       // as if it had jumped there
	struct ArcArmCpu* const c = &chip.cpu;
	const uint8_t* const from = code == RAM_AT ? ram : rom[image];
	unsigned const at = thumb ? THUMB_FROM : ARM_FROM;
	c->cpsr = thumb ? c->cpsr | 0x20 : c->cpsr & ~0x20u;
	c->r[15] = code + at + (thumb ? 2 : 4);
	for (unsigned i = 0; i < 2; i++) {
		const uint8_t* const p = from + at + i * (thumb ? 2 : 4);
		c->prefetch[i] = p[0] | (uint32_t) p[1] << 8 | (thumb ? 0 : (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24);
	}
	c->irqMasked = c->cpsr & 0x80, c->fetchSeq = true;
}

static unsigned runs = RUNS;  // to find where a program goes apart: how many, and the last one's clocks (0: as they come)
static int64_t lastRun;

static void go(uint32_t seed, bool compiled) {
	armJitOn = compiled;
	memcpy(ram, start, sizeof(ram));
	chip = first;
	image = 0, steady = seed;
	arcArmMap(&bus, ROM_AT, rom[0], NULL, SIZE);
	arcArm9Loaded(&chip, &bus);
	noise = seed, asked = questions = 0, rolled = seed;
	enterProgram(seed & 4);
	int64_t until = 0;
	for (unsigned i = 0; i < runs; i++) {
		int64_t const length = 1 + roll(roll(3) ? 60 : 4 * LENGTH / RUNS);
		bool const last = i + 1 == runs && lastRun;
		until = chip.clock + (last ? lastRun : length);
		arcArm9Run(&chip, &bus, until);
		if (last) {
			return;
		}
		if (roll(9) == 0) {
			chip.irq = 1;
		}
		steady += roll(3) ? 0 : 0x9E3779B9;
		if (roll(12) == 0) {
			arcArm9Frame(&chip, chip.clock);
		}
		uint32_t const pc = chip.cpu.r[15], at = pc & 0xFFFFFF;
		if (pc >= LOW && !((pc >> 24 == RAM_AT >> 24 || pc >> 24 == ROM_AT >> 24) && at >= ARM_FROM && at < THUMB_END)) {
			enterProgram(roll(2));           // it got lost
		}
	}
}

static bool apartNow(uint32_t seed) {
	go(seed, false);
	one = chip;
	uint64_t const is = asked;
	memcpy(left, ram, sizeof(left));
	go(seed, true);
	return memcmp(&one, &chip, sizeof(one)) || memcmp(left, ram, sizeof(left)) || is != asked;
}

// Where a program goes apart first, and what is there
static void why(uint32_t seed) {
	for (runs = 1; runs < RUNS && !apartNow(seed); runs++) {
	}
	for (lastRun = 1; lastRun < 8 * LENGTH / RUNS && !apartNow(seed); lastRun++) {
	}
	printf("apart in run %u after %lld clocks: clock %lld and %lld, R15 %08X and %08X\n", runs, (long long) lastRun, (long long) one.clock, (long long) chip.clock, one.cpu.r[15],
		chip.cpu.r[15]);
	for (size_t at = 0; at < sizeof(one); at += 4) {
		uint32_t a, b;
		memcpy(&a, (const uint8_t*) &one + at, 4), memcpy(&b, (const uint8_t*) &chip + at, 4);
		if (a != b) {
			printf("  state %zu: %08X and %08X\n", at, a, b);
		}
	}
	for (unsigned at = 0; at < SIZE; at++) {
		if (left[at] != ram[at]) {
			printf("  memory %05X: %02X and %02X\n", at, left[at], ram[at]);
		}
	}
	lastRun -= lastRun > 1;
	apartNow(seed);
	printf("one clock less: clock %lld, CPSR %08X;", (long long) one.clock, one.cpu.cpsr);
	for (unsigned i = 0; i < 16; i++) {
		printf(" %08X", one.cpu.r[i]);
	}
	uint32_t const from = (one.cpu.r[15] & 0xFFFFF0) - 48;
	const uint8_t* const memory = one.cpu.r[15] >> 24 == RAM_AT >> 24 ? ram : one.cpu.r[15] >> 24 == ROM_AT >> 24 ? rom[image] : low;
	for (unsigned i = 0; i < 32 && from < LOW + 0x4000; i++) {
		const uint8_t* const p = memory + from + 4 * i;
		printf("%s%02X%02X%02X%02X", i % 4 ? " " : "\n  ", p[3], p[2], p[1], p[0]);
	}
	printf("\n  (from %05X)\n", from);
	runs = RUNS, lastRun = 0;
}

int main(int argc, char** argv) {
	unsigned const programs = argc > 1 ? (unsigned) atoi(argv[1]) : 2000, from = argc > 2 ? (unsigned) atoi(argv[2]) : 0;
	unsigned apart = 0;
	for (unsigned i = 0; i < LOW; i += 4) {
		put4(low, i, 0xE12FFF1E);
	}
	static const uint32_t vectors[] = { 0xE1B0F00E, 0xE1B0F00E, 0xE1B0F00E, 0xE25EF004, 0xE25EF004, 0xE1B0F00E, 0xEA000008, 0xE25EF004 };
	static const uint32_t handler[] = { 0xE92D0001, 0xE3A00203, 0xE5800FFC, 0xE8BD0001, 0xE25EF004 };
	for (unsigned i = 0; i < 8; i++) {
		put4(low, 4 * i, vectors[i]);
	}
	for (unsigned i = 0; i < 5; i++) {
		put4(low, 0x40 + 4 * i, handler[i]);
	}
	for (unsigned n = from; n < from + programs && apart < 5; n++) {
		rolled = n * 7919 + 11;
		for (unsigned i = 0; i < SIZE; i += 2) {
			put2(start, i, roll(1u << 16));
		}
		armProgram();
		thumbProgram();
		memcpy(rom[0], start, SIZE), memcpy(rom[1], start, SIZE);
		for (unsigned i = 0; i < 40; i++) {
			put4(rom[1], ARM_FROM + roll((ARM_END - ARM_FROM) / 4) * 4, armPlain());
			put2(rom[1], THUMB_FROM + roll((THUMB_END - THUMB_FROM) / 2) * 2, thumbPlain());
		}
		uint32_t const seed = roll(1u << 20);
		setUp(seed);
		bool const bad = apartNow(seed);
		all += questions;
		if (bad) {
			printf("program %u: clock %lld and %lld, R15 %08X and %08X, memory %s\n", n, (long long) one.clock, (long long) chip.clock, one.cpu.r[15], chip.cpu.r[15],
				memcmp(left, ram, sizeof(left)) ? "apart" : "the same");
			apart++;
			if (argc > 3) {
				why(seed);
			}
		}
	}
	printf("%u programs, %llu questions to the board: %s\n", programs, (unsigned long long) all, apart ? "FAILED" : "passed");
	return apart != 0;
}
