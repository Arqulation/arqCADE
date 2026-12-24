/* Copyright (c) Nathan Woods
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/m6809/konami.cpp and konami.lst (BSD-3-Clause). */

// Konami's own 8-bit processors 052001, 052526 and 053248: a 6809's registers, stacks and interrupts, with opcodes and postbytes in another
// order, and more of them (multiplying and dividing 16 bits, moving and filling blocks, shifts by a count). Eight pins, which an instruction
// sets, choose the bank of the program's ROM on most boards.
//
// Nobody has measured its instructions: each access is a cycle here, with what MAME adds for the rest.

#ifndef ARQCADE_CPUKONAMI_H
#define ARQCADE_CPUKONAMI_H

#include "cpu6809.h"

struct ArcKonamiBus {
	struct Arc6809Bus memory;     // (its opcodes[] aren't looked at)
	void (*lines)(uint8_t data);  // the eight pins
};

// The registers are those of a struct Arc6809, whose functions arc6809Nmi, arc6809Ask and arc6809Loaded serve here too
void arcKonamiPower(struct Arc6809* p, const struct ArcKonamiBus* b);
void arcKonamiReset(struct Arc6809* p, const struct ArcKonamiBus* b);
void arcKonamiRun(struct Arc6809* p, const struct ArcKonamiBus* b, int64_t until);  // (may not be called from its own bus)
unsigned arcKonamiInto(void);  // for a board's functions, which it calls: how many cycles of the instruction have passed, that of the access included

#endif
