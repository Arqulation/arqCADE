/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The SH-3's loops that wait or count, passed over and run: the same programs have to leave the same registers, cache, memory and questions to the board.

#include "board.h"
#include "cpush3.h"
#include "waits.h"

#include <stdio.h>
#include <string.h>

enum { RAM = 0x10000, ROM = 0x10000, PROGRAMS = 4000, RUNS = 24, LENGTH = 60000, BASE = 0x0C000000 };

static uint32_t rom[ROM / 4], ram[RAM / 4], start[RAM / 4], left[RAM / 4];
static struct ArcSh3 chip, one;
static struct ArcSh3Bus bus;
static uint32_t rolled, noise;
static uint64_t asked;
static unsigned long long passed;

static uint32_t roll(uint32_t below) {
	rolled = rolled * 1664525 + 1013904223;
	return (uint32_t) ((uint64_t) (rolled ^ rolled >> 15) * below >> 32);
}
static uint32_t next(void) {                 // what the board does by itself: the same in both runs, as long as they ask the same
	noise = noise * 22695477 + 1;
	return noise >> 8;
}
static void note(uint64_t what) {
	asked = (asked ^ what ^ (uint64_t) arcSh3Now() << 20) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
}

static uint32_t readBus(uint32_t address, int size) {
	note(address | (uint64_t) size << 60);
	return next() % 5 ? 0 : next();
}
static void writeBus(uint32_t address, uint32_t data, int size) {
	note(address ^ (uint64_t) data << 13 ^ (uint64_t) size << 59);
	if (next() % 16 == 0) {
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

static void put(unsigned at, uint16_t op) {
	unsigned const shift = at & 2 ? 0 : 16;
	start[at / 4] = (start[at / 4] & ~(0xFFFFu << shift)) | (uint32_t) op << shift;
}

static unsigned number(unsigned at, unsigned n, unsigned long_) {  // MOV.L @(PC),Rn with its number behind a jump over it
	at += at & 2 ? 0 : 2;                                          // (so that the number lies on a longword)
	put(at - 2, 0x0009);
	put(at, (uint16_t) (0xD000 | n << 8 | 1)), put(at + 2, 0xA002), put(at + 4, 0x0009);
	put(at + 6, (uint16_t) (long_ >> 16)), put(at + 8, (uint16_t) long_);
	return at + 10;
}

// Straight code with loops in it: delays, waits for a word of memory or for a transfer (with or without a call), and copying
static void program(void) {
	enum { FUNCTION = 0x3000, HANDLERS = 0x1000 };
	for (unsigned i = 0; i < RAM / 4; i++) {
		start[i] = roll(3) ? 0x00090009 : roll(1u << 16) << 16 | roll(1u << 16);
	}
	unsigned at = 0x40;
	at = number(at, 15, BASE + 0xF000), at = number(at, 14, 0xA400002C), at = number(at, 13, BASE + 0x8000), at = number(at, 12, BASE + FUNCTION);
	at = number(at, 11, 0xFFFFFE94 + 4), at = number(at, 10, 0xB0C00000);
	for (unsigned part = 0; part < 60; part++) {
		unsigned const kind = roll(9);
		if (kind < 3) {                      // a delay
			unsigned const n = 1 + roll(3), nops = roll(4);
			at = number(at, n, 1 + roll(roll(3) ? 60 : 9000));
			unsigned const from = at;
			for (unsigned i = 0; i < nops; i++, at += 2) {
				put(at, 0x0009);
			}
			put(at, (uint16_t) (0x4010 | n << 8)), at += 2;
			if (roll(9) == 0) {
				put(at, (uint16_t) (0x7000 | roll(4) << 8)), at += 2;   // (one that does something else after all)
			}
			bool const slot = roll(2);
			put(at, (uint16_t) ((slot ? 0x8F00 : 0x8B00) | (((int) from - (int) at - 4) / 2 & 0xFF))), at += 2;
			put(at, roll(9) || !slot ? 0x0009 : (uint16_t) (0x7001 | roll(4) << 8)), at += 2;
		} else if (kind < 5) {               // a wait for memory, the transfer, a timer or the board, behind a call or not
			unsigned const from = at, what = roll(8);
			unsigned const by = what < 3 ? 13 : what < 6 ? 14 : what == 6 ? 11 : 10;
			if (roll(2)) {
				put(at, (uint16_t) (0x6403 | by << 4)), put(at + 2, 0x4C0B), put(at + 4, 0x0009), at += 6;   // MOV Rby,R4; JSR @R12
			} else {
				put(at, (uint16_t) (0x6002 | by << 4)), at += 2;                                       // MOV.L @Rby,R0
			}
			put(at, (uint16_t) (0xC800 | (1u << roll(3)))), at += 2;                                   // TST #,R0
			bool const slot = roll(2);
			put(at, (uint16_t) ((slot ? 0x8D00 : 0x8900) | (((int) from - (int) at - 4) / 2 & 0xFF))), at += 2;  // BT back
			put(at, 0x0009), at += 2;
		} else if (kind == 5) {              // a transfer, or a timer
			at = number(at, 1, roll(4) ? BASE + 0x9000 : 0x0C000000 + roll(RAM)), at = number(at, 2, BASE + 0xA000), at = number(at, 3, 1 + roll(400));
			at = number(at, 5, 0xA4000020), at = number(at, 6, 0x5401 | roll(4) << 3), at = number(at, 7, 0xA4000060);
			put(at, 0xE000), put(at + 2, 0x2E02), at += 4;                                             // the channel off, then its registers
			put(at, 0x2512), put(at + 2, 0x1521), put(at + 4, 0x1532), put(at + 6, 0xE001), put(at + 8, 0x2701), put(at + 10, 0x1563), at += 12;
			at = number(at, 1, 0xFFFFFE92), put(at, 0xE007), put(at + 2, 0x2100), at += 4;
		} else if (kind == 6) {              // copying
			at = number(at, 1, BASE + 0x8000 + 4 * roll(64)), at = number(at, 2, BASE + 0xB000), at = number(at, 3, 1 + roll(90));
			put(at, 0x6016), put(at + 2, 0x2202), put(at + 4, 0x4310), put(at + 6, 0x8FFB), put(at + 8, (uint16_t) (roll(2) ? 0x7204 : 0x0009)), at += 10;
		} else {
			for (unsigned i = roll(6); i--; at += 2) {
				unsigned const n = roll(8), m = roll(8);
				static const uint16_t some[8] = { 0x300C, 0x2008, 0x200A, 0x0007, 0x300E, 0x6003, 0x4024, 0x3004 };  // ADD TST XOR MUL.L ADDC MOV ROTCL DIV1
				put(at, (uint16_t) (some[roll(8)] | n << 8 | m << 4)), start[at / 4] &= ~0u;
			}
		}
	}
	put(at, 0xAFFE), put(at + 2, 0x0009);
	static const uint16_t function[] = { 0x2FE6, 0x7FFC, 0x6EF3, 0x2E42, 0x6042, 0x7E04, 0x6FE3, 0x6EF6, 0x000B, 0x0009 };  // as the libraries' own ones are
	for (unsigned i = 0; i < sizeof(function) / 2; i++) {
		put(FUNCTION + 2 * i, function[i]);
	}
}

static void go(uint32_t seed, bool runs, bool flat) {
	arcWaitsRun = runs;
	memcpy(ram, start, sizeof(ram));
	bus = (struct ArcSh3Bus) { rom, ROM, ram, RAM, readBus, writeBus, pins, latch, flat };
	memset(&chip, 0, sizeof(chip));
	arcSh3Power(&chip, &bus);
	chip.pc = (seed & 1 ? 0xAC000000 : BASE) + 0x40;
	chip.low[0x1EC + 3] = seed & 2 ? 1 : 0;  // the cache
	arcSh3Loaded(&chip, &bus);
	noise = seed, asked = 0, rolled = seed;
	int64_t until = 0;
	for (unsigned i = 0; i < RUNS; i++) {
		until += 1 + roll(2 * LENGTH / RUNS);
		arcSh3Run(&chip, &bus, until);
		ram[0x8000 / 4] = roll(2) ? 0 : roll(16);
		if (roll(3) == 0) {
			arcSh3Pin(&chip, roll(6), roll(2));
		}
	}
}

int main(void) {
	unsigned apart = 0;
	for (unsigned i = 0; i < ROM / 4; i++) {
		rom[i] = 0xAFFE0009;                 // (where a fault leads: it stays there)
	}
	for (unsigned n = 0; n < PROGRAMS && apart < 5; n++) {
		rolled = n * 7919 + 11;
		program();
		uint32_t const seed = roll(1u << 20);
		bool const flat = n % 4 == 3;
		go(seed, false, flat);
		one = chip;
		uint64_t const is = asked;
		memcpy(left, ram, sizeof(left));
		go(seed, true, flat);
		if (memcmp(&one, &chip, sizeof(one)) || is != asked || memcmp(left, ram, sizeof(left))) {
			unsigned at = 0;
			while (at < sizeof(one) && ((const uint8_t*) &one)[at] == ((const uint8_t*) &chip)[at]) {
				at++;
			}
			printf("program %u%s: clock %lld and %lld, PC %08X and %08X, asked %s, memory %s, the state from byte %u on\n", n, flat ? " (flat)" : "", (long long) one.clock,
				(long long) chip.clock, one.pc, chip.pc, is == asked ? "the same" : "otherwise", memcmp(left, ram, sizeof(left)) ? "apart" : "the same", at);
			apart++;
		}
		passed += chip.pc >> 24 == 0x0C || chip.pc >> 24 == 0xAC;
	}
	printf("%u programs, %llu of them still in their own code: %s\n", PROGRAMS, passed, apart ? "FAILED" : "passed");
	return apart != 0;
}
