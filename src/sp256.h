/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// General Instrument's SP0256 speech chip by itself, on Arqulators' part. Times are in its samples, of 312 clocks each, from the frame's start.

#ifndef ARQCADE_SP256_H
#define ARQCADE_SP256_H

#include "board.h"

#include "sp0256.h"

struct Sp256 {                 // part of a board's state
	struct Sp0256 chip;
	int64_t at;                // how far it has run
};

void sp256Power(struct Sp256* s);
// rom: 64 KiB, with the chip's own 2 KiB at 1000. As MAME has its 14 bits, on a scale of 32,768
void sp256To(struct Sp256* s, const uint8_t* rom, int64_t sample, struct ArcStream* to);
void sp256Address(struct Sp256* s, uint8_t data);  // after sp256To; lost while the last one waits
// Runs on until it has taken the address that waits (its LRQ line then asks for the next), or to that sample: whether it has. Nothing that a
// program can do before then makes a difference to it.
bool sp256Takes(struct Sp256* s, const uint8_t* rom, int64_t sample, struct ArcStream* to);
void sp256Frame(struct Sp256* s, int64_t samples);
void sp256Loaded(struct Sp256* s);

#endif
