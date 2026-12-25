/* Copyright (c) Quench, David Graves, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/es8712.cpp (BSD-3-Clause). */

// Excellent System's ES8712: it reads a stretch of a sample ROM byte by byte, a nibble at each step of the MSM6585 that turns them into sound, and
// says when it has come to the end. Times are in the MSM6585's samples from the frame's start.

#ifndef ARQCADE_ES8712_H
#define ARQCADE_ES8712_H

#include "board.h"
#include "msm5205.h"

struct Es8712 {              // part of a board's state
	struct Msm5205 voice;
	uint32_t from, to;       // the stretch that is asked for, 20 bits each, with the last byte
	uint32_t place;          // the byte that is played
	uint8_t low;             // its second nibble comes next
	uint8_t playing;
	uint8_t ended;           // the line that says so
	uint8_t spare;
	int64_t at;              // how far it has run
};

void es8712Power(struct Es8712* e);
void es8712To(struct Es8712* e, const uint8_t* rom, uint32_t size, int64_t samples, struct ArcStream* s);  // the gain is 8 for MAME's 1.0
void es8712Reset(struct Es8712* e);                                     // after es8712To, as the ones below
void es8712Write(struct Es8712* e, unsigned at, uint8_t data);          // 0 to 2 the start, 3 to 5 the end, 6 goes
int64_t es8712Next(const struct Es8712* e);                             // when it comes to the end, INT64_MAX for never
void es8712Frame(struct Es8712* e, int64_t samples);
void es8712Loaded(struct Es8712* e);

#endif
