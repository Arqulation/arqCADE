/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k051649.cpp (BSD-3-Clause). */

// Konami's 051649, the SCC: five voices, each of which goes round 32 levels that the program gives it. The last two share theirs. Times are in its
// clocks from the frame's start.

#ifndef ARQCADE_K051649_H
#define ARQCADE_K051649_H

#include "board.h"

enum { K051649_VOICES = 5, K051649_WAVE = 32 };

struct K051649 {               // part of a board's state
	int64_t at;                // how far it has run
	struct K051649Voice {
		uint16_t period;       // clocks to a step, less one
		int16_t clock;         // of them, so far; -1: it takes its level anew
		int16_t level;         // what it puts out: a level of its wave times its volume
		uint8_t place, volume, on, spare;
	} voices[K051649_VOICES];
	int8_t waves[K051649_VOICES - 1][K051649_WAVE];
	uint8_t test;
	uint8_t spare[5];
};

void k051649Power(struct K051649* k);
void k051649To(struct K051649* k, unsigned step, int64_t clock, struct ArcStream* s);  // step: clocks to a sample, which is the mean of what they put out
// After k051649To. at: 00-7F the waves, 80-89 the periods, 8A-8E the volumes, 8F which voices are on (all of these also from 90 on), E0 a test register
void k051649Write(struct K051649* k, uint8_t at, uint8_t data);
uint8_t k051649Read(const struct K051649* k, uint8_t at);
void k051649Frame(struct K051649* k, int64_t clocks);
void k051649Loaded(struct K051649* k);

#endif
