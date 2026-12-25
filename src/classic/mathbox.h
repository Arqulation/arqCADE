/* Copyright (c) Eric Smith
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/mathbox.cpp (BSD-3-Clause). */

// Atari's math box: four bit slices with a program of their own, which turn and divide for a 6502. It is through at once here, as it is in MAME.

#ifndef ARQCADE_MATHBOX_H
#define ARQCADE_MATHBOX_H

#include <stdbool.h>
#include <stdint.h>

struct MathBox {              // part of a board's state
	int16_t r[16];
	int16_t result, spare[3];
};

void mathBoxReset(struct MathBox* m);
void mathBoxGo(struct MathBox* m, unsigned what, uint8_t data);  // what: one of 32

#endif
