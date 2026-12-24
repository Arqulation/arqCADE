/* Copyright (c) Alex Marshall, nimitz, austere
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/ics2115.cpp (BSD-3-Clause). */

// ICS's 2115: up to 32 voices that play samples of a ROM, each with a volume that can go up or down by itself and a place between left and right,
// and two timers. It makes a sample in 32 clocks for each voice that is in use, so fewer voices make more samples a second.
// Times are in its clocks from the frame's start.

#ifndef ARQCADE_ICS2115_H
#define ARQCADE_ICS2115_H

#include "board.h"

enum { ICS2115_VOICES = 32, ICS2115_CLOCKS = 32 };
struct Ics2115Rom {
	const uint8_t* data;
	uint32_t size;
};
struct Ics2115Voice {
	uint32_t at, start, end;      // where it is, and its loop, in 1/4096 of a byte
	int32_t rest;                 // how far it was from the loop's end after its last sample
	int32_t volume, low, high;    // the volume now, and between which it goes up and down
	uint16_t pitch;               // how far it goes in a sample, in 1/1024 of a byte
	uint16_t written;             // the volume as it was last written
	uint8_t config, ramp;         // registers 0 and D, with the interrupts that wait
	uint8_t control, bank, step, pan, mode;
	uint8_t on;
};
struct Ics2115 {                  // part of a board's state
	int64_t at;                   // how far it has run
	int64_t timer[2];             // when each next asks for an interrupt, INT64_MAX for never
	struct Ics2115Voice voice[ICS2115_VOICES];
	uint32_t period[2];
	uint8_t scale[2], preset[2];
	uint8_t last;                 // the last voice in use
	uint8_t chosen, reg;          // the voice and the register that the bus sees
	uint8_t enabled, pending;     // the timers' interrupts
	uint8_t asks;
	uint8_t spare[2];
};

void ics2115Power(struct Ics2115* s);
void ics2115Reset(struct Ics2115* s);  // while the board runs
void ics2115To(struct Ics2115* s, const struct Ics2115Rom* rom, int64_t clock, struct ArcStream* out);
void ics2115Write(struct Ics2115* s, unsigned port, uint8_t data, int64_t now);  // after ics2115To, as the two below
uint8_t ics2115Read(struct Ics2115* s, unsigned port);
uint16_t ics2115ReadWord(struct Ics2115* s);  // ports 2 and 3 at once: reading some registers clears what they show
bool ics2115Irq(const struct Ics2115* s);
int64_t ics2115Next(const struct Ics2115* s);  // when it can next ask for an interrupt, or a time before that; INT64_MAX for never
static inline unsigned ics2115Each(const struct Ics2115* s) {  // the clocks to a sample
	return (s->last + 1u) * ICS2115_CLOCKS;
}
void ics2115Frame(struct Ics2115* s, int64_t cycles);
void ics2115Loaded(struct Ics2115* s);

#endif
