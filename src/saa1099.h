/* Copyright (c) Juergen Buchmueller, Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/saa1099.cpp (BSD-3-Clause). */

// Philips' SAA1099: six square waves, two noises and two envelopes, with a volume of its own for each channel on either side.

#ifndef ARQCADE_SAA1099_H
#define ARQCADE_SAA1099_H

#include "board.h"

enum { SAA1099_SAMPLE = 256, SAA1099_CHANNELS = 6 };  // (clocks)
struct Saa1099 {                  // part of a board's state
	int64_t at;                   // the samples it has made since the frame's start
	struct {
		int32_t left;             // clocks to the end of this half of the wave
		uint8_t high, spare[3];
	} tone[SAA1099_CHANNELS];
	struct {
		int32_t left;
		uint32_t bits;
	} noise[2];
	uint8_t regs[32], select;
	uint8_t step[2], volume[2][2];  // of the envelopes, one for three channels each: left and right, 16 for as loud as the channel is
	uint8_t spare;
};

void saa1099Power(struct Saa1099* s);
// All six channels at their loudest come to 184,290 on a side. `joined`: both sides are on one wire, and each is given the sum.
void saa1099To(struct Saa1099* s, int64_t samples, bool joined, struct ArcStream* to);
void saa1099Write(struct Saa1099* s, unsigned port, uint8_t data);  // 1: which register; 0: what goes into it; after saa1099To
void saa1099Frame(struct Saa1099* s, int64_t samples);
void saa1099Loaded(struct Saa1099* s);

#endif
