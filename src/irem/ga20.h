/* Copyright (c) Acho A. Tang, R. Belmont, Valley Bell
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/iremga20.cpp (BSD-3-Clause). */

// Irem's GA20: four channels that play samples of eight bits out of a ROM, each at a pitch and a volume of its own, until a byte of 0

#ifndef ARQCADE_GA20_H
#define ARQCADE_GA20_H

#include "../board.h"

enum { GA20_STEP = 4, GA20_SAMPLE = 64 };  // clocks from one look at the channels to the next; and to a sample of the stream, which is their mean
struct Ga20Channel {
	uint32_t at;        // the address of the byte that is heard
	uint16_t left;      // counts down to rate from 256, and then comes the next byte
	uint8_t rate, volume, plays;
	uint8_t spare[3];
};
struct Ga20 {           // part of a board's state
	struct Ga20Channel channels[4];
	int64_t at;         // how far it has got, in its clocks from the frame's start
	int64_t sum;        // of the sample that it is in, and the steps of that
	uint32_t have;
	uint8_t registers[32];
	uint8_t spare[4];
};

void ga20Power(struct Ga20* g);
void ga20To(struct Ga20* g, int64_t clock, const struct ArcMemory* rom, struct ArcStream* s);
void ga20Write(struct Ga20* g, unsigned at, uint8_t data);  // after ga20To, as the next
uint8_t ga20Read(const struct Ga20* g, unsigned at);
void ga20Frame(struct Ga20* g, int64_t clocks);
void ga20Loaded(struct Ga20* g);

#endif
