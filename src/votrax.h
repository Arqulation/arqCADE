/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/votrax.cpp (BSD-3-Clause). */

// Votrax's SC-01 and SC-01-A of 1980, which speak: of 64 phonemes that a program names one after another, a ROM inside says how loud voice and breath are
// and where four resonances lie. The chip glides from one to the next; pulses like a voice's and noise run through a chain of filters whose resistors are
// capacitors switched by its clock, so that everything it says goes up with that.
//
// Its circuit is worked out in plain doubles with the functions of src/discrete, the same on every machine.

#ifndef ARQCADE_VOTRAX_H
#define ARQCADE_VOTRAX_H

#include <stdbool.h>
#include <stdint.h>

#include "board.h"

enum { VOTRAX_CLOCKS = 18, VOTRAX_ROM = 0x200 };  // it makes a sample in so many of its clocks

struct Votrax {                  // part of a board's state
	double past[13][3];          // of what is between its filters, the latest first
	int64_t left;                // until its next step: in clocks, times the board's base. 0: none waits
	uint64_t rest;               // of the sample that it is in, the same way
	uint32_t hertz;
	uint32_t samples;
	uint16_t noise, length;      // the noise's shift register, and how long a sixteenth of this phoneme takes
	uint16_t count;
	uint8_t sixteenths;          // how many of them have gone
	uint8_t phone, pitch;        // what it says, and the two bits that raise it
	uint8_t isGiven;             // the step that waits is that the phoneme is taken, not that it ends
	uint8_t asks;                // A/R: it wants the next
	uint8_t target[7], now[7], used[7];  // enum Trait: of the phoneme, on the way there, and what the filters are set to
	uint8_t voiceAt, closeAt;    // the sixteenths from which breath, and voice and closure, go on to the new phoneme's
	uint8_t closes, isClosed, closure;
	uint8_t isPause, wave, slow, hiss;
	uint8_t spare[5];
};

void votraxPower(struct Votrax* v, const uint8_t* rom, uint32_t hertz);  // rom: what it has inside
void votraxTo(struct Votrax* v, uint64_t ticks, uint64_t base, struct ArcStream* out);  // moves on by so many ticks, `base` of which are a second
uint64_t votraxNext(const struct Votrax* v, uint64_t base);  // the ticks until its next step, UINT64_MAX for none
void votraxSay(struct Votrax* v, uint8_t phone, uint64_t base);  // all after votraxTo
void votraxPitch(struct Votrax* v, uint8_t bits);
void votraxClock(struct Votrax* v, uint32_t hertz, uint64_t base);  // (its samples come at another rate then: arcStreamRate)
void votraxLoaded(struct Votrax* v, const uint8_t* rom);

#endif
