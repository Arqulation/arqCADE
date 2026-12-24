/* Copyright (c) Aaron Giles, Couriersud, Robbbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// What is after the PSGs of Konami's sound board of 1981: for each output two capacitors that switches put to ground, .22 and .047 microfarads,
// and one amplifier for all of them. An output is a resistor to the supply that its level makes smaller.

#ifndef ARQCADE_KONAMIFILTER_H
#define ARQCADE_KONAMIFILTER_H

#include "../psg.h"

enum { KONAMI_STEPS = 4, KONAMI_PSGS = 2 };  // the PSGs' steps to a sample
struct KonamiFilter {                       // part of a board's state
	int32_t charge[KONAMI_PSGS][3][2];      // what the capacitors hold, in 2^-24 V
	int64_t after;                          // and the one after the amplifier, in 2^-38 V
	uint8_t switches[KONAMI_PSGS];          // two bits an output, the first's lowest; the larger capacitor's first
	uint8_t spare[6];
};

void konamiFilterLoad(struct KonamiFilter* k);                                         // makes its tables
void konamiFilterTo(struct KonamiFilter* k, struct Psg* p, unsigned n, int64_t step);  // runs PSG n, whose clock is 14.318 MHz / 8, up to there
void konamiFilterMix(struct KonamiFilter* k, struct ArcStream* to);                    // at a frame's end, up to which all its PSGs have run
void konamiFilterLoaded(void);

#endif
