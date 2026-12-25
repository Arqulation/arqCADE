/* Copyright (c) Manuel Abadia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/gaelco.cpp (BSD-3-Clause). */

// The sound in Gaelco's own chips, the GAE1 and the CG-1V: seven voices that play eight-bit samples out of the ROM that also holds the tiles, from
// their last byte to their first. Each voice has two pieces of eight bytes of registers and goes from one to the other, which is how a game feeds it.

#ifndef ARQCADE_GAE1_H
#define ARQCADE_GAE1_H

#include "board.h"

enum { GAE1_VOICES = 7, GAE1_REGS = GAE1_VOICES * 8, GAE1_SAMPLE = 128 };  // (clocks)
struct Gae1Rom {
	const uint8_t* data;
	uint32_t size, bank[4];
};
struct Gae1 {                     // part of a board's state
	int64_t at;                   // the samples it has made since the frame's start
	uint16_t regs[GAE1_REGS];     // of a piece: nothing, bank and kind and volumes, end, length (which it counts down)
	struct Gae1Voice {
		uint8_t on, loops, piece, spare;
	} voice[GAE1_VOICES];
	uint8_t spare[4];
};

void gae1Power(struct Gae1* g);
void gae1To(struct Gae1* g, const struct Gae1Rom* rom, int64_t samples, struct ArcStream* s);
// After gae1To; to read a register is to look at it.
void gae1Write(struct Gae1* g, unsigned n, uint16_t data, uint16_t mask);
void gae1Frame(struct Gae1* g, int64_t samples);
void gae1Loaded(struct Gae1* g);

#endif
