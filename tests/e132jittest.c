/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Hyperstone's programs compiled and run one instruction at a time: they have to leave the same registers, memory and questions to the board.

#include "board.h"
#include "e132.h"
#include "e132jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = 0x10000, RUNS = 40, LENGTH = 40000, FUNCTIONS = 8 };

static uint16_t start[3][PAGE / 2], memory[3][PAGE / 2], left[3][PAGE / 2], banks[2][PAGE / 2];
enum { PICTURE = 0x4000 };
static uint16_t picture[2][PICTURE / 2], leftPicture[2][PICTURE / 2];  // at 40000: see bus.over
static struct E132 chip, one;
static struct E132Bus bus;
static uint32_t rolled, noise, status;
static uint64_t asked, questions;
static unsigned at;                          // where the program is written

static uint32_t roll(uint32_t below) {
	rolled = rolled * 1664525 + 1013904223;
	return (uint32_t) ((uint64_t) (rolled ^ rolled >> 15) * below >> 32);
}
static uint32_t next(void) {                 // what the board does by itself: the same in both runs, as long as they ask the same
	noise = noise * 22695477 + 1;
	return noise >> 8;
}
enum { NOTES = 1 << 16 };
static struct Note { uint64_t what; int64_t now; uint32_t pc; } notes[2][NOTES];
static void note(uint64_t what) {
	notes[e132JitOn][questions % NOTES] = (struct Note) { what, e132Now(), e132Pc() };
	asked = (asked ^ what ^ (uint64_t) e132Now() << 20 ^ (uint64_t) e132Pc() << 40) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
	questions++;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	if (address >> 16 == 5) {
		e132Steady();
		return (uint16_t) status;
	}
	note(address | (uint64_t) mask << 32);
	return (uint16_t) next();
}
static void pictureIs(uint32_t n) {
	bus.over.from = 0x40000, bus.over.size = PICTURE, bus.over.to = picture[n & 1], bus.over.clear = n & 2 ? 0x8000 : 0;
}
static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address - 0x40000 < PICTURE) {
		if (mask == 0xFFFF && !(data & bus.over.clear)) {
			bus.over.to[(address - 0x40000) / 2] = data;
		}
		return;
	}
	note(address ^ (uint64_t) data << 13 ^ (uint64_t) mask << 32);
	uint32_t const n = next() % 32;
	if (n == 0) {
		e132Stop();
	} else if (n == 1) {
		e132Wait(next() % 50);
	} else if (n < 6) {
		e132Map(&bus, 0x20000, 0x2FFFF, n < 4 ? banks[n & 1] : memory[2], n < 4 ? NULL : memory[2]);
	} else if (n < 12) {
		pictureIs(n);
	}
}
static uint32_t in(uint32_t port) {
	if (port & 1) {
		e132Steady();
		return status;
	}
	note(port | UINT64_C(1) << 58);
	return next();
}
static void out(uint32_t port, uint32_t data) {
	note(port | (uint64_t) data << 16 | UINT64_C(1) << 57);
}

static uint16_t* page = start[0];
static void put(uint32_t op) {
	page[at / 2 % (PAGE / 2)] = (uint16_t) op;
	at += 2;
}
static void number(unsigned local, unsigned n, uint32_t v) { // MOVI
	put((local ? 0x6700 : 0x6500) | n << 4 | 1), put(v >> 16), put(v);
}
static uint32_t pointer(void) {
	unsigned const kind = roll(40);
	return kind < 26 ? 0x10000 + roll(0x8000) : kind < 30 ? 0x1FFE0 + roll(0x40) : kind < 35 ? 0xC0000000 + roll(0x2000) : kind < 36 ? roll(0x9000) : kind < 37 ? 0
		: kind < 38 ? 0x20000 + roll(0x2000) : 0x40000 + roll(0x20000);
}
static unsigned some(void) {                 // a register's number, rarely one of the first two
	return roll(60) ? 2 + roll(14) : roll(16);
}

