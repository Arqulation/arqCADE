/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/mips/mips3.cpp, mips3.h, mips3com.cpp, mips3fe.cpp (BSD-3-Clause). */

// IDT's R4600, a MIPS III processor of 64 bits, with its bytes in the little order: an instruction a cycle but for multiplying and dividing, its timer,
// its TLB and its floating point unit. Its caches aren't there: every program sees memory as it is.

#ifndef ARQCADE_R4600_H
#define ARQCADE_R4600_H

#include <stdbool.h>
#include <stdint.h>

enum { R4600_PAGE = 16, R4600_PAGES = 0x20000000 >> R4600_PAGE, R4600_TLB = 48 };

struct R4600 {                                         // part of a board's state
	int64_t clock;                                     // cycles from the frame's start
	int64_t timer;                                     // when Count comes to Compare; INT64_MAX for not again
	int64_t counted;                                   // when Count was 0
	uint64_t r[32], hi, lo, f[32];
	uint64_t cop0[32];
	struct R4600Entry { uint64_t high, low[2]; uint32_t mask, spare; } tlb[R4600_TLB];
	uint32_t pc, next;                                 // next: where it goes from there, which a jump before it has set
	uint32_t fcr31;
	uint8_t lines;                                     // the interrupts asked for from outside, from Cause's bit 10 on
	uint8_t linked;                                    // LL's bit
	uint8_t spare[2];
};
struct R4600Bus {                                      // by physical addresses, of which there are 512 MiB
	const uint8_t* fetch[R4600_PAGES];                 // programs
	const uint8_t* read[R4600_PAGES];
	uint8_t* write[R4600_PAGES];
	uint32_t (*readOther)(uint32_t at, uint32_t mask);  // a longword of the bus, with the bytes wanted in the mask
	void (*writeOther)(uint32_t at, uint32_t data, uint32_t mask);
};

void r4600Map(struct R4600Bus* b, uint32_t start, uint32_t end, const void* fetch, const void* read, void* write);  // end: its last byte
void r4600Power(struct R4600* p);
void r4600Run(struct R4600* p, const struct R4600Bus* b, int64_t until);
void r4600Irq(struct R4600* p, unsigned line, bool on);  // 0 to 4
// While it runs, for the board's functions: its time, its run ended after this instruction, and kept waiting
int64_t r4600Now(void);
void r4600Stop(void);
void r4600Wait(unsigned cycles);
void r4600Frame(struct R4600* p, int64_t cycles);
void r4600Loaded(struct R4600* p);

#endif
