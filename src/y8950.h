/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Yamaha's Y8950: a YM3526 with a channel of samples beside its nine of FM, on Arqulators' part for it. The samples come out of a ROM. Times are in its
// clocks from the frame's start.

#ifndef ARQCADE_Y8950_H
#define ARQCADE_Y8950_H

#include "board.h"

#include "opl.h"

enum { Y8950_SAMPLE = 72, Y8950_MEMORY = 0x40000 };  // clocks to a sample, and the bytes that it reaches: each `rom` here has all of them
struct Y8950 {       // part of a board's state
	struct Opl fm;
	int64_t at;      // how far it has run
};

void y8950Power(struct Y8950* y);
void y8950To(struct Y8950* y, const uint8_t* rom, int64_t clock, struct ArcStream* s);
void y8950Write(struct Y8950* y, const uint8_t* rom, unsigned port, uint8_t data);  // after y8950To, as the one below
uint8_t y8950Read(struct Y8950* y, const uint8_t* rom, unsigned port);
bool y8950Irq(const struct Y8950* y);
int64_t y8950Next(const struct Y8950* y);  // the first time it can ask for an interrupt, or an earlier one
void y8950Frame(struct Y8950* y, int64_t cycles);
void y8950Loaded(struct Y8950* y);

#endif
