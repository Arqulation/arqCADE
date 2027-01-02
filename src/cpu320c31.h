/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/tms320c3x/tms320c3x.cpp, tms320c3x.h and 320c3x_ops.ipp (BSD-3-Clause). */

// Texas Instruments' TMS320C31, a signal processor of words of 32 bits with numbers of its own that have a mantissa of 32 bits and an exponent of 8. An
// instruction takes two cycles of the clock outside, and the clock here counts those pairs. What is at 808000 (its timers, its serial port and its DMA) is the
// board's to answer.

#ifndef ARQCADE_CPU320C31_H
#define ARQCADE_CPU320C31_H

#include <stdbool.h>
#include <stdint.h>

enum { C31_RAM = 0x800, C31_PAGE = 0x10000, C31_PAGES = 0x100 };
enum { C31_IOF = 24 };                       // the register with the flags outside
enum { C31_INT0, C31_INT1, C31_INT2, C31_INT3, C31_TIMER0 = 8, C31_TIMER1, C31_DMA };  // what interrupts it; the first four are lines

struct Cpu320c31 {
	int64_t clock;
	uint32_t r[32];                          // R0-7, AR0-7, DP, IR0, IR1, BK, SP, ST, IE, IF, IOF, RS, RE, RC
	int32_t exponent[8];                     // of R0-7
	uint32_t pc, ring;                       // ring: the bits of an address that go round in a buffer of BK words
	uint32_t ram[C31_RAM];                   // its own, at 809800
	uint8_t lines, delayed, pending, idle, slow, held;
	uint8_t spare[2];
};
struct Cpu320c31Bus {
	const uint32_t* read[C31_PAGES];         // by the page of 64K words; NULL: asked below
	uint32_t* write[C31_PAGES];
	uint32_t lost;                           // words below this address can't be written
	uint32_t waits;                          // a write to this address takes a hundred instructions more (a loop that waits), or 0
	uint32_t (*readOther)(uint32_t address);
	void (*writeOther)(uint32_t address, uint32_t data);
};

void cpu320c31Reset(struct Cpu320c31* c, const struct Cpu320c31Bus* b);
void cpu320c31Line(struct Cpu320c31* c, unsigned line, bool on);
static inline void cpu320c31Ask(struct Cpu320c31* c, unsigned what) {
	c->r[23] |= 1u << what;
}
void cpu320c31Run(struct Cpu320c31* c, const struct Cpu320c31Bus* b, int64_t until);
void cpu320c31Stop(struct Cpu320c31* c);     // from a read or a write: the run ends behind this instruction
uint32_t cpu320c31Read(struct Cpu320c31* c, const struct Cpu320c31Bus* b, uint32_t address);
void cpu320c31Loaded(struct Cpu320c31* c);

#endif
