/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// OKI's MSM6295, four voices of ADPCM out of a ROM, on Arqulators' part for it, for boards that have one bank for its ROM at most. Times are
// in its samples from the frame's start.

#ifndef ARQCADE_OKI6295_H
#define ARQCADE_OKI6295_H

#include "board.h"

#include "msm6295.h"

struct Oki6295Rom {
	const uint8_t* data;
	uint32_t size;       // a power of two
	uint32_t fixed;      // the bank counts from this address on
};
struct Oki6295 {         // part of a board's state
	struct Msm6295 chip;
	uint32_t bank;       // what is added to those addresses
	uint32_t spare;
	int64_t at;          // how far it has run
};

static inline unsigned oki6295Clocks(bool high) {  // to a sample, by its pin 7
	return high ? 132 : 165;
}
void oki6295Power(struct Oki6295* o, bool high);
void oki6295To(struct Oki6295* o, const struct Oki6295Rom* rom, int64_t samples, struct ArcStream* s);  // a stream's gain is 16 for MAME's 1.0
void oki6295Write(struct Oki6295* o, const struct Oki6295Rom* rom, uint8_t data);  // after oki6295To, as the one below and a change of the bank
void oki6295Pin7(struct Oki6295* o, bool high);  // likewise; the samples' times are the board's to change
uint8_t oki6295Read(const struct Oki6295* o);
void oki6295Frame(struct Oki6295* o, int64_t samples);
void oki6295Loaded(struct Oki6295* o);

#endif
