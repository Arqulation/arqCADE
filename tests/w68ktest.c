/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 68000's waiting loops, skipped and not: those of some programs, and others put together from what such loops do, run in long runs, where
// src/cpu68k.c skips what it can, and an instruction at a time, where it never does. All of the processor's state, the clock and memory have to be the same.

#include "board.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PORTS = 0x100000, PROGRAMS = 12000, RUN = 9000, RUNS = 14, MEMORY = 0x10000, PROGRAM = 0x400, HANDLER = 0x800, DATA = 0x4000, STACK = 0xF000 };

static uint32_t rolled = 1;
static unsigned roll(unsigned below) {
	rolled = rolled * 1103515245 + 12345;
	return (rolled >> 8) % below;
}

static uint16_t start[MEMORY / 2], memory[2][MEMORY / 2];
static struct Arc68kBus bus[2];
static unsigned at;

static void word(unsigned w) {
	start[at++ / 2] = (uint16_t) w, at++;
}
static void longWord(uint32_t v) {
	word(v >> 16), word(v & 0xFFFF);
}
// The first port is still, the second counts what it is asked
static uint32_t asked[2], port[2];
static unsigned which;
static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	return (uint16_t) (address == PORTS ? port[which] : address == PORTS + 4 ? ++asked[which] >> 3 : 0);
}
static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address == PORTS) {
		port[which] = (port[which] & ~mask) | (data & mask);
	} else {
		asked[which] += 5;
	}
}
static bool still(uint32_t address, bool isWrite) {
	(void) isWrite;
	return address == PORTS;
}
static void back(unsigned opcode, unsigned to) {  // a short branch
	word(opcode | ((to - at - 2) & 0xFF));
}

// A loop, and what is behind its ways out; the count's and the look's addresses
static void program(uint32_t* count, uint32_t* look) {
	memset(start, 0, sizeof(start));
	at = 0;
	longWord(STACK), longWord(PROGRAM);
	for (at = 0x60; at < 0x80; ) {
		longWord(HANDLER);
	}
	at = HANDLER;
	word(0x5282), word(0x4E73);                // addq.l #1,D2; rte
	*count = DATA + 2 * roll(16), *look = DATA + roll(48);
	unsigned const base = roll(6), odd = roll(12);
	uint32_t const middle = DATA + 0x100 * roll(4), limit = roll(10) ? 1 + roll(roll(2) ? 60 : 3000) : roll(2) ? 0 : 0x80000000u + roll(9);
	at = PROGRAM;
	word(0x41F9 | base << 9), longWord(middle);  // lea middle,An
	unsigned const loop = at;
	if (roll(3)) {
		word(0x4A28 | base), word((*look - middle) & 0xFFFF);
		unsigned const leaves = at;
		word(0x6600);
		word((odd == 0 ? 0x54A8 : odd == 1 ? 0x53A8 : 0x52A8) | base), word((*count - middle) & 0xFFFF);
		word(0x0CA8 | base), longWord(limit), word((*count - middle + (odd == 2 ? 4 : 0)) & 0xFFFF);
		back(odd == 3 ? 0x6300 : odd == 4 ? 0x6600 : 0x6500, loop);
		word(0x5280), word(0x42A8 | base), word((*count - middle) & 0xFFFF), back(0x6000, loop);  // addq.l #1,D0; clr.l the count
		start[leaves / 2] = (uint16_t) (0x6600 | ((at - leaves - 2) & 0xFF));
	} else {
		bool const isShort = roll(2);
		*look &= ~1u;
		word(isShort ? 0x5279 : 0x52B9), longWord(*count);
		word(0x4A79), longWord(*look);
		back(0x6700, loop);
	}
	if (roll(4)) {
		word(0x4228 | base), word((*look - middle) & 0xFFFF);  // clr.b the look
	} else {
		word(0x52A8 | base), word((*count - middle) & 0xFFFF);  // (one write that is of the count too, and the way round is another)
	}
	word(0x5281), back(0x6000, loop);          // addq.l #1,D1
}

