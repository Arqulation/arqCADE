/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Yamaha's YM3812 (OPL2), the YM3526 with four waves for each of its operators to choose from, on Arqulators' part for both. Times are in
// its clocks from the frame's start.

#ifndef ARQCADE_YM3812_H
#define ARQCADE_YM3812_H

#include "board.h"

#include "opl.h"

enum { YM3812_SAMPLE = 72 };  // clocks to a sample
struct Ym3812 {      // part of a board's state
	struct Opl fm;
	int64_t at;      // how far it has run
};

void ym3812Power(struct Ym3812* y);
void ym3812To(struct Ym3812* y, int64_t clock, struct ArcStream* s);
void ym3812Write(struct Ym3812* y, unsigned port, uint8_t data);  // after ym3812To, as the one below
uint8_t ym3812Read(struct Ym3812* y, unsigned port);
bool ym3812Irq(const struct Ym3812* y);
int64_t ym3812Next(const struct Ym3812* y);  // the first time a timer can ask for an interrupt, or an earlier one
void ym3812Frame(struct Ym3812* y, int64_t cycles);
void ym3812Loaded(struct Ym3812* y);

#endif
