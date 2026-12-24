/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Texas Instruments' SN76489A and SN76496 by themselves, on Arqulators' part. Times are in the chip's steps, of 16 clocks each, from the
// frame's start.

#ifndef ARQCADE_SN_H
#define ARQCADE_SN_H

#include "board.h"

#include "sn76489.h"

enum { SN_CLOCKS = 16 };       // to a step
struct Sn {                    // part of a board's state
	struct Sn76489 chip;
	int64_t at;                // how far it has run
	int64_t rest;              // the level that the capacitor after it is at
};

void snPower(struct Sn* s);
void snTo(struct Sn* s, unsigned steps, int64_t step, struct ArcStream* to);  // steps: to a sample. A channel at its loudest is 8,192
void snWrite(struct Sn* s, uint8_t data);  // after snTo
void snFrame(struct Sn* s, int64_t steps);
void snLoaded(struct Sn* s);

#endif
