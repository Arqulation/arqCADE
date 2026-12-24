/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/sound/es5506.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// Ensoniq's ES5505 (OTIS): up to 32 voices, each a 16-bit sample read at any speed between two points, through a filter of four
// poles to one of four pairs of outputs. A sample of all of them takes 16 of its clocks a voice.

#ifndef ARQCADE_ES5505_H
#define ARQCADE_ES5505_H

#include <stdint.h>

struct Es5505Voice {
	uint32_t at, start, end, step;           // the word's number in 20 bits, and 11 below it
	int32_t o1, o2, o2Last, o3, o3Last, o4;  // the filter's outputs, and two of the sample before
	uint16_t control, k1, k2;
	uint8_t left, right;                     // volumes: four bits of exponent, four of mantissa
};
struct Es5505 {
	struct Es5505Voice voice[32];
	uint32_t running;                        // the voices that aren't stopped, a bit each
	uint16_t mode;
	uint8_t page, active, vector, spare[3];  // active: the last voice's number; vector: the voice that asks for an interrupt, 80 for none
};

void es5505Power(struct Es5505* chip);
// Its registers, for a chip that has been run up to now
uint16_t es5505Read(struct Es5505* chip, unsigned n, const uint16_t* const rom[32]);
void es5505Write(struct Es5505* chip, unsigned n, uint16_t data, uint16_t mask);
// A sample of its eight outputs, 20 bits each: a pair, left first, for each channel. rom: the megaword that each voice reads.
void es5505Sample(struct Es5505* chip, const uint16_t* const rom[32], int32_t out[8]);
static inline unsigned es5505Clocks(const struct Es5505* chip) {
	return 16u * (chip->active + 1u);
}
void es5505Loaded(struct Es5505* chip);

#endif
