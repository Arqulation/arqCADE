/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The PSG inside Yamaha's YM2203 and YM2610, on Arqulators' part for General Instrument's: it runs in the chip's own steps, its envelope has 32
// levels, and each sample is what it put out over 64 of the chip's clocks, or 32 on a board with a slow one.

#ifndef ARQCADE_SSG_H
#define ARQCADE_SSG_H

#include "board.h"

#include "ay8910.h"

enum { SSG_SAMPLE = 64 };  // clocks
struct Ssg {               // part of its chip's state, beside the registers
	int64_t at;            // how far it has run, in the chip's clocks
	int64_t rest[2];       // the levels that the capacitors after it are at, left and right
	int32_t sums[2];       // of the sample being made: its levels, each times its clocks
	uint8_t part;          // how many clocks of it there are
	uint8_t sample;        // of how many: SSG_SAMPLE until a board halves it, right after the chip's power
	uint8_t spare[6];
};

void ssgPower(struct Ay8910* chip, struct Ssg* s);
// Runs it, `step` clocks (a divisor of a sample's) to each of its steps. A channel at its loudest is 16,384, or `percent` of that, left and right.
void ssgTo(struct Ay8910* chip, struct Ssg* s, int64_t clock, unsigned step, const uint8_t (*percent)[2], struct ArcStream* out);
// The same on a board with parts of its own behind each channel: `through` makes one level of the three, for each sample, which nobody wants if out
// is NULL. (Whole samples only: what is left of the time waits for the next call.)
typedef int32_t SsgThrough(void* of, const int32_t level[3]);
void ssgToThrough(struct Ay8910* chip, struct Ssg* s, int64_t clock, unsigned step, SsgThrough* through, void* of, struct ArcStream* out);
void ssgWrite(struct Ay8910* chip, uint8_t n, uint8_t data);
uint8_t ssgRead(struct Ay8910* chip, uint8_t n);
void ssgLoaded(struct Ay8910* chip, struct Ssg* s);

#endif
