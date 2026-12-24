/* Copyright (c) Bryan McPhail, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/arm/arm.cpp (BSD-3-Clause). */

// An ARM of the second generation as a board's processor: 26 address bits, its flags and mode in the program counter's register. Data East's 156 is one,
// with a coprocessor of its own that divides and counts in tens. An instruction takes as long as MAME has it.
//
// The bytes of a longword lie with the lowest first. A page is a memory's, or its address has a function. A short loop that waits for memory to
// change is passed over up to the end of the run.

#ifndef ARQCADE_CPUARM2_H
#define ARQCADE_CPUARM2_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_ARM2_PAGE = 0x1000, ARC_ARM2_TOP = 0x800000, ARC_ARM2_PAGES = ARC_ARM2_TOP / ARC_ARM2_PAGE };
struct ArcArm2Bus {
	const uint8_t* read[ARC_ARM2_PAGES];
	uint8_t* write[ARC_ARM2_PAGES];
	uint32_t (*readOther)(uint32_t address, uint32_t mask);  // address: a longword's; mask: the bytes that are wanted
	void (*writeOther)(uint32_t address, uint32_t data, uint32_t mask);
	void (*acknowledge)(void);  // it has taken an interrupt; may be NULL
};
struct ArcArm2 {                // part of a board's state
	int64_t clock;              // the cycles it has run from the frame's start
	uint32_t r[15], pc;         // as its mode sees them; the address of the next instruction
	uint32_t flags;             // the rest of register 15: N Z C V I F from bit 31 down, and the mode in the lowest two
	uint32_t bank[4][7];        // registers 8 to 14 of each mode while it isn't on
	uint32_t coprocessor[16];
	uint8_t irq, fiq;           // its two interrupt lines
	uint8_t held;               // held in reset
	uint8_t spare;
};

void arcArm2Map(struct ArcArm2Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // the last byte's address; NULL for its functions
void arcArm2Power(struct ArcArm2* p);
void arcArm2Reset(struct ArcArm2* p);
void arcArm2Run(struct ArcArm2* p, const struct ArcArm2Bus* b, int64_t until);
// While it runs, for the board's functions: its time, the instruction's address, and its run ended after this instruction
int64_t arcArm2Now(void);
uint32_t arcArm2Pc(void);
void arcArm2Stop(void);
void arcArm2Wait(int64_t cycles);  // or it does nothing for so long, interrupts or not
void arcArm2Frame(struct ArcArm2* p, int64_t cycles);
void arcArm2Loaded(struct ArcArm2* p);

#endif
