/* Copyright (c) Andrew Gardner
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/okim9810.cpp and okiadpcm.cpp (BSD-3-Clause; the latter by Andrew Gardner, Aaron Giles). */

// OKI's MSM9810: eight voices out of up to 16 MB of samples, in two kinds of ADPCM or plain, each at a rate and a place between left and right of its own.
// Its silences (MUON) and its non-linear samples aren't known, nor are they here.

#ifndef ARQCADE_MSM9810_H
#define ARQCADE_MSM9810_H

#include "board.h"

enum { MSM9810_VOICES = 8, MSM9810_STEP = 32 };  // a sample of its sound each so many of its clocks
#define MSM9810_LEVEL (1.0 / 8)                    // for arcStreamSet: its full scale is 32768 * 8

struct Msm9810Voice {
	uint32_t at, count, sample, part;     // samples: where, how many, which one, and clocks since it
	uint32_t list;                        // phrases that follow one another: where they are told of,
	int32_t left, wait;                   // how many bytes of that are left, and a pause (in steps)
	int32_t from, to;                     // between these two the sound goes
	int16_t signal;
	uint8_t step;
	uint8_t kind, rate, state, volume, sideLeft, sideRight;
	bool playing, loops;
	uint8_t spare[1];
};
struct Msm9810 {                              // part of a board's state
	int64_t made;                         // steps, as msm9810To counts
	struct Msm9810Voice voice[MSM9810_VOICES];
	uint8_t data, volume, filter;
	uint8_t direct[7], directs;           // a place that the program gives itself
	uint8_t spare[5];
};
struct Msm9810Rom {
	const uint8_t* data;
	uint32_t size;
};

void msm9810Power(struct Msm9810* m);
void msm9810To(struct Msm9810* m, const struct Msm9810Rom* rom, int64_t steps, struct ArcStream* out);
uint8_t msm9810Read(const struct Msm9810* m);  // a bit for each voice that rests. These three after msm9810To
void msm9810Data(struct Msm9810* m, uint8_t data);
void msm9810Command(struct Msm9810* m, const struct Msm9810Rom* rom, uint8_t data);
void msm9810Frame(struct Msm9810* m, int64_t steps);
void msm9810Loaded(struct Msm9810* m);

#endif
