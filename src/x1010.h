/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/x1_010.cpp (BSD-3-Clause). */

// Seta's X1-010: 16 voices. Each plays either a sample of signed bytes from a memory of 1 MB, or one of 32 waves of 128 bytes that lie in the chip's
// own RAM, with a loudness that follows a second table there. It puts out a pair of samples every 512 clocks. The boards enlarge the samples' memory
// with banks: it is seen here as eight parts of 128 KB. Times are in the chip's samples from the frame's start.

#ifndef ARQCADE_X1010_H
#define ARQCADE_X1010_H

#include "board.h"

enum { X1010_VOICES = 16, X1010_RAM = 0x2000, X1010_SPACE = X1010_RAM * 2, X1010_SAMPLE = 512, X1010_PARTS = 8, X1010_PART = 0x20000 };
// The gain for its stream at which it is as loud as MAME has it at 1.0
#define X1010_LEVEL (546.0 / 256)
struct X1010 {                          // part of a board's state
	uint8_t ram[X1010_RAM];             // eight registers for each voice, then the tables of loudness, and from 1000 on the waves
	uint8_t high[X1010_RAM];            // the upper bytes on a bus of 16 bits, which are only kept
	uint32_t place[X1010_VOICES];       // in a sample, in sixteenths of a byte; or in a wave, in 1/1024
	uint32_t fade[X1010_VOICES];        // in the table of loudness, in 1/1024
	int64_t at;                         // how far it has run
};
struct X1010Rom {
	const uint8_t* data;
	uint32_t size;
	uint32_t part[X1010_PARTS];         // where each part of what the chip sees begins
};

void x1010Load(struct X1010Rom* rom, const uint8_t* data, size_t size);  // the first megabyte, or a smaller ROM as often as it goes into one
void x1010Power(struct X1010* x);
void x1010To(struct X1010* x, const struct X1010Rom* rom, int64_t samples, struct ArcStream* out);
void x1010Write(struct X1010* x, unsigned at, uint8_t data);              // after x1010To
static inline uint8_t x1010Read(const struct X1010* x, unsigned at) {     // after x1010To: a voice that has come to its end is off
	return x->ram[at % X1010_RAM];
}
// The same on a bus of 16 bits, by the word
void x1010WriteWord(struct X1010* x, unsigned word, uint16_t data, uint16_t mask);
static inline uint16_t x1010ReadWord(const struct X1010* x, unsigned word) {
	return (uint16_t) (x->high[word % X1010_RAM] << 8 | x->ram[word % X1010_RAM]);
}
static inline void x1010Frame(struct X1010* x, int64_t samples) {
	x->at -= samples;
}
void x1010Loaded(struct X1010* x);

#endif
