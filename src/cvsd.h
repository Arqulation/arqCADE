/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Harris's HC-55516: a voice out of one bit a clock, which says whether it goes up or down. How steeply follows from whether the last three bits
// were the same.

#ifndef ARQCADE_CVSD_H
#define ARQCADE_CVSD_H

#include <stdbool.h>
#include <stdint.h>

struct ArcCvsd {     // part of a board's state
	int16_t level;   // ten bits
	uint16_t slope;  // twelve
	uint8_t bits;    // the last ones, the newest lowest
	uint8_t bit;     // what is at its input
	uint8_t quiet;   // its FZ pin is low: it takes no bits, but goes up and down by itself
	uint8_t spare;
};

void arcCvsdPower(struct ArcCvsd* c);
// The two halves of its clock. Both give what comes out from there on, in 16 bits.
int32_t arcCvsdRise(struct ArcCvsd* c, bool bit);
int32_t arcCvsdFall(struct ArcCvsd* c);
void arcCvsdLoaded(struct ArcCvsd* c);

#endif
