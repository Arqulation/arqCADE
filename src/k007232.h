/* Copyright (c) Nicola Salmoria, Hiromitsu Shioya
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k007232.cpp (BSD-3-Clause). */

// Konami's 007232: two voices that play samples of 7 bits from a ROM of 128 KB, whose upper address lines a board can switch for each voice.
// Eight pins that a register sets are mostly wired to the volume of the two outputs. Times are in the chip's clocks from the frame's start.

#ifndef ARQCADE_K007232_H
#define ARQCADE_K007232_H

#include "board.h"

enum { K007232_CLOCKS = 128, K007232_REGISTERS = 14, K007232_PINS = 12 };  // to a sample; the register that sets the eight pins

struct K007232 {           // part of a board's state
	int64_t at;            // how far it has run
	struct K007232Voice {
		uint32_t address, start, bank;
		int32_t counter;
		uint16_t step;
		uint8_t playing, spare;
		uint8_t volume[2];  // on each of the two outputs, up to 255
		uint8_t spare2[2];
	} voices[2];
	uint8_t registers[K007232_REGISTERS];
	uint8_t spare[2];
};
struct K007232Wiring {
	const uint8_t* rom;
	uint32_t size;               // a power of two
	void (*port)(uint8_t data);  // the eight pins; may be NULL
	bool tied;                   // both outputs go to one amplifier
};

void k007232Power(struct K007232* k);
// Runs it up to a time. A voice at its loudest is 32,640 on an output.
void k007232To(struct K007232* k, const struct K007232Wiring* w, int64_t clock, struct ArcStream* s);
// After k007232To, as all of the following
void k007232Write(struct K007232* k, const struct K007232Wiring* w, unsigned n, uint8_t data);
uint8_t k007232Read(struct K007232* k, const struct K007232Wiring* w, unsigned n);
void k007232Volume(struct K007232* k, unsigned voice, uint8_t first, uint8_t second);
void k007232Banks(struct K007232* k, unsigned first, unsigned second);  // of 128 KB
void k007232Frame(struct K007232* k, int64_t clocks);
void k007232Loaded(struct K007232* k);

#endif
