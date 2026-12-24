/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k005289.cpp (BSD-3-Clause). */

// Konami's 005289: two voices, each of which goes round 32 levels in a PROM of 256 numbers of four bits that is its own. Which 32 of them, and how
// loud, comes over eight pins that a board wires to something else. Times are in its clocks from the frame's start.

#ifndef ARQCADE_K005289_H
#define ARQCADE_K005289_H

#include "board.h"

enum { K005289_VOICES = 2, K005289_PROM = 0x100 };

struct K005289 {               // part of a board's state
	int64_t at;                // how far it has run
	struct K005289Voice {
		uint16_t latch, period;  // clocks to a step, less one: what the program has put there last, and what is in use
		int16_t clock;         // those that are left of the present step
		uint8_t place, wave, volume, spare;
	} voices[K005289_VOICES];
	uint8_t spare[4];
};

void k005289Power(struct K005289* k);
void k005289To(struct K005289* k, const uint8_t* proms, unsigned step, int64_t clock, struct ArcStream* s);  // step: clocks to a sample
// After k005289To:
void k005289Latch(struct K005289* k, unsigned voice, unsigned address);  // LD1 and LD2, which take the twelve address lines
void k005289Take(struct K005289* k, unsigned voice);                     // TG1 and TG2
void k005289Pins(struct K005289* k, unsigned voice, uint8_t data);       // the wave on the upper three, the volume on the lower four
void k005289Frame(struct K005289* k, int64_t clocks);
void k005289Loaded(struct K005289* k);

#endif