static void piece(unsigned depth) {
	static const uint8_t plain[] = { 0x04, 0x20, 0x20, 0x24, 0x24, 0x24, 0x28, 0x28, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x48, 0x50, 0x54, 0x58, 0x60, 0x60, 0x64, 0x64, 0x68, 0x68, 0x70, 0x74, 0x78,
		0x7C, 0xA0, 0xA4, 0xA8, 0xB0, 0xB4, 0xBC, 0xBC, 0xB8, 0xB8, 0xB8 };
	static const uint8_t rare[] = { 0x00, 0x08, 0x0C, 0x1C, 0x2C, 0x4C, 0x5C, 0x6C, 0x10 };
	static const uint8_t locals[] = { 0x80, 0x81, 0x82, 0x83, 0x83, 0x84, 0x85, 0x86, 0x87, 0x87, 0x88, 0x8A, 0x8B, 0x8B, 0x8E, 0x8F };
	static const uint16_t wide[] = { 0x100, 0x102, 0x104, 0x106, 0x10A, 0x10E, 0x11A, 0x11E, 0x2A, 0x2E, 0x46, 0x4E, 0x86, 0x96, 0x296, 0x300 };
	if (roll(25) == 0) {
		put(0xCE00 | roll(256)), put(wide[roll(sizeof(wide) / 2)]);
		return;
	}
	unsigned const kind = roll(100);
	if (kind < 45) {
		unsigned const op = roll(25) ? plain[roll(sizeof(plain))] : rare[roll(sizeof(rare))];
		unsigned const code = op | roll(4), low = some() << 4 | (op >= 0x60 && op < 0xB0 ? roll(16) : op == 0xB8 ? roll(16) : some());
		put(code << 8 | low);
		if (op >= 0x60 && op < 0x80 && code & 1 && (low & 15) && (low & 15) < 4) {
			put(roll(0x10000));
			if ((low & 15) == 1) {
				put(roll(0x10000));
			}
		} else if (op == 0x1C || op == 0x10) {
			put(roll(0x8000));
		}
	} else if (kind < 50) {                  // with a constant
		bool const large = roll(2);
		put((roll(2) ? 0x1400 : 0x1800) | roll(4) << 8 | some() << 4 | (roll(9) ? some() : 1));
		put((large ? 0x8000 : 0) | roll(0x8000));
		if (large) {
			put(roll(0x10000));
		}
	} else if (kind < 57) {
		put((uint32_t) locals[roll(sizeof(locals))] << 8 | roll(256));
	} else if (kind < 72) {                  // loads and stores with a displacement
		unsigned const n = some(), local = roll(2), times = 1 + roll(3);
		if (roll(3)) {
			number(local, n, pointer());
		}
		for (unsigned i = 0; i < times; i++) {
			unsigned const type = roll(4);
			uint32_t x = roll(4) ? roll(64) : roll(0x1000);
			if (type == 3 && x & 2 && roll(5)) {
				x &= ~2u;                    // (else ports and the stack)
			}
			put(0x9000 | roll(4) << 10 | (local ? 0x200 : 0) | roll(2) << 8 | (roll(30) ? n : roll(2)) << 4 | some());
			if (roll(8)) {
				put(type << 12 | x | (roll(3) ? 0 : 0x4000));
			} else {
				put(0x8000 | type << 12 | (roll(2) ? 0x4FFF : 0)), put(roll(2) ? 0xFFF0 | (x & 15) : x);
			}
		}
	} else if (kind < 79) {                  // ... and by local registers
		unsigned const n = roll(16);
		if (roll(3)) {
			number(1, n, pointer());
		}
		for (unsigned i = 1 + roll(4); i--; ) {
			put(0xD000 | roll(16) << 8 | n << 4 | some());
		}
	} else if (kind < 87) {                  // a short way on
		unsigned const slow = roll(2), here = at;
		put(0);
		if (slow) {
			piece(depth + 1);
		}
		for (unsigned i = roll(3); i--; ) {
			piece(depth + 1);
		}
		unsigned const by = at - here - 2;
		page[here / 2 % (PAGE / 2)] = (uint16_t) ((slow ? 0xE000 : 0xF000) | roll(13) << 8 | (by < 128 ? by : 0));
	} else if (kind < 92 && depth < 2) {     // a loop that counts
		unsigned const n = 2 + roll(14), local = roll(2), slow = roll(2);
		number(local, n, 1 + roll(roll(4) ? 12 : 200));
		unsigned const from = at;
		for (unsigned i = roll(4); i--; ) {
			piece(depth + 1);
		}
		put((local ? 0x6B00 : 0x6900) | n << 4 | 15);  // ADDI -1
		int const by = (int) from - (int) at;
		if (by - 2 >= -128) {
			put((slow ? 0xE000 : 0xF000) | 3 << 8 | ((uint32_t) (by - 2) & 0x7E) | 1);
		} else {
			put((slow ? 0xE000 : 0xF000) | 3 << 8 | 0x80 | ((uint32_t) (by - 4) >> 16 & 0x7F)), put(((uint32_t) (by - 4) & 0xFFFE) | 1);
		}
		if (slow) {
			put(roll(3) ? 0x3A00 | roll(256) : 0x6800 | n << 4 | 2);
		}
	} else if (kind < 95 && depth < 2) {     // a loop that waits: for the board, or for memory that only an interrupt changes
		unsigned const what = roll(3), slow = roll(2);
		number(1, 9, what == 0 ? 0x50000 : what == 1 ? 0x2000 : 0x1F000);
		unsigned const from = at;
		put(0x9300 | 9 << 4 | 8), put(what == 1 ? 0x3002 : 0x3000);   // LDW.IOD or LDW.D
		put(0x7200 | 8 << 4 | (1 + roll(8)));                             // CMPBI
		int const by = (int) from - (int) at - 2;
		put((slow ? 0xE000 : 0xF000) | (roll(3) ? 2 : 3) << 8 | ((uint32_t) by & 0x7E) | 1);
		if (slow) {
			put(0x0300);
		}
	} else if (kind < 99) {                  // a call
		if (!roll(4)) {                      // from the program counter
			uint32_t const by = 0x8000 + 0x400 * (uint32_t) roll(FUNCTIONS) - (at + 6);
			put(0xEE00 | (3 + roll(6)) << 4), put(0x8000 | (by >> 16 & 0x7FFF)), put(by & 0xFFFF);
		} else if (roll(4)) {
			put(0xEE00 | (3 + roll(6)) << 4 | 1), put(0x8000 | (roll(4) ? 0 : 2)), put(0x8000 + 0x400 * roll(FUNCTIONS));
		} else {
			number(0, 7, 0x8000 + 0x400 * roll(FUNCTIONS));
			put(0xEE00 | (3 + roll(6)) << 4 | 7), put(0);
		}
	} else {
		put(roll(0x10000));
	}
}

