/* Copyright (c) Aaron Giles, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/hc55516.cpp (BSD-3-Clause), and Motorola's MC3417 data sheet. */

// Motorola's MC3417 and MC3418: a voice out of one bit a clock, which says whether it goes up or down. A capacitor holds how steeply: it is charged
// while the last three bits (four on the MC3418) were the same, and lets go otherwise.

#ifndef ARQCADE_MC3417_H
#define ARQCADE_MC3417_H

#include <stdbool.h>
#include <stdint.h>

struct Mc3417 {     // part of a board's state
	int32_t slope;  // in 2^-24
	int32_t level;
	uint8_t bits;   // the last ones, the newest lowest
	uint8_t spare[3];
};

void mc3417Power(struct Mc3417* c);
int32_t mc3417Clock(struct Mc3417* c, bool bit, bool isFour);  // with its clock's falling edge: what comes out from there on, in 16 bits
void mc3417Loaded(struct Mc3417* c);

#endif