// A loop of up to eight things, most of which change nothing or count. A0: DATA. (A6)+0x20: a word that is 0 most of the time.
static void mixture(uint32_t* count, uint32_t* look) {
	program(count, look);                      // (for the vectors and the handler)
	memset(&start[PROGRAM / 2], 0, (HANDLER - PROGRAM) & ~1u);
	*count = DATA + 4 * roll(4), *look = DATA + 0x20;
	unsigned const c = *count - DATA, wide = roll(2), limit = 1 + roll(roll(2) ? 40 : 30000);
	at = PROGRAM;
	word(0x41F9), longWord(DATA), word(0x7000 | roll(256)), word(0x3E3C), word(roll(3000));  // lea DATA,A0; moveq #n,D0; move.w #n,D7
	unsigned const loop = at;
	unsigned leaves[8], ways = 0;
	for (unsigned n = 1 + roll(7); n--; ) {
		switch (roll(20)) {
		case 0: case 1: case 2:
			word((wide ? 0x52A8 : 0x5268) | (roll(8) ? 0 : 0x0400)), word(c);      // addq #1 or #3,the count
			break;
		case 3: case 4:
			word(wide ? 0x0CA8 : 0x0C68);                                        // cmpi #limit,the count; one of the branches
			wide ? longWord(limit) : word(limit);
			word(c), leaves[ways++] = at, word(roll(6) ? 0x6400 : 0x6200 + 0x100 * roll(14));
			break;
		case 5: case 6:
			word(0x4A68), word(0x20), leaves[ways++] = at, word(0x6600);         // tst.w the look; bne
			break;
		case 7:
			word(0x6100), word(HANDLER + 8 - at);                                // bsr
			break;
		case 8:
			word(0x317C), word(0x1234), word(0x40);                              // move.w #n,(what is there after the first round)
			break;
		case 9:
			word(0x33FC), word(roll(2)), longWord(PORTS);                        // move.w #n,the still port
			break;
		case 10:
			word(0x3239), longWord(PORTS);                                   // move.w the still port,D1
			break;
		case 11:
			word(roll(3) ? 0x4E71 : 0x3239);                                     // nop, or now and then the other port
			if (start[(at - 2) / 2] != 0x4E71) {
				longWord(PORTS + 4);
			}
			break;
		case 12:
			word(0x4A28), word(0x22);                                            // tst.b
			break;
		case 13:
			word(roll(4) ? 0x4E71 : wide ? 0x2628 : 0x3628);                     // nop, or now and then move the count,D3
			if (start[(at - 2) / 2] != 0x4E71) {
				word(c);
			}
			break;
		case 14:
			word(roll(3) ? 0x4E71 : 0x54C4);                                     // nop, or scc D4: looks at the flags
			break;
		case 16:
			word(roll(2) ? 0x0668 : 0x06A8);                                     // addi #n,another count
			if (start[(at - 2) / 2] == 0x06A8) {
				word(roll(8) ? 0 : 1);
			}
			word(roll(3) ? roll(9) : roll(65536)), word(0x60 + 4 * roll(2));
			break;
		case 17:
			word(0x4AE8), word(0x30);                                            // tas
			break;
		case 18:
			word(0x08A8), word(0), word(0x31);                                   // bclr
			break;
		case 19:
			word(roll(2) ? 0x5243 : 0x5583), word(0x4A68), word(0x20), word(0x67F8);  // addq.w #1 or subq.l #2,D3; tst.w the look; beq
			break;
		case 14 + 1:
			if (roll(2)) {
				word(0x303C), word(1 + roll(300)), word(roll(2) ? 0x5340 : 0x4E71);  // move.w #n,D0; subq.w #1,D0; nop; bne; or nop; dbf
				if (start[(at - 2) / 2] == 0x5340) {
					word(0x4E71), word(0x66FA);
				} else {
					word(0x51C8), word(0xFFFC);
				}
				break;
			}
			word(0x303C), word(1 + roll(300)), word(0x51C8), word(0xFFFE);       // move.w #n,D0; dbf D0 to itself
			break;
		default:
			word(0x7000), word(0x5240), word(0x0C40), word(roll(200)), word(0x63F8);  // moveq #0,D0; addq.w #1,D0; cmpi.w #n,D0; bls
			break;
		}
	}
	if (roll(5)) {
		back(0x6000, loop);
	} else {
		word(0x4A68), word(0x20), back(0x6700, loop);
	}
	for (unsigned i = 0; i < ways; i++) {
		start[leaves[i] / 2] |= (at - leaves[i] - 2) & 0xFF;
	}
	word(0x5281), word(wide ? 0x42A8 : 0x4268), word(c), word(0x4268), word(0x20), word(0x6000), word(loop - at);  // addq.l #1,D1; clr the count and the look; bra
	at = HANDLER + 8;
	if (roll(2)) {
		word(0x2F08), word(0x205F);              // move.l A0,-(SP); movea.l (SP)+,A0
	}
	word(0x4E75);
}

