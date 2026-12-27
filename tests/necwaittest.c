/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The V20's, V30's, V33's and 386's loops that wait, skipped and run: random programs that are full of them, both ways. Registers, clock, memory, and what the board was asked and when have to be the same.

#include "board.h"
#include "cpu386.h"
#include "cpunec.h"
#include "waits.h"

#include <stdio.h>
#include <string.h>

enum { PROGRAMS = 9000, RUNS = 12, RUN = 60000, RAM = 0x400, ROM = 0x10000 };

static uint32_t rolled;
static unsigned roll(unsigned below) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % below;
}

static uint8_t memory[1 << 20], start[2 * ROM];
static struct ArcNec chip;
static struct ArcNecBus bus;
static struct Arc386 other;     // the 386, and whether it is the one that runs
static struct Arc386Bus otherBus;
static bool is386;
static uint64_t asked;
static uint32_t noise;
static unsigned every;

static unsigned next(void) {
	noise = noise * 1664525 + 1013904223;
	return noise >> 12;
}
static void note(uint64_t what) {
	asked = (asked ^ what ^ (uint64_t) (is386 ? arc386Now() : arcNecNow()) << 24) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
}
static uint16_t readOther(uint32_t address, uint16_t mask) {
	note(UINT64_C(1) << 60 | address | (uint64_t) mask << 40);
	chip.irq = next() % 9 == 0 ? !chip.irq : chip.irq;
	other.irq = chip.irq;
	return (uint16_t) (next() % 5 ? 0 : next());
}
static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	note(UINT64_C(2) << 60 | address | (uint64_t) (data & mask) << 40);
}
static uint16_t in(uint16_t port, uint16_t mask) {
	note(UINT64_C(3) << 60 | port | (uint64_t) mask << 40);
	return (uint16_t) next();
}
static void out(uint16_t port, uint16_t data, uint16_t mask) {
	note(UINT64_C(4) << 60 | port | (uint64_t) (data & mask) << 40);
	chip.nmi = next() % 20 == 0;
}
static uint8_t vector(void) {
	note(UINT64_C(5) << 60);
	chip.irq = other.irq = 0;
	return 0x20;
}
static void event(int64_t now) {
	note(UINT64_C(6) << 60);
	memory[RAM + 2 * (next() % 4)] = (uint8_t) (next() % 3 ? next() : 0);
	chip.irq = next() % 3 == 0;
	chip.nmi = next() % 9 == 0;
	chip.event = now + 1 + next() % every;
}

static void program(void) {
	static const uint8_t loops[][16] = {
		{ 7, 0x80, 0x3E, 0, 4, 0, 0x74, 0xF9 }, { 7, 0x80, 0x3E, 0, 4, 0, 0x75, 0xF9 },       // CMP byte [0400],0 BE or BNE
		{ 7, 0xA0, 0, 4, 0x0A, 0xC0, 0x74, 0xF9 }, { 2, 0xEB, 0xFE }, { 3, 0xFB, 0xEB, 0xFD }, // MOV AL,[0400] OR AL,AL BE; BR $; EI BR
		{ 1, 0xF4 }, { 2, 0xFB, 0xF4 }, { 2, 0xE2, 0xFE },                                    // HALT, EI HALT, DBNZ $
		{ 8, 0x40, 0x80, 0x3E, 0, 4, 0, 0x74, 0xF8 }, { 6, 0xE4, 0x10, 0x24, 1, 0x74, 0xFA },  // one that counts, one that asks a port
		{ 13, 0xFE, 0xC0, 0x24, 3, 0x75, 0xFA, 0x80, 0x3E, 0, 4, 3, 0x75, 0xF3 },             // INC AL, AND AL,3 BNE; CMP BNE: the same every fourth time
		{ 13, 0xB1, 5, 0xFE, 0xC9, 0x75, 0xFC, 0x80, 0x3E, 0, 4, 0, 0x74, 0xF3 },             // MOV CL,5; DEC CL BNE; CMP BE: two that end at different places
	};
	for (unsigned i = 0; i < sizeof(start); i++) {
		start[i] = (uint8_t) roll(256);
	}
	for (unsigned i = 0; i < 0x400; i += 4) {                          // the vectors
		unsigned const to = roll(0xF000);
		start[i] = (uint8_t) to, start[i + 1] = (uint8_t) (to >> 8), start[i + 2] = 0, start[i + 3] = ROM >> 12;
	}
	for (unsigned at = ROM; at < 2 * ROM - 32;) {
		if (roll(3) == 0) {
			const uint8_t* const loop = loops[roll(sizeof(loops) / sizeof(loops[0]))];
			uint8_t const low = (uint8_t) (2 * roll(4));
			for (unsigned i = 1; i <= loop[0]; i++) {
				start[at++] = i < loop[0] && !loop[i] && loop[i + 1] == 4 ? low : loop[i];
			}
		} else {
			for (unsigned i = roll(6); i; i--) {
				start[at++] = (uint8_t) roll(256);
			}
		}
	}
	memset(start + RAM, 0, 8);
}

