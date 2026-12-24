/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How loud each level is: after MAME's sound/ay8910.cpp (BSD-3-Clause). */

// A PSG by itself, on Arqulators' part: General Instrument's AY-3-8910, or Yamaha's YM2149, whose envelope has twice the steps and whose
// clock some boards have it halve. Times are in its steps, of 8 clocks each, from the frame's start.

#ifndef ARQCADE_PSG_H
#define ARQCADE_PSG_H

#include "board.h"

#include "ay8910.h"

enum { PSG_CLOCKS = 8 };       // to a step
struct Psg {                   // part of a board's state
	struct Ay8910 chip;
	int64_t at;                // how far it has run
	int64_t rest;              // the level that the capacitor after it is at
};
struct PsgWiring {
	bool yamaha;
	bool tied;                 // its three outputs are one wire, on which they pull at each other; or each goes to the mixer by itself
	uint8_t steps;             // to a sample
	uint8_t (*in)(unsigned port);              // what drives a port's pins; NULL for nothing
	void (*out)(unsigned port, uint8_t data);  // NULL for a board that takes nothing from them
};

void psgPower(struct Psg* p);
// A channel at its loudest is 32,768 when each goes by itself. Three that are tied together come to 13,000 at the most, a YM2149's to 9,000.
void psgTo(struct Psg* p, const struct PsgWiring* w, int64_t step, struct ArcStream* s);
// The same for a board with parts of its own after each output: the levels of the three (0 to 15), and for how many steps they stay. It runs
// on by a multiple of `whole` steps.
void psgLevels(struct Psg* p, unsigned whole, int64_t step, void (*take)(const uint8_t level[3], unsigned steps));
void psgAddress(struct Psg* p, uint8_t data);
void psgWrite(struct Psg* p, const struct PsgWiring* w, uint8_t data);  // after psgTo
uint8_t psgRead(struct Psg* p, const struct PsgWiring* w);
void psgFrame(struct Psg* p, int64_t steps);
void psgLoaded(struct Psg* p);

#endif
