/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Yamaha's YM2413 (OPLL), nine FM channels with instruments of its own, on Arqulators' part for it. Times are in its clocks from the frame's start.

#ifndef ARQCADE_YM2413_H
#define ARQCADE_YM2413_H

#include "board.h"

#include "opll.h"

enum { YM2413_SAMPLE = 72 };              // clocks to a sample
#define YM2413_LEVEL (128.0 / 9 / 8)      // a stream's gain for one that MAME's lists have at 1.0
struct Ym2413 {      // part of a board's state
	struct Opll fm;
	int64_t at;      // how far it has run
};

void ym2413Power(struct Ym2413* y);
void ym2413To(struct Ym2413* y, int64_t clock, struct ArcStream* s);
void ym2413Write(struct Ym2413* y, unsigned port, uint8_t data);  // after ym2413To: 0 a register's number, 1 what goes into it
void ym2413Frame(struct Ym2413* y, int64_t cycles);
void ym2413Loaded(struct Ym2413* y);

#endif
