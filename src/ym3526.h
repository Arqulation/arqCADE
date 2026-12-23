/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Yamaha's YM3526 (OPL), nine FM channels and two timers, on Arqulators' part for it. Times are in its clocks from the frame's start.

#ifndef ARQCADE_YM3526_H
#define ARQCADE_YM3526_H

#include "board.h"

#include "opl.h"

enum { YM3526_SAMPLE = 72 };  // clocks to a sample
struct Ym3526 {      // part of a board's state
	struct Opl fm;
	int64_t at;      // how far it has run
};

void ym3526Power(struct Ym3526* y);
void ym3526To(struct Ym3526* y, int64_t clock, struct ArcStream* s);
void ym3526Write(struct Ym3526* y, unsigned port, uint8_t data);  // after ym3526To, as the one below
uint8_t ym3526Read(struct Ym3526* y, unsigned port);
bool ym3526Irq(const struct Ym3526* y);
int64_t ym3526Next(const struct Ym3526* y);  // the first time a timer can ask for an interrupt, or an earlier one
void ym3526Frame(struct Ym3526* y, int64_t cycles);
void ym3526Loaded(struct Ym3526* y);

#endif
