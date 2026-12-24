/* Copyright (c) Aaron Giles, Frank Palazzolo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/astrocde.cpp (BSD-3-Clause). */

// The sounds of the custom input and output chip of Bally's home computer and of the arcade boards that share its chips: three square tones that count one
// clock, which a slow counter or noise can shift, and the noise by itself.

#ifndef ARQCADE_ASTROCADEIO_H
#define ARQCADE_ASTROCADEIO_H

#include "../board.h"

enum { ASTROCADE_CYCLES = 16, ASTROCADE_FULL = 60 * ASTROCADE_CYCLES };  // to a sample; and what one has at the most
struct AstrocadeSound {   // part of a board's state; times are in its clocks, from the frame's start
	int64_t at;
	int32_t sum;          // of the sample that it is in, and how much of that has gone
	uint16_t count;
	uint16_t noise, slow; // the noise's shift register, and the counter behind the vibrato
	uint8_t regs[8];
	uint8_t master, beat, counts[3], on;
	uint8_t spare[4];
};

void astrocadePower(struct AstrocadeSound* s);
void astrocadeTo(struct AstrocadeSound* s, int64_t clock, struct ArcStream* out, unsigned sides);  // sides: 1 left, 2 right, 3 both
// A write to one of its nine ports, whose number has the address lines above the first eight too: the last port is all eight registers in turn
void astrocadeWrite(struct AstrocadeSound* s, unsigned port, uint8_t data);  // after astrocadeTo
void astrocadeFrame(struct AstrocadeSound* s, int64_t clocks);
void astrocadeLoaded(struct AstrocadeSound* s);

#endif
