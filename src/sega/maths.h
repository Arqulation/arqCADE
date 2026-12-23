/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic16_m.cpp (BSD-3-Clause). */

// The three chips that do sums for the 68000s of Sega's X and Y Boards: the 315-5248 multiplies, the 315-5249 divides, and
// the 315-5250 compares, counts lines for an interrupt and passes a byte to the sound side. Each is part of a board's state.

#ifndef ARQCADE_SEGAMATHS_H
#define ARQCADE_SEGAMATHS_H

#include <stdbool.h>
#include <stdint.h>

struct S5248 {
	uint16_t reg[2];
};
struct S5249 {
	uint16_t reg[8];
};
struct S5250 {
	uint16_t reg[16];
	uint16_t counter;
	uint8_t bit;
	uint8_t clock;   // its counter's clock line
	uint8_t irq;     // it asks the 68000 for an interrupt
	uint8_t spare[3];
};

// n: which word
uint16_t s5248Read(const struct S5248* c, unsigned n);
void s5248Write(struct S5248* c, unsigned n, uint16_t data, uint16_t mask);
uint16_t s5249Read(const struct S5249* c, unsigned n);
void s5249Write(struct S5249* c, unsigned n, uint16_t data, uint16_t mask);
uint16_t s5250Read(struct S5250* c, unsigned n);                              // may end the interrupt
bool s5250Write(struct S5250* c, unsigned n, uint16_t data, uint16_t mask);   // the same; true for a byte to the sound side, in reg[11]
void s5250Clock(struct S5250* c, bool line);                                  // may ask for it

#endif
