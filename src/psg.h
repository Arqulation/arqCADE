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
	const int32_t* levels;     // of psgLevelsAt, for outputs by themselves with another resistor behind them than the usual; or NULL
	uint32_t ohms;             // of the resistor from each output to ground: 0 for the 1,000 that most boards have
};

void psgPower(struct Psg* p);
// A channel at its loudest is 32,768 when each goes by itself. Three that are tied together come to 13,000 at the most, a YM2149's to 9,000.
void psgTo(struct Psg* p, const struct PsgWiring* w, int64_t step, struct ArcStream* s);
// The same for a board with parts of its own behind each channel: it is given the three levels of each sample, and gives back what is heard of
// them (which nobody wants if s is NULL).
typedef int32_t PsgThrough(void* of, const int32_t level[3]);
void psgToThrough(struct Psg* p, const struct PsgWiring* w, int64_t step, struct ArcStream* s, PsgThrough* through, void* of);
// How high each of its levels is, 32,768 being the supply, on an output by itself with so many ohms to ground (1,000 is usual)
void psgLevelsAt(int32_t levels[32], bool yamaha, uint32_t ohms);
// The same for an AY-3-8910 by the curves of the transistors behind its outputs, as MAME has them where a circuit follows. (Its loudest is lower.)
void psgCurveAt(int32_t levels[32], uint32_t ohms);
// The same for a board with parts of its own after each output: the levels of the three (0 to 15), and for how many steps they stay. It runs
// on by a multiple of `whole` steps.
void psgLevels(struct Psg* p, unsigned whole, int64_t step, void (*take)(const uint8_t level[3], unsigned steps));
void psgAddress(struct Psg* p, uint8_t data);
void psgWrite(struct Psg* p, const struct PsgWiring* w, uint8_t data);  // after psgTo
uint8_t psgRead(struct Psg* p, const struct PsgWiring* w);
void psgFrame(struct Psg* p, int64_t steps);
void psgLoaded(struct Psg* p);

#endif
