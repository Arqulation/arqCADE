/* Copyright (c) R. Belmont, superctr
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/c352.cpp (BSD-3-Clause). */

// Namco's C352: 32 voices out of a ROM, of eight bits, plain or compressed, or noise, on four outputs.

#ifndef ARQCADE_C352_H
#define ARQCADE_C352_H

#include "board.h"

enum { C352_VOICES = 32, C352_OUTPUTS = 4 };  // front left and right, rear left and right

struct C352 {                    // part of a board's state
	int64_t at;                  // how far it has run, in samples from the frame's start
	struct C352Voice {
		uint32_t place, part;
		int16_t last, before;
		uint16_t registers[8];   // the front's loudness, the rear's, the pace, the mode; bank, start, end and loop
		uint8_t loud[C352_OUTPUTS];  // where the loudness is on its way
	} voice[C352_VOICES];
	uint16_t noise, control;
	uint8_t spare[4];
};

void c352Power(struct C352* c);
// Before anything is written or read. rear may be NULL
void c352To(struct C352* c, const uint8_t* rom, uint32_t size, int64_t sample, struct ArcStream* front, struct ArcStream* rear);
uint16_t c352Read(const struct C352* c, unsigned word);
void c352Write(struct C352* c, unsigned word, uint16_t data, uint16_t mask);
void c352Frame(struct C352* c, int64_t samples);
void c352Loaded(struct C352* c);

#endif
