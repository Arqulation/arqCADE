/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 8051's waiting loops, passed over and not: random programs that wait for their timers, an interrupt or a place in memory, in runs of random
// lengths. All that the chip holds, the memory outside, and what the board was asked and when have to be the same.

#include "cpu8051.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RUN = 200000, RUNS = 24 };

static uint32_t rolled, noise;
static unsigned roll(unsigned below) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % below;
}
static unsigned next(void) {
	noise = noise * 1664525 + 1013904223;
	return noise >> 12;
}

static uint8_t rom[4096], ram[256], left[256];
static struct Arc8051 chip;
static uint64_t asked, questions;

static void note(uint64_t what) {
	asked = (asked ^ what ^ (uint64_t) chip.clock << 24) * UINT64_C(0x9E3779B97F4A7C15);
	asked ^= asked >> 29;
	questions++;
}
static uint8_t readSteady(uint16_t address) {
	return ram[address & 0xFF];
}
static uint8_t readNoted(uint16_t address) {
	note(1u << 20 | address);
	return (uint8_t) (next() % 3 ? ram[address & 0xFF] : next());
}
static void write(uint16_t address, uint8_t data) {
	note(2u << 20 | address | (uint32_t) data << 24);
	ram[address & 0xFF] = data;
	chip.int0 = next() % 6 == 0;
}
static uint8_t in(unsigned port) {
	note(3u << 20 | port);
	return (uint8_t) next();
}
static void out(unsigned port, uint8_t data) {
	note(4u << 20 | port | (uint32_t) data << 24);
	chip.int1 = next() % 6 == 0;
}
static void sent(uint8_t data) {
	note(5u << 20 | (uint32_t) data << 24);
}

static void program(void) {
	static const uint8_t loops[][10] = {
		{ 2, 0x80, 0xFE }, { 3, 0x30, 0x08, 0xFD }, { 3, 0x20, 0x08, 0xFD },                          // SJMP $; JNB, JB of a bit in memory
		{ 4, 0xE5, 0x21, 0x60, 0xFC }, { 4, 0xE5, 0x21, 0x70, 0xFC },                                 // MOV A,21 JZ or JNZ
		{ 6, 0x90, 0, 0x10, 0xE0, 0x60, 0xFA }, { 6, 0x90, 0, 0x10, 0xE0, 0x70, 0xFA },               // MOV DPTR,#10 MOVX A,@DPTR JZ, JNZ
		{ 3, 0x30, 0x8D, 0xFD }, { 5, 0x30, 0x8D, 0xFD, 0xC2, 0x8D }, { 3, 0x30, 0x8F, 0xFD },        // JNB TF0; and clear it; TF1
		{ 4, 0xE5, 0x8A, 0x70, 0xFC }, { 2, 0xD8, 0xFE }, { 4, 0x05, 0x30, 0x80, 0xFC },              // MOV A,TL0 JNZ; DJNZ R0,$; INC 30 SJMP
		{ 3, 0x30, 0x99, 0xFD }, { 5, 0xD2, 0xAF, 0x00, 0x80, 0xFB }, { 3, 0x30, 0x90, 0xFD },        // JNB TI; SETB EA NOP SJMP; JNB P1.0
		{ 7, 0x7C, 3, 0xDC, 0xFE, 0x20, 0x08, 0xF9 }, { 3, 0x30, 0xCF, 0xFD },                        // a delay in a loop; JNB TF2
	};
	for (unsigned i = 0; i < sizeof(rom); i++) {
		rom[i] = (uint8_t) roll(256);
	}
	unsigned at = 0x80;
	while (at < sizeof(rom) - 40) {
		unsigned const kind = roll(8);
		if (kind < 4) {
			const uint8_t* const loop = loops[roll(sizeof(loops) / sizeof(loops[0]))];
			memcpy(&rom[at], &loop[1], loop[0]), at += loop[0];
		} else if (kind < 6) {                                // timers, interrupts and the serial port
			static const uint8_t places[] = { 0x88, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0xA8, 0xB8, 0x98, 0x99, 0xC8, 0xCA, 0xCB, 0x87, 0x20, 0x21 };
			rom[at] = 0x75, rom[at + 1] = places[roll(sizeof(places))], rom[at + 2] = (uint8_t) roll(256), at += 3;
			if (rom[at - 2] == 0xA8) {
				rom[at - 1] |= 0x80;
			}
		} else {
			at += roll(5);
		}
	}
	rom[at] = 0x02, rom[at + 1] = 0, rom[at + 2] = 0x80;     // LJMP 80
	rom[0] = 0x02, rom[1] = 0, rom[2] = 0x80;
	for (unsigned i = 0; i < 6; i++) {                        // the interrupts count something, and come back
		uint8_t* const to = &rom[3 + 8 * i];
		static const uint8_t handler[8] = { 0x05, 0x20, 0x05, 0x21, 0x32, 0x32, 0x32, 0x32 };
		if (roll(5)) {
			memcpy(to, handler, 8);
			to[1] = (uint8_t) (0x20 + roll(3));
		}
	}
}

static void go(uint32_t seed, bool skips) {
	struct Arc8051Bus const bus = { .rom = rom, .mask = sizeof(rom) - 1, .read = seed & 1 ? readSteady : readNoted, .steady = seed & 1, .write = write,
		.in = in, .out = out, .more = seed & 2, .sent = seed & 4 ? sent : NULL };
	arc8051Skips = skips;
	memset(&chip, 0, sizeof(chip)), memset(ram, 0, sizeof(ram));
	arc8051Reset(&chip);
	noise = seed, asked = questions = 0, rolled = seed;
	int64_t until = 0;
	for (unsigned i = 0; i < RUNS; i++) {
		until += 1 + roll(2 * RUN / RUNS);
		arc8051Run(&chip, &bus, until);
		chip.int0 = roll(4) == 0, chip.int1 = roll(4) == 0;
		ram[0x10] = (uint8_t) (roll(2) ? roll(256) : 0);
		if (roll(3) == 0) {
			arc8051Receive(&chip, (uint8_t) roll(256));
		}
	}
}

int main(int argc, char** argv) {
	unsigned const programs = argc > 1 ? (unsigned) atoi(argv[1]) : 6000;
	unsigned apart = 0;
	unsigned long long all = 0;
	for (unsigned n = 0; n < programs && apart < 5; n++) {
		rolled = n * 7919 + 1;
		program();
		uint32_t const seed = roll(1u << 20);
		go(seed, false);
		struct Arc8051 const one = chip;
		uint64_t const is = asked;
		memcpy(left, ram, sizeof(left));
		go(seed, true);
		all += questions;
		if (memcmp(&one, &chip, sizeof(one)) || is != asked || memcmp(left, ram, sizeof(left))) {
			printf("program %u: clock %lld and %lld, PC %04X and %04X, asked %s\n", n, (long long) one.clock, (long long) chip.clock, one.pc, chip.pc,
				is == asked ? "the same" : "otherwise");
			apart++;
		}
	}
	printf("%u programs, %llu questions to the board: %s\n", programs, all, apart ? "FAILED" : "passed");
	return apart != 0;
}
