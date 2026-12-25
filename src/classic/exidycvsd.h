/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's exidy/exidy440_a.cpp (BSD-3-Clause). */

// The four voices of Exidy's boards of 1983 to 1989: two MC3418s and two MC3417s, which make a sound of one bit a sample, an MC6844 that brings each
// its bytes out of ROM, a steep filter behind them and two volumes for each, one a side.

#ifndef ARQCADE_EXIDYCVSD_H
#define ARQCADE_EXIDYCVSD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../board.h"

enum { CVSD_VOICES = 4, CVSD_TAPS = 57, CVSD_PAST = 64 };
struct ExidyCvsd {                   // part of a board's state
	struct ExidyVoice {
		int64_t level, slope;        // of what the bits build, in 1/2^30
		uint32_t from, total;        // where its bytes are, and how many samples they are
		uint32_t at, left;           // in the board's samples
		int32_t address, counter, firstAddress, firstCounter;  // what the MC6844 shows of it
		int16_t past[CVSD_PAST];
		uint8_t bits, control, active, bank;
		uint8_t volumes[2];
		int16_t sample;              // what comes out at the moment
	} voices[CVSD_VOICES];
	int64_t samples;                 // how many of this frame are made
	uint8_t priority, interrupt, chain, spare[5];
};

void exidyCvsdPower(struct ExidyCvsd* c);
void exidyCvsdTo(struct ExidyCvsd* c, const uint8_t* rom, size_t size, int64_t samples, struct ArcStream* out);  // bring it there first
uint8_t exidyCvsdRead(struct ExidyCvsd* c, unsigned at);
void exidyCvsdWrite(struct ExidyCvsd* c, unsigned at, uint8_t data);
void exidyCvsdFrame(struct ExidyCvsd* c, int64_t samples);
void exidyCvsdLoaded(struct ExidyCvsd* c);

#endif
