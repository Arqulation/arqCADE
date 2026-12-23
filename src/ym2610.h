/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * The ADPCM channels follow ymfm's model of them (Aaron Giles, BSD-3-Clause) as Geolith's C port has it (Rupert Carmichael,
 * BSD-3-Clause), from arqNEO. */

// Yamaha's YM2610: four FM channels (six in a YM2610B) and two timers of the OPN family, a PSG as General Instrument's, six channels of samples at
// one pitch and one of any pitch. Times are in its clocks from the frame's start.

#ifndef ARQCADE_YM2610_H
#define ARQCADE_YM2610_H

#include "board.h"

#include "ay8910.h"
#include "opn.h"

enum { YM2610_FM = 144, YM2610_PSG = 64 };  // clocks to a sample in each stream
struct Ym2610Rom {     // what it plays samples from: A its six channels, B the other
	const uint8_t *a, *b;
	uint32_t aSize, bSize;
};
struct Ym2610 {        // part of a board's state
	struct Opn fm;
	struct Ay8910 psg;
	int64_t fmAt, psgAt; // how far each has run
	int64_t busy;        // until when it says it is
	int64_t rest;        // the level the capacitor after the PSG is at
	struct {
		uint32_t place;
		int32_t level, step;
		uint8_t playing, nibble, byte, spare;
	} a[6];
	struct {
		uint32_t place;
		int32_t level, before, step;
		uint16_t position;
		uint8_t playing, ended, nibble, byte, spare[2];
	} b;
	uint8_t aRegister[0x30], bRegister[0x10];
	uint16_t address;
	uint8_t ends, endMask; // which channels of samples have come to their ends
	uint8_t spare[4];
};

void ym2610Power(struct Ym2610* y, bool six);  // six: it is a YM2610B
// Runs it. A PSG channel at its loudest is 16,384.
void ym2610To(struct Ym2610* y, const struct Ym2610Rom* rom, int64_t clock, struct ArcStream* fm, struct ArcStream* psg);
void ym2610Write(struct Ym2610* y, unsigned port, uint8_t data, int64_t now);  // after ym2610To, as the two below
uint8_t ym2610Read(struct Ym2610* y, unsigned port, int64_t now);
bool ym2610Irq(const struct Ym2610* y);
int64_t ym2610Next(const struct Ym2610* y);  // the first time a timer can ask for an interrupt, or an earlier one; INT64_MAX for none
void ym2610Frame(struct Ym2610* y, int64_t cycles);
void ym2610Loaded(struct Ym2610* y);

#endif
