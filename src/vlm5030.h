/* Copyright (c) Tatsuyuki Satoh, Frank Palazzolo, Couriersud, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/vlm5030.cpp, and the VLM5030's tables in its devices/sound/tms5110r.hxx (BSD-3-Clause). */

// Sanyo's VLM5030, which speaks: a pulse or a noise goes through a filter of ten stages, whose settings it reads from a ROM of its own, a frame of
// 48 bits about 40 times a second. Times are in its clocks from the frame's start.

#ifndef ARQCADE_VLM5030_H
#define ARQCADE_VLM5030_H

#include "board.h"

enum { VLM5030_CLOCKS = 440, VLM5030_STAGES = 10 };  // to a sample

struct Vlm5030 {               // part of a board's state
	int64_t at;                // how far it has run
	struct Vlm5030Frame {
		int16_t energy, pitch, k[VLM5030_STAGES];
	} old, next, target, now;  // of what it reads: the last two, where it is going, and where it is
	int32_t x[VLM5030_STAGES];
	uint32_t noise;
	uint16_t address;
	uint16_t high;             // the upper half of the next one, given beforehand; its lowest bit says that there is one
	uint8_t st, vcu, rst, busy;  // its pins
	uint8_t latch;             // what the data pins had last
	uint8_t parameter;         // how fast it speaks, and how high
	uint8_t phase, intervals, samples, pulse;
	uint8_t spare[2];
};
struct Vlm5030Rom {
	const uint8_t* data;
	uint32_t size;
};

void vlm5030Power(struct Vlm5030* v);
void vlm5030To(struct Vlm5030* v, const struct Vlm5030Rom* r, int64_t clock, struct ArcStream* s);
// After vlm5030To, as is looking at `busy`:
void vlm5030Data(struct Vlm5030* v, uint8_t data);
void vlm5030Reset(struct Vlm5030* v, bool high);
void vlm5030Vcu(struct Vlm5030* v, bool high);
void vlm5030Start(struct Vlm5030* v, const struct Vlm5030Rom* r, bool high);
void vlm5030Frame(struct Vlm5030* v, int64_t clocks);
void vlm5030Loaded(struct Vlm5030* v);

#endif
