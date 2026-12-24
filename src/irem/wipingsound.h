/* Copyright (c) Allard van der Bas
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/wiping_a.cpp (BSD-3-Clause). */

// The custom sound chip of Nichibutsu's wiping and Wood Place's clshroad: eight voices, each of which either repeats one of sixteen waves of 32 steps of four
// bits, or plays a sample, two steps to a byte, up to a byte of FF

#ifndef ARQCADE_WIPINGSOUND_H
#define ARQCADE_WIPINGSOUND_H

#include "../board.h"

enum { WIPING_VOICES = 8 };
struct WipingVoice {
	uint32_t at;             // its place in the wave or the sample: 2^15 to a step
	uint16_t frequency;
	uint16_t from;           // where that starts in the ROM
	uint8_t volume;
	uint8_t sampled, plays;  // it has a sample rather than a wave, and that hasn't ended
	uint8_t spare;
};
struct WipingSound {         // part of a board's state
	struct WipingVoice voices[WIPING_VOICES];
	int64_t at;              // how many samples it has made in this frame
	uint8_t registers[2][WIPING_VOICES * 8];
};

void wipingSoundPower(struct WipingSound* w);
void wipingSoundTo(struct WipingSound* w, int64_t sample, const struct ArcMemory* rom, struct ArcStream* s);
void wipingSoundWrite(struct WipingSound* w, unsigned at, uint8_t data);  // of its 16 KiB; after wipingSoundTo
void wipingSoundFrame(struct WipingSound* w, int64_t samples);
void wipingSoundLoaded(struct WipingSound* w);

// Its boards' text: a map of 32 rows of 32 letters, whose first two rows and last two, where the picture isn't, stand upright beside it as two columns more
// on either side
static inline unsigned wideCell(unsigned column, unsigned row) {
	return column < 2 ? (column + 30) * 32 + row : column >= 34 ? (column - 34) * 32 + row : row * 32 + column - 2;
}

#endif
