/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/i5000.cpp (BSD-3-Clause). */

// The sound half of Imagetek's I5000: 16 voices, each with ADPCM of 4 bits (or 3, whose lowest bit is then 0) from a ROM of words. A sample begins with
// 7F7F and three words of its own, and ends with 7F7F and an order, of which only the end is known. Nobody has papers on it: that the ADPCM is
// OKI's, and the steps of the loudness, are MAME's findings.

#ifndef ARQCADE_I5000SND_H
#define ARQCADE_I5000SND_H

#include "../board.h"
#include "../msm5205.h"

enum { I5000_VOICES = 16, I5000_REGISTERS = 0x80, I5000_SAMPLE = 0x400 };  // clocks
struct I5000Snd {            // part of a board's state
	struct {
		struct Msm5205 adpcm;
		uint32_t place;      // of the next word
		int32_t wait, each;  // until its next sample, and between two
		int32_t least;       // by how much that goes down in a step
		int32_t left, right; // what it gives now
		uint16_t loud[2];    // left and right
		uint16_t word;
		uint8_t bit;         // of that word, where the next sample begins
		uint8_t bits, mask;  // of a sample
		uint8_t playing;
	} voice[I5000_VOICES];
	uint16_t registers[I5000_REGISTERS];
	int64_t at;              // the samples it has made since the frame's start
};
struct I5000Rom {
	const uint8_t* data;     // a word's lower byte first
	uint32_t words;          // a power of two
};

void i5000sndPower(struct I5000Snd* s, const struct I5000Rom* rom);
void i5000sndTo(struct I5000Snd* s, const struct I5000Rom* rom, int64_t samples, struct ArcStream* out);  // the stream's gain is 1/16 for MAME's 1.0
void i5000sndWrite(struct I5000Snd* s, const struct I5000Rom* rom, unsigned at, uint16_t data);           // after i5000sndTo, as the one below
uint16_t i5000sndRead(const struct I5000Snd* s, unsigned at);
void i5000sndFrame(struct I5000Snd* s, int64_t samples);
void i5000sndLoaded(struct I5000Snd* s, const struct I5000Rom* rom);

#endif
