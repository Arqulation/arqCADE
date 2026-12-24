/* Copyright (c) Olivier Galibert, R. Belmont, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/ymz770.cpp and devices/sound/mpeg_audio.cpp (BSD-3-Clause). */

// Yamaha's YMZ770 (AMMS-A, eight voices) and YMZ774 (AMMS2C, sixteen): they play phrases of a ROM that are packed as MPEG audio's layer 2 is, in blocks of up
// to 1,152 samples, and lists of register writes from the same ROM. Volumes and places are taken over when a block begins.
// All sums are of integers, so that every machine makes the same samples.

#ifndef ARQCADE_YMZ770_H
#define ARQCADE_YMZ770_H

#include "board.h"

enum { YMZ770_SAMPLE = 1024, YMZ774_SAMPLE = 512 };  // clocks to a sample
enum { YMZ770_VOICES = 16, YMZ770_LISTS = 8, YMZ770_BANDS = 32, YMZ770_STEP = 32 };
#define YMZ770_GAIN 1.0
struct Ymz770Rom {
	const uint8_t* data;
	uint32_t size;
	bool second;                  // a YMZ774
};
struct Ymz770Levels {
	uint8_t pan, target, delay, volume;
};
struct Ymz770Voice {
	int32_t history[16][YMZ770_BANDS];  // the sums of the last 16 steps, 1.0 = 1 << 24
	int32_t band[3][YMZ770_BANDS];      // the bands' samples for three steps
	int32_t volume;               // the volume now, 1.0 = 128 << 17
	uint32_t at;                  // the next bit of its phrase
	int16_t out[YMZ770_STEP];     // the samples of the step that plays
	uint8_t kind[YMZ770_BANDS], factor[3][YMZ770_BANDS];  // how each band's samples are packed, and their size in each third of the block
	struct Ymz770Levels now, next;
	uint16_t phrase;
	uint8_t newest;               // the last step's row of the history
	uint8_t step, steps, sample;  // where it is: the step that comes next, how many the block has, and the sample of the one that plays
	uint8_t table;                // how the phrase's bands are packed, by the ROM's list of phrases
	uint8_t loop, starts, playing, paused, last;
	uint8_t spare[2];
};
struct Ymz770List {
	uint32_t at, wait;
	uint16_t number, timer, stops;
	uint8_t loop, bank, playing, paused;
	uint8_t spare[2];
};
struct Ymz770Chain {              // the YMZ774's lists of lists
	uint32_t at;
	uint8_t number, loop, playing, waits;
};
struct Ymz770 {                   // part of a board's state
	int64_t at;                   // how far it has run
	struct Ymz770Voice voice[YMZ770_VOICES];
	struct Ymz770List list[YMZ770_LISTS];
	struct Ymz770Chain chain[YMZ770_LISTS];
	uint8_t reg, mute, volume, boost, limit, bank;
	uint8_t spare[2];
};

void ymz770Power(struct Ymz770* y);
void ymz770To(struct Ymz770* y, const struct Ymz770Rom* rom, int64_t clock, struct ArcStream* out);
void ymz770Write(struct Ymz770* y, const struct Ymz770Rom* rom, unsigned port, uint8_t data);  // after ymz770To, as the one below
uint8_t ymz770Read(const struct Ymz770* y, unsigned port);                                    // (the YMZ774 only)
static inline void ymz770Frame(struct Ymz770* y, int64_t cycles) {
	y->at -= cycles;
}
void ymz770Loaded(struct Ymz770* y);

#endif