static void function(unsigned from) {
	unsigned const frame = roll(3);
	at = from;
	put(0xED00 | (6 + roll(11)) % 16 << 4 | frame);
	for (unsigned i = 2 + roll(6); i--; ) {
		piece(1);
	}
	put(0x0500 | frame);                     // RET PC
}

static void program(void) {
	for (unsigned n = 0; n < 3; n++) {
		for (unsigned i = 0; i < PAGE / 2; i++) {
			start[n][i] = (uint16_t) (n == 1 ? roll(0x10000) : roll(9) ? 0x0500 : roll(0x10000));
		}
	}
	page = start[0], at = 0x100;
	for (unsigned i = 0; i < 90; i++) {
		piece(0);
	}
	put(0xFC80), put(((0x100 - (at + 2)) & 0xFFFE) | 1);   // from the start again
	page[(at - 4) / 2] = 0xFCFF;
	for (unsigned i = 0; i < FUNCTIONS; i++) {
		function(0x8000 + 0x400 * i);
	}
	for (unsigned n = 0; n < 3; n++) {
		page = n < 2 ? banks[n] : start[2];
		for (unsigned i = 0; i < FUNCTIONS; i++) {
			function(0x8000 + 0x400 * i);
		}
	}
	page = start[0];
	for (unsigned i = 0; i < 128; i++) {
		start[0][0xF000 / 2 + i] = 0x0500;   // the traps' ways in
	}
}

