/* Copyright (c) Luca Elia, David Haywood, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_hit.cpp (BSD-3-Clause). */

// What Kaneko's CALC1, TOYBOX and CALC3 reckon for a program: whether two boxes touch, products, and random numbers. Nobody has seen inside them:
// this is what programs were found to expect.

#ifndef ARQCADE_CALC_H
#define ARQCADE_CALC_H

#include <stdbool.h>
#include <stdint.h>

enum CalcKind { CALC1, TOYBOX, CALC3 };
struct Calc {               // part of a board's state
	uint16_t place[2][3];   // each box's, in each direction
	uint16_t size[2][3];
	uint16_t factor[2];
	uint16_t mode;          // CALC3's: what a box's place is the place of
	uint32_t random;
	uint8_t spare[2];
};
void calcPower(struct Calc* c);
uint16_t calcRead(struct Calc* c, enum CalcKind kind, unsigned word);
void calcWrite(struct Calc* c, enum CalcKind kind, unsigned word, uint16_t data);
uint16_t calcRandom(struct Calc* c);

#endif
