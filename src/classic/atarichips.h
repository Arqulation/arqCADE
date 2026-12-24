/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound of Atari's boards of 1990 to 1992 that have no processor of its own for it: an MSM6295 for samples, on some a YM2413 for music, and how loud
// the program lets each of them through. Their clocks are parts of the picture's. A machine of atarigen.h has a struct AtariChips in its state.

#ifndef ARQCADE_ATARICHIPS_H
#define ARQCADE_ATARICHIPS_H

#include "../oki6295.h"
#include "../ym2413.h"

struct AtariChipsWiring {
	uint8_t okiDots, fmDots;                  // the picture's dots that a clock of each has; fmDots 0: there is no YM2413
	bool okiHigh;                             // the MSM6295's pin 7
	double okiGain, fmGain;                   // as MAME's lists have them
	const struct Oki6295Rom* rom;
};
struct AtariLoud {
	int32_t part, whole;                      // so many of so many
};
struct AtariChips {
	struct Oki6295 oki;
	struct Ym2413 fm;
	int64_t okiEarly, fmEarly;                // the part of a sample, and of a clock, that the frame before left
	struct AtariLoud effects, notes;
};

// From a machine's load(), power(), loaded() and mix()
void atariChipsLoad(struct AtariChips* c, const struct AtariChipsWiring* w);
void atariChipsPower(void);                  // the machine's state is all 0
void atariChipsLoaded(void);
void atariChipsMix(int32_t* sums, unsigned n, int64_t frame);  // adds its sound, and goes on to the next frame

// From here on they do what they do at this moment
void atariOkiReset(void);
void atariOkiWrite(uint8_t data);
uint8_t atariOkiRead(void);
void atariOkiBank(uint32_t bank);            // what is added to its addresses
void atariOkiTo(void);                       // it has come to now: what it sees may change
void atariOkiLoud(int32_t part, int32_t whole);
void atariFmReset(void);
void atariFmWrite(unsigned port, uint8_t data);
void atariFmLoud(int32_t part, int32_t whole);

#endif
