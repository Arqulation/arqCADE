/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A DAC that a program works by itself: what it writes there is heard until it writes again. Times are in steps of the board's choosing,
// from the frame's start; a sample is the mean of a number of them.

#ifndef ARQCADE_DAC_H
#define ARQCADE_DAC_H

#include "board.h"

struct ArcDac {                // part of a board's state
	int64_t at;                // how far it has got
	int64_t sum[2], rest[2];   // of the sample it is in, and the level that the capacitor after it is at: left and right
	int16_t level[2];
	uint16_t have;             // steps of that sample
	uint8_t slow;              // how long the capacitor takes, in samples: 2 to the power of this. As good as nothing is lost by it unless a board
	                           // sets this lower
	uint8_t spare;
};

void arcDacPower(struct ArcDac* d);
void arcDacTo(struct ArcDac* d, unsigned steps, int64_t step, struct ArcStream* to);  // steps: to a sample
void arcDacWrite(struct ArcDac* d, uint8_t level);  // one of eight bits, whose middle is 128; after arcDacTo
void arcDacLevels(struct ArcDac* d, int16_t left, int16_t right);  // the same for a finer one, whose middle is 0
void arcDacFrame(struct ArcDac* d, int64_t steps);
void arcDacLoaded(struct ArcDac* d, unsigned steps);

#endif
