/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Yamaha's YM2151 on Arqulators' part (snd/opm), as the boards with a Z80 beside it use it. Times are in its clocks from the frame's start.

#ifndef ARQCADE_YM2151_H
#define ARQCADE_YM2151_H

#include "board.h"

#include "opm.h"

enum { YM2151_SAMPLE = 64 };  // clocks to a sample
struct Ym2151 {               // part of a board's state
	struct Opm chip;
	int64_t at;               // how far it has run
};

void ym2151Power(struct Ym2151* y);
void ym2151Reset(struct Ym2151* y);  // its IC pin
void ym2151To(struct Ym2151* y, int64_t clock, struct ArcStream* s);     // its two outputs on the left and the right
void ym2151ToOne(struct Ym2151* y, int64_t clock, struct ArcStream* s);  // or both on one speaker
void ym2151Write(struct Ym2151* y, unsigned port, uint8_t data);         // after it was brought there: 0 a register's number, 1 what goes into it
uint8_t ym2151Read(const struct Ym2151* y, unsigned port, int64_t now);  // without that
bool ym2151Irq(const struct Ym2151* y, int64_t now);
int64_t ym2151Next(const struct Ym2151* y);  // when its timers next ask for an interrupt; INT64_MAX for never, or while one is asked for
unsigned ym2151Pins(const struct Ym2151* y);  // CT1 (bit 0) and CT2 (bit 1)
void ym2151Frame(struct Ym2151* y, int64_t cycles);
void ym2151Loaded(struct Ym2151* y);

#endif