static void toMemory(uint16_t* m, uint32_t address, unsigned byte) {
	uint16_t* const w = &m[address / 2];
	*w = (uint16_t) (address & 1 ? (*w & 0xFF00) | byte : (*w & 0x00FF) | byte << 8);
}

int main(int argc, char** argv) {
	unsigned const programs = argc > 1 ? (unsigned) atoi(argv[1]) : PROGRAMS;
	rolled = argc > 2 ? (uint32_t) atoi(argv[2]) : rolled;
	for (unsigned i = 0; i < 2; i++) {
		bus[i].readOther = readOther, bus[i].writeOther = writeOther, bus[i].still = still;
		arc68kMap(&bus[i], 0, MEMORY - 1, memory[i], memory[i]);
	}
	for (unsigned n = 0; n < programs; n++) {
		uint32_t count, look;
		roll(3) ? mixture(&count, &look) : program(&count, &look);
		memset(asked, 0, sizeof(asked)), memset(port, 0, sizeof(port));
		static struct Arc68k cpu[2];
		uint32_t const first = roll(3) ? roll(50) : roll(2) ? 0u - roll(400) : 0xFFFFu - roll(400);
		for (unsigned i = 0; i < 2; i++) {
			memcpy(memory[i], start, sizeof(start));
			for (unsigned b = 0; b < 4; b++) {
				toMemory(memory[i], count + b, first >> (24 - 8 * b) & 0xFF);
			}
			which = i;
			arc68kPower(&cpu[i], &bus[i]);
			cpu[i].cpu.r.i = 0;
		}
		int64_t until = 0;
		for (unsigned k = 0; k < RUNS; k++) {
			until += 1 + roll(k & 1 ? 250 : RUN);  // (some boards' runs are short)
			which = 0;
			arc68kRun(&cpu[0], &bus[0], until);
			which = 1;
			while (cpu[1].clock < until) {
				arc68kRun(&cpu[1], &bus[1], cpu[1].clock + 1);
			}
			cpu[0].over = cpu[1].over;        // (how far a run came past its end: the runs' ends aren't the same)
			if (memcmp(&cpu[0], &cpu[1], sizeof(cpu[0])) || memcmp(memory[0], memory[1], sizeof(memory[0])) || asked[0] != asked[1] || port[0] != port[1]) {
				printf("w68k: program %u, run %u: not the same (clock %lld and %lld, pc %X and %X)\n", n, k, (long long) cpu[0].clock, (long long) cpu[1].clock,
					(unsigned) cpu[0].cpu.r.pc, (unsigned) cpu[1].cpu.r.pc);
				return 1;
			}
			unsigned const byte = roll(3) ? 0 : roll(256);
			int const irq = roll(3) ? 0 : (int) roll(7);
			for (unsigned i = 0; i < 2; i++) {
				toMemory(memory[i], look, byte), cpu[i].irq = irq;
			}
		}
	}
	printf("w68k: passed\n");
	return 0;
}
