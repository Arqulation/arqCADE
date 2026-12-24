/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// National Semiconductor's MM54104, the Digitalker: it speaks words out of a ROM, each a list of segments. A segment is up to 16 waves of 128 samples,
// of a voice (of which a quarter is kept, for the rest mirrors it) or of noise, or a silence. How fast a wave is played makes its pitch.

#ifndef ARQCADE_DIGITALKER_H
#define ARQCADE_DIGITALKER_H

#include "board.h"

enum { DIGITALKER_CLOCKS = 4, DIGITALKER_STEPS = 16, DIGITALKER_WAVE = 128 };  // its time goes in fours of its clock; so many of them to a sample

struct Digitalker {              // part of a board's state
	int64_t at;                  // from the frame's start
	int32_t silence;             // how much longer it says nothing
	int32_t sum;                 // of the sample that is being made
	int16_t wave[DIGITALKER_WAVE];
	uint16_t list, data;         // where the next segment and this one's waves are
	uint8_t mode, waves, times;  // this one's kind, how many waves it has and how often they are repeated
	uint8_t wave1, time;         // where in it we are
	uint8_t ending;              // this was the last one, or the silence behind it
	uint8_t pitch, last;         // how long a sample lasts; and the pitch that the wave before ended with
	uint8_t bits;                // the code before this one, in noise
	uint8_t place, wait;         // in the wave, and in its sample
	uint8_t command, lines;      // its pins
	uint8_t done;                // INTR
	uint8_t filled;              // how much of that sample there is
	uint8_t spare[5];
};

void digitalkerPower(struct Digitalker* d);
void digitalkerTo(struct Digitalker* d, const uint8_t* rom, uint32_t size, int64_t until, struct ArcStream* s);  // before anything is written or read
void digitalkerData(struct Digitalker* d, uint8_t data);
void digitalkerLines(struct Digitalker* d, const uint8_t* rom, uint32_t size, uint8_t lines);  // CS, CMS, WR from the lowest bit on
void digitalkerFrame(struct Digitalker* d, int64_t passed);
void digitalkerLoaded(struct Digitalker* d);

#endif