static void begin(uint32_t seed, enum ArcNecKind kind) {
	memset(memory, 0, sizeof(memory));
	memcpy(memory, start, sizeof(start));
	static const uint8_t jump[] = { 0xEA, 0, 0, 0, ROM >> 12 };       // where it starts from
	memcpy(memory + 0xFFFF0, jump, sizeof(jump));
	memset(&bus, 0, sizeof(bus));
	bus.kind = kind;
	arcNecMap(&bus, 0, ROM - 1, memory, memory);
	arcNecMap(&bus, ROM, 2 * ROM - 1, memory + ROM, NULL);
	arcNecMap(&bus, 0xF0000, 0xFFFFF, memory + 0xF0000, NULL);
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.vector = vector, bus.event = event;
	memset(&chip, 0, sizeof(chip));
	arcNecPower(&chip, &bus);
	noise = seed, asked = 0, every = 50 + (seed >> 5) % 4000;
	chip.event = 100;
}

static uint32_t read386(uint32_t at, uint32_t mask) {
	if (at / ARC386_PAGE == RAM / ARC386_PAGE) {      // RAM in a page with ports
		uint32_t data;
		arc386OnlyMemory();
		memcpy(&data, memory + (at & 0xFFFFC), 4);
		return data;
	}
	uint32_t const data = readOther(at, (uint16_t) (mask | mask >> 16));
	return data | data << 16;
}
static void write386(uint32_t at, uint32_t data, uint32_t mask) {
	note(UINT64_C(7) << 60 | at | (uint64_t) (data & mask) << 28);
	if (next() % 30 == 0) {
		arc386Stop();
	}
}
static uint32_t in386(uint16_t port, unsigned bytes) {
	return in(port, (uint16_t) bytes) * 0x10001u;
}
static void out386(uint16_t port, uint32_t data, unsigned bytes) {
	out(port, (uint16_t) data, (uint16_t) (bytes == 1 ? 0xFF : 0xFFFF));
}

static void go386(uint32_t seed, bool runs) {
	begin(seed, ARC_V30);
	arcWaitsRun = runs, is386 = true, rolled = seed;
	memset(&otherBus, 0, sizeof(otherBus));
	otherBus.mask = 0xFFFFF;
	arc386Map(&otherBus, 0, ROM - 1, memory, memory);
	arc386Map(&otherBus, ROM, 2 * ROM - 1, memory + ROM, NULL);
	arc386Map(&otherBus, 0xF0000, 0xFFFFF, memory + 0xF0000, NULL);
	otherBus.read[RAM / ARC386_PAGE] = seed % 2 ? otherBus.read[RAM / ARC386_PAGE] : NULL;  // (with some programs)
	otherBus.readOther = read386, otherBus.writeOther = write386, otherBus.in = in386, otherBus.out = out386, otherBus.vector = vector;
	memset(&other, 0, sizeof(other));
	arc386Power(&other);
	int64_t until = 0;
	for (unsigned i = 0; i < 6 * RUNS; i++) {
		until += 1 + roll(RUN / 6 / RUNS);
		arc386Run(&other, &otherBus, until);
		memory[RAM + 2 * roll(4)] = (uint8_t) (roll(3) ? roll(256) : 0);
		other.irq = chip.irq = roll(3) == 0;
	}
	is386 = false;
}

static void go(uint32_t seed, enum ArcNecKind kind, bool runs) {
	arcWaitsRun = runs;
	begin(seed, kind);
	rolled = seed;
	int64_t until = 0;
	for (unsigned i = 0; i < RUNS; i++) {
		until += 1 + roll(RUN / RUNS);
		arcNecRun(&chip, &bus, until);
	}
}

int main(void) {
	static const enum ArcNecKind kinds[] = { ARC_V20, ARC_V30, ARC_V33 };
	unsigned apart = 0;
	for (unsigned n = 0; n < PROGRAMS && apart < 5; n++) {
		static struct ArcNec one;
		static uint8_t left[sizeof(memory)];
		rolled = n * 7919 + 1;
		program();
		uint32_t const seed = roll(1u << 20);
		go(seed, kinds[n % 3], true);
		one = chip;
		uint64_t const is = asked;
		memcpy(left, memory, sizeof(left));
		go(seed, kinds[n % 3], false);
		if (memcmp(&one, &chip, sizeof(one)) || is != asked || memcmp(left, memory, sizeof(left))) {
			printf("program %u, kind %u: clock %lld and %lld, IP %04X and %04X, asked %s\n", n, n % 3, (long long) one.cpu.clock, (long long) chip.cpu.clock,
				one.cpu.ip, chip.cpu.ip, is == asked ? "the same" : "otherwise");
			apart++;
		}
	}
	for (unsigned n = 0; n < PROGRAMS && apart < 5; n++) {
		static uint8_t left[sizeof(memory)];
		rolled = n * 7919 + 3;
		program();
		uint32_t const seed = roll(1u << 20);
		go386(seed, true);
		struct Arc386 const one = other;
		uint64_t const is = asked;
		memcpy(left, memory, sizeof(left));
		go386(seed, false);
		if (memcmp(&one, &other, sizeof(one)) || is != asked || memcmp(left, memory, sizeof(left))) {
			printf("program %u, 386: clock %lld and %lld, EIP %04X and %04X, asked %s\n", n, (long long) one.clock, (long long) other.clock, one.eip, other.eip,
				is == asked ? "the same" : "otherwise");
			apart++;
		}
	}
	printf("%u programs: %s\n", PROGRAMS, apart ? "FAILED" : "passed");
	arcWaitsRun = false;
	return apart != 0;
}