static uint64_t states;
static struct E132 each[RUNS], now;          // the state after each run, and the first that is another
static unsigned apartFrom;
static int64_t from;                         // where the last run began

static void tell(const struct E132* a, const struct E132* b) {
	for (unsigned i = 0; i < 32; i++) {
		if (a->global[i] != b->global[i]) {
			printf(" G%u %08X/%08X", i, a->global[i], b->global[i]);
		}
	}
	for (unsigned i = 0; i < 64; i++) {
		if (a->local[i] != b->local[i]) {
			printf(" L[%u] %08X/%08X", i, a->local[i], b->local[i]);
		}
	}
	printf(" clock %lld/%lld slot %u/%u blocked %u/%u down %u/%u inner %s\n", (long long) a->clock, (long long) b->clock, a->slot, b->slot, a->blocked, b->blocked, a->down, b->down,
		memcmp(a->inner, b->inner, sizeof(a->inner)) ? "apart" : "the same");
}
static void go(uint32_t seed, bool compiled, unsigned runs, int64_t last) {  // last: where the last of the runs ends, if not where it would
	e132JitOn = compiled;
	memcpy(memory, start, sizeof(memory));
	memset(&bus, 0, sizeof(bus));
	bus.kind = (enum E132Kind) (seed % E132_LINES % 6), bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	e132Map(&bus, 0, 0xFFFF, memory[0], memory[0]);
	e132Map(&bus, 0x10000, 0x1FFFF, memory[1], memory[1]);
	e132Map(&bus, 0x20000, 0x2FFFF, memory[2], memory[2]);
	pictureIs(seed), memset(picture, 0, sizeof(picture));
	memset(&chip, 0, sizeof(chip));
	e132Power(&chip, &bus);
	noise = seed, asked = questions = states = 0, rolled = seed, status = 0;
	chip.trapEntry = 0xF000, chip.scale = (uint8_t) (seed >> 4 & 3) % 3;
	for (unsigned i = 2; i < 16; i++) {
		chip.global[i] = roll(3) ? pointer() : roll(0xFFFFFFFF);
	}
	for (unsigned i = 0; i < 64; i++) {
		chip.local[i] = roll(3) ? pointer() : roll(0xFFFFFFFF);
	}
	for (unsigned i = 0; i < 0x2000; i++) {
		chip.inner[i] = (uint16_t) roll(0x10000);
	}
	chip.global[18] = 0x18000, chip.global[19] = 0x1A000;
	chip.global[0] = 0x100, chip.global[1] = 0x20000 | 8 << 21 | (seed & 0x100 ? 0x40000 : 0);
	chip.global[21] = roll(0xFFFFFFFF) & 0x7FFFFFFF;
	int64_t until = 0;
	for (unsigned i = 0; i < runs; i++) {
		from = until;
		until += 1 + roll(2 * LENGTH / RUNS);
		until = i + 1 == runs && last ? last : until;
		e132Run(&chip, &bus, until);
		// (the state in between has to be the same too, but for where a delayed branch went)
		chip.delayed = chip.slot ? chip.delayed : 0;
		for (unsigned k = 0; k < sizeof(chip) / 8; k++) {
			uint64_t v;
			memcpy(&v, (const uint8_t*) &chip + 8 * k, 8);
			states = (states ^ v) * UINT64_C(0x9E3779B97F4A7C15), states ^= states >> 31;
		}
		if (compiled) {
			if (apartFrom == RUNS && memcmp(&each[i], &chip, sizeof(chip))) {
				apartFrom = i;
				now = chip;
			}
		} else {
			each[i] = chip;
		}
		status = roll(2) ? 0 : roll(256);
		memory[1][0xF000 / 2 + 1] = (uint16_t) status;
		if (roll(3) == 0) {
			e132Line(&chip, roll(E132_LINES), roll(2));
		}
		if (chip.global[0] >= 0x30000 || roll(12) == 0) {
			chip.global[0] = 0x100, chip.slot = chip.blocked = 0, chip.global[18] = 0x18000, chip.down = 0;   // (lost)
			chip.global[1] = 0x20000 | 8 << 21 | (chip.global[1] & 0x40000);
		}
		if (roll(10) == 0) {
			memory[0][0x100 / 2 + roll(400)] = 0x0300;   // as a state that is loaded has it
			e132Loaded(&chip);
		}
	}
}

