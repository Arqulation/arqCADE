/* Copyright (c) Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How loud it is: after MAME's sound/namco.cpp (BSD-3-Clause). */

// Namco's sound of three voices, made of simple logic: each goes through one of the eight waves in a PROM, 32 samples of four bits long. Times
// are in its steps, 32 clocks of a 3.072 MHz processor each, from the frame's start.

#ifndef ARQCADE_WSG_H
#define ARQCADE_WSG_H

#include "board.h"

enum { WSG_HERTZ = 96000, WSG_STEPS = 2, WSG_VOICES = 3, WSG_REGISTERS = 32 };  // WSG_STEPS: how many are a sample
struct Wsg {                   // part of a board's state
	int64_t at;                // how far it has run
	uint32_t phase[WSG_VOICES], pace[WSG_VOICES];  // of 20 bits: the upper five are the place in the wave
	int32_t sum;               // of the sample it is in
	uint8_t wave[WSG_VOICES], volume[WSG_VOICES];
	uint8_t on, have, spare[4];
};

void wsgPower(struct Wsg* w);
void wsgTo(struct Wsg* w, const uint8_t* waves, int64_t step, struct ArcStream* to);  // waves: the PROM's 256 numbers
// Its 32 registers of four bits, after wsgTo: each voice's phase from the lowest four bits on and its wave, then the same with the pace and
// the volume. The first voice has all twenty bits of a phase and a pace, the others the upper sixteen.
void wsgWrite(struct Wsg* w, unsigned which, uint8_t data);
void wsgOn(struct Wsg* w, bool on);
void wsgFrame(struct Wsg* w, int64_t steps);
void wsgLoaded(struct Wsg* w);

#endif
