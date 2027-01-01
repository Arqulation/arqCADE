/* Copyright (c) Juergen Buchmueller, Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/z8000/z8000.cpp (BSD-3-Clause). */

// Zilog's Z8002: 16 bits wide, with sixteen registers and the upper byte of a word first. (It has nothing of the Z80 but its maker.) Its memory is mapped
// as the 68000s' is: plain memory has its words in the host's order, and the board's functions are asked for the rest, with the bytes in a mask.

#ifndef ARQCADE_Z8002_H
#define ARQCADE_Z8002_H

#include <stdint.h>

enum { Z8002_PAGE = 11, Z8002_PAGES = 1 << (16 - Z8002_PAGE) };
struct Z8002 {                   // part of a board's state
	int64_t clock;               // the cycles it has run from the frame's start
	union {
		uint8_t b[32];
		uint16_t w[16];
		uint32_t l[8];
		uint64_t q[4];
	} r;
	uint16_t pc, fcw;            // fcw: the flags and the control bits
	uint16_t nsp, nspSegment;    // the stack pointer of the mode that it isn't in
	uint16_t psap, psapSegment;  // where the table of the interrupts' programs is
	uint16_t refresh;
	uint8_t asked;               // what waits to be taken
	uint8_t nvi, vi;             // its interrupts' lines
	uint8_t halted, held;        // held: in reset
	uint8_t spare[7];
};
struct Z8002Bus {
	const uint8_t* read[Z8002_PAGES];
	uint8_t* write[Z8002_PAGES];
	uint16_t (*readOther)(uint16_t address, uint16_t mask);              // (either may be NULL)
	void (*writeOther)(uint16_t address, uint16_t data, uint16_t mask);
	uint16_t (*in)(uint16_t port, uint16_t mask);                        // what it reads and writes with IN and OUT; NULL where there is nothing
	void (*out)(uint16_t port, uint16_t data, uint16_t mask);
};

void z8002Map(struct Z8002Bus* b, uint16_t start, uint16_t end, const void* read, void* write);
void z8002Power(struct Z8002* p);
void z8002Reset(struct Z8002* p);          // it begins at the address in its program's third word
void z8002Run(struct Z8002* p, const struct Z8002Bus* b, int64_t until);
int64_t z8002Now(void);                    // from the board's functions: the cycles up to the end of what it does, if nothing makes that longer
void z8002Stop(void);                      // ends its run after this instruction
void z8002Nvi(struct Z8002* p, int on);
void z8002Vi(struct Z8002* p, int on);
void z8002Nmi(struct Z8002* p);
void z8002Frame(struct Z8002* p, int64_t cycles);
void z8002Loaded(struct Z8002* p);

#endif