int main(int argc, char** argv) {
	unsigned const programs = argc > 1 ? (unsigned) atoi(argv[1]) : 3000, first = argc > 2 ? (unsigned) atoi(argv[2]) : 0;
	unsigned apart = 0;
	unsigned long long all = 0;
	for (unsigned n = first; n < first + programs && apart < 5; n++) {
		rolled = n * 7919 + 11;
		arcMameLike = n & 1;
		program();
		uint32_t const seed = roll(1u << 20);
		apartFrom = RUNS;
		go(seed, false, RUNS, 0);
		one = chip;
		uint64_t const is = asked, was = states;
		memcpy(left, memory, sizeof(left)), memcpy(leftPicture, picture, sizeof(picture));
		go(seed, true, RUNS, 0);
		all += questions;
		if (memcmp(&one, &chip, sizeof(one)) || is != asked || was != states || memcmp(left, memory, sizeof(left)) || memcmp(leftPicture, picture, sizeof(picture))) {
			unsigned from = 0;
			while (from < sizeof(one) && ((const uint8_t*) &one)[from] == ((const uint8_t*) &chip)[from]) {
				from++;
			}
			for (unsigned k = 0; is != asked && k < NOTES && k < questions; k++) {
				const struct Note *const a = &notes[0][k], *const b = &notes[1][k];
				if (a->what != b->what || a->now != b->now || a->pc != b->pc) {
					printf("question %u: %llX and %llX, at %lld and %lld, PC %08X and %08X\n", k, (unsigned long long) a->what, (unsigned long long) b->what,
						(long long) a->now, (long long) b->now, a->pc, b->pc);
					break;
				}
			}
			printf("program %u: clock %lld and %lld, PC %08X and %08X, SR %08X and %08X, asked %s, memory %s, the state from byte %u on\n", n, (long long) one.clock, (long long) chip.clock,
				one.global[0], chip.global[0], one.global[1], chip.global[1], is == asked ? "the same" : "otherwise", memcmp(left, memory, sizeof(left)) ? "apart" : "the same", from);
			if (apartFrom < RUNS) {
				printf("  first after run %u:", apartFrom), tell(&each[apartFrom], &now);
				// The cycle from which on they are apart
				unsigned const runs = apartFrom + 1;
				go(seed, false, runs, 0);
				int64_t low = from, high = chip.clock;
				while (low + 1 < high) {
					int64_t const middle = (low + high) / 2;
					go(seed, false, runs, middle);
					apartFrom = RUNS;
					go(seed, true, runs, middle);
					*(apartFrom < RUNS ? &high : &low) = middle;
				}
				printf("  the last cycles, one at a time and compiled:\n");
				for (int64_t t = low - 14 > from ? low - 14 : from + 1; t <= high; t++) {
					go(seed, false, runs, t);
					const struct E132 a = each[runs - 1];
					apartFrom = RUNS;
					go(seed, true, runs, t);
					uint32_t const pc = a.global[0] & ~1u;
					printf("   %lld: %08X %08X clock %lld", (long long) t, a.global[0], a.global[1], (long long) a.clock);
					for (unsigned k = 0; k < 4 && pc < 0x30000; k++) {
						printf(" %04X", bus.read[pc >> 16][((pc & 0xFFFF) / 2 + k) % (PAGE / 2)]);
					}
					printf(" |");
					if (apartFrom < RUNS) {
						tell(&a, &now);
					} else {
						printf(" the same\n");
					}
				}
			}
			apart++;
		}
	}
	printf("%u programs, %llu questions to the board: %s\n", programs, all, apart ? "FAILED" : "passed");
	return apart != 0;
}
