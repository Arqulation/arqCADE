/* Copyright (c) Jarek Burczynski, Hiromitsu Shioya
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's sound/msm5232.cpp (GPL-2.0-or-later). */

// OKI's MSM5232: eight voices in two groups of four. A voice is a square wave in four octaves at once, or noise, and is as loud as the
// capacitor on a pin of its own is charged: a key loads that through one resistor and it runs empty through another, both slowed down by
// being switched on only a part of the time. Each octave of a group has an output, which the boards here all join.

#ifndef ARQCADE_MSM5232_H
#define ARQCADE_MSM5232_H

#include "board.h"

enum { MSM5232_SAMPLE = 40, MSM5232_VOICES = 8, MSM5232_REGS = 14 };  // the first: clocks to a sample
struct Msm5232 {                  // part of a board's state
	struct Msm5232Voice {
		uint32_t level;           // of 2^31
		uint16_t left;            // half clocks until its counter goes on
		uint8_t counter;
		uint8_t pitch;
		uint8_t noise;
		uint8_t does;             // what the capacitor does now
		uint8_t spare[2];
	} voice[MSM5232_VOICES];
	uint32_t random;
	uint8_t randomAt, changes;    // eighths of a clock's 128 until the next bit, and how often that was another than the one before
	uint8_t regs[MSM5232_REGS];   // (the first eight are the keys)
};

void msm5232Power(struct Msm5232* m);
// The next samples. loud: each group's volume, of 65536. A voice by itself in one octave comes to 1,024 each way.
void msm5232Run(struct Msm5232* m, unsigned count, const int32_t loud[2], struct ArcStream* s);
// The same for a board that has them apart, and other capacitors than of 1 microfarad: a volume, of 65536, for each output
struct Msm5232Loud {
	int32_t octaves[2][4];        // each group's, from its lowest (16') to its highest (2')
	int32_t solo[2];              // the last voice's two lowest once more (16', 8'), which sound all the time at a held note's strength
	int32_t noise;                // the noise by itself: 16,384 each way
};
void msm5232RunApart(struct Msm5232* m, unsigned nanofarads, unsigned count, const struct Msm5232Loud* loud, struct ArcStream* s);
void msm5232Write(struct Msm5232* m, unsigned at, uint8_t data);
void msm5232Loaded(struct Msm5232* m);

#endif
