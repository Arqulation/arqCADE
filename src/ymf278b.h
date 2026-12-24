/* Copyright (c) 2021 Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After ymfm's ymfm_opl.cpp and ymfm_pcm.cpp (BSD-3-Clause). */

// Yamaha's YMF278B (OPL4): a YMF262 (ymf262.h), and 24 voices that play samples of 8, 12 or 16 bits from a memory of 4 MB, each with an envelope,
// a pitch, a volume, a place from left to right, vibrato and tremolo. It puts out 44,100 pairs of samples a second at its usual clock of
// 33.8688 MHz. Times are in its clocks from the frame's start.

#ifndef ARQCADE_YMF278B_H
#define ARQCADE_YMF278B_H

#include "ymf262.h"

enum { YMF278B_SAMPLE = 768, YMF278B_VOICES = 24 };  // clocks to a sample
struct Ymf278bRom {
	const uint8_t* data;
	uint32_t size;
	const uint8_t* banks;              // on a board that has more than the chip can reach: which 1 MiB each quarter of its 4 MiB is. Or NULL
};
struct Ymf278bVoice {
	uint32_t start;                    // of its samples
	uint32_t loop, end;                // counted from there, in 1/65536 of a sample
	uint32_t place, next;              // where it is now, and at the next sample put out
	uint32_t wobble;                   // vibrato's and tremolo's clock, 18 bits to a turn
	uint32_t level;                    // the volume that it is on its way to, or at: 0 loudest to 127, in 1/1024
	uint16_t envelope;                 // 0 loudest to 1023, 3/32 dB each
	uint8_t state;                     // enum Ymf278bState (ymf278b.c)
	uint8_t kind;                      // the samples': 0 for 8 bits, 1 for 12, 2 for 16
	uint8_t key, asks;                 // held; and what is asked for at the next sample: bit 0 on, bit 1 on or off
	uint8_t changed;                   // what follows is to be worked out anew from the registers
	// Worked out from the registers
	uint8_t rates[5];                  // each state's, 0 to 63
	uint16_t sustain, left, right;     // the level it is held at, and what is added for each side, in the envelope's steps
	uint8_t wobbleStep, tremolo, vibrato;
	uint8_t spare[3];
	uint32_t step;
};
struct Ymf278b {                       // part of a board's state
	struct Ymf262 fm;
	struct Ymf278bVoice voice[YMF278B_VOICES];
	int64_t at;                        // how far it has run
	int64_t busy;                      // until when it says that it is
	uint32_t clock;                    // the envelopes' counter
	uint16_t address;
	uint8_t part;                      // of a sample of the FM half that goes by between two of this one's
	uint8_t loading;                   // samples until the last voice given a wave has it
	uint8_t showsKind;                 // the next status read tells what chip it is
	uint8_t spare[7];
	uint8_t regs[0x100];
};

void ymf278bPower(struct Ymf278b* y);
// all: with the four outputs that boards seldom connect
void ymf278bTo(struct Ymf278b* y, const struct Ymf278bRom* rom, int64_t clock, struct ArcStream* s, bool all);
void ymf278bWrite(struct Ymf278b* y, const struct Ymf278bRom* rom, unsigned port, uint8_t data, int64_t now);  // after ymf278bTo, as the one below
uint8_t ymf278bRead(struct Ymf278b* y, const struct Ymf278bRom* rom, unsigned port, int64_t now);
static inline bool ymf278bIrq(const struct Ymf278b* y) {
	return ymf262Irq(&y->fm);
}
static inline int64_t ymf278bNext(const struct Ymf278b* y) {  // when a timer overflows next, INT64_MAX for never
	return ymf262Next(&y->fm);
}
void ymf278bFrame(struct Ymf278b* y, int64_t cycles);
void ymf278bLoaded(struct Ymf278b* y);

#endif
