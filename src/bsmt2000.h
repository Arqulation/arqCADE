/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/bsmt2000.cpp (BSD-3-Clause). */

// The BSMT2000: a TMS320C15 whose program plays voices out of a ROM. Another processor writes the voices' registers, a word at a time, and each waits until
// the program has fetched it. (src/dataeast/decobsmt.c has a whole sound board with one.)

#ifndef ARQCADE_BSMT2000_H
#define ARQCADE_BSMT2000_H

#include "board.h"
#include "tms32010.h"

enum { BSMT_HERTZ = 24000000 / TMS32010_CLOCKS, BSMT_SAMPLE = 128 };  // its cycles a second, and those of one of the stream's samples
struct Bsmt2000 {              // part of a board's state
	struct Tms32010 chip;
	int64_t heard;             // up to where the sound is made, in the chip's cycles
	int64_t sums[2];           // of the sample that isn't whole yet
	uint32_t whole;            // how many cycles of it have been
	uint16_t select, data;     // the register that is written to, and the word
	uint16_t address, bank;    // of the ROM
	int16_t left, right;       // the converters' levels
	uint8_t waits;             // the word hasn't been fetched
	uint8_t spare[7];
};

bool bsmt2000Load(const uint8_t* samples, uint32_t size, char* problem, size_t problemSize);  // it needs its own program: bsmt2000.zip
void bsmt2000Unload(void);
void bsmt2000Power(struct Bsmt2000* b);
void bsmt2000Reset(struct Bsmt2000* b);
void bsmt2000Write(struct Bsmt2000* b, uint8_t select, uint16_t data);
void bsmt2000Run(struct Bsmt2000* b, struct ArcStream* stream, int64_t until);
void bsmt2000Hear(struct Bsmt2000* b, struct ArcStream* stream);  // the sound up to where it is
void bsmt2000Frame(struct Bsmt2000* b, int64_t cycles);
void bsmt2000Loaded(struct Bsmt2000* b);

#endif
