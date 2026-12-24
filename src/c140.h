/* Copyright (c) R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/c140.cpp (BSD-3-Clause). */

// Namco's C140, which plays 24 voices of 12 bits or of eight compressed ones out of a ROM, and the C219, a later one with 16 voices of eight bits out of
// a processor's memory, one of them noise where it is asked to be. Both have a timer.

#ifndef ARQCADE_C140_H
#define ARQCADE_C140_H

#include "board.h"

enum { C140_VOICES = 24, C219_VOICES = 16, C140_REGISTERS = 0x200, C140_CLOCKS = 128 };  // clocks of its 2.73 MHz to a sample, as MAME's boards give it

struct C140 {                    // part of a board's state
	int64_t at;                  // how far it has run, in samples from the frame's start
	int64_t rings;               // when its timer does, in the board's units
	struct C140Voice {
		int32_t place;           // in its sample
		uint32_t start, end, loop;
		int32_t last, before;    // the two steps that it goes between
		uint16_t part;           // how far between them
		uint8_t on, mode, bank;
		uint8_t spare;
	} voice[C140_VOICES];
	uint8_t registers[C140_REGISTERS];
	uint16_t noise;              // the C219's
	uint8_t irq;
	uint8_t spare[5];
};
struct C140Wiring {
	bool isC219;
	uint16_t (*read)(uint32_t at);  // a word of the C140's ROM; or a byte of what the C219 sees
	uint32_t second, rate;       // the board's units of time in a second, and the samples, of which the C140's timer counts two at a time
	bool crossed;                // its left output goes to the right side, and the other way round
};

void c140Power(struct C140* c);
void c140To(struct C140* c, const struct C140Wiring* w, int64_t sample, struct ArcStream* to);  // before anything is written or read
uint8_t c140Read(const struct C140* c, const struct C140Wiring* w, unsigned which);
void c140Write(struct C140* c, const struct C140Wiring* w, unsigned which, uint8_t data, int64_t now);  // now: in the board's units
int64_t c140Next(const struct C140* c);        // when its timer asks for an interrupt; INT64_MAX for never
bool c140Asks(struct C140* c, int64_t now);    // whether one is asked for by then
void c140Frame(struct C140* c, int64_t samples, int64_t units);
void c140Loaded(struct C140* c);

#endif
