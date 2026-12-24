/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/sound/es5506.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// Ensoniq's ES5506 (OTTO): up to 32 voices, each a sample of 16 bits, or of 8 that stand for 13, read at any speed between two points, through a filter of
// four poles to one of six pairs of outputs. Volumes and filters may move by themselves. A sample of all of them takes 16 of its clocks a voice. The
// processor sees 32 bits a register, a byte at a time.

#ifndef ARQCADE_ES5506_H
#define ARQCADE_ES5506_H

#include <stdbool.h>
#include <stdint.h>

enum { ES5506_CLOCKS = 16, ES5506_PAIRS = 6, ES5506_ROMS = 4 };
struct Es5506Voice {
	uint32_t at, start, end, step;           // the word's number in 21 bits, and 11 below it
	int32_t o1, o2, o2Last, o3, o3Last, o4;  // the filter's outputs, and two of the sample before
	int32_t left, right, k1, k2;             // volumes (four bits of exponent, eight of mantissa) and the filter's, each with four bits more below
	uint16_t control;
	uint16_t moves;                          // for so many samples more, by these each:
	int8_t leftBy, rightBy, k1By, k2By;
	uint8_t slow;                            // but the filter's only every eighth time: 1 for k1, 2 for k2
	uint8_t moved;
	uint8_t spare[2];
};
struct Es5506 {
	struct Es5506Voice voice[32];
	uint32_t written, answer;                // what the processor has written of a register so far, and what it still has to read of one
	uint8_t page, active, vector, mode;      // active: the last voice's number; vector: the voice that asks for an interrupt, 80 for none
	uint8_t wordStart, wordEnd, sideEnd, spare;  // the timing of the serial outputs
};
struct Es5506Rom {
	const uint16_t* words;                   // in this machine's order
	uint32_t count;                          // up to 200000; nothing is behind them
};

void es5506Power(struct Es5506* chip);
// Its registers, for a chip that has been run up to now: address 0 to 3F. level: what its analog input reads, 10 bits
uint8_t es5506Read(struct Es5506* chip, unsigned address, uint16_t level);
void es5506Write(struct Es5506* chip, unsigned address, uint8_t data);
void es5506Sample(struct Es5506* chip, const struct Es5506Rom rom[ES5506_ROMS], int32_t out[2 * ES5506_PAIRS]);  // 20 bits each, a pair's left one first
static inline unsigned es5506Clocks(const struct Es5506* chip) {
	return ES5506_CLOCKS * (chip->active + 1u);
}
static inline bool es5506Asks(const struct Es5506* chip) {  // its interrupt line, until the register with the voice is read
	return !(chip->vector & 0x80);
}
void es5506Loaded(struct Es5506* chip);

#endif
