/* Copyright (c) Ernesto Corvi, Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k053260.cpp (BSD-3-Clause). */

// Konami's 053260: four voices that play samples of 8 bits or ADPCM of 4 bits from a ROM of up to 2 MB, each with a volume and a place between
// left and right; four bytes with which the main processor and the sound processor talk to each other; and a pin, SH1, that rises once a sample
// and gives the sound processor its time. Times are in the chip's clocks from the frame's start.

#ifndef ARQCADE_K053260_H
#define ARQCADE_K053260_H

#include "board.h"

enum { K053260_CLOCKS = 64, K053260_RISES = 16, K053260_FALLS = 32, K053260_VOICES = 4 };  // to a sample; from one's start to SH1's edges
enum { K053260_TIM2 = 112 };                                           // samples from one edge of its pin TIM2 to the next

struct K053260 {           // part of a board's state
	int64_t at;            // how far it has run
	struct K053260Voice {
		uint32_t start, position;
		int32_t counter;
		uint16_t length, pitch;
		int8_t output;
		uint8_t volume, place;
		uint8_t playing, loops, packed, backwards;
		uint8_t spare;
	} voices[K053260_VOICES];
	uint8_t ports[4];      // 0 and 1 to the sound processor, 2 and 3 from it
	uint8_t on, mode;
	uint8_t samples;       // the samples since TIM2's last edge
	uint8_t spare;
};
struct K053260Wiring {
	const uint8_t* rom;
	uint32_t size;
	bool tied;             // left and right go to one amplifier
};

void k053260Power(struct K053260* k);
void k053260To(struct K053260* k, const struct K053260Wiring* w, int64_t clock, struct ArcStream* s);
void k053260Write(struct K053260* k, unsigned n, uint8_t data);  // after k053260To, as the next
uint8_t k053260Read(struct K053260* k, const struct K053260Wiring* w, unsigned n);
// The first time after `from` at which SH1 rises
int64_t k053260Rises(const struct K053260* k, int64_t from);
// And the first from `from` on at which TIM2 does
int64_t k053260Tim2(const struct K053260* k, int64_t from);
static inline uint8_t k053260MainRead(const struct K053260* k, unsigned n) {
	return k->ports[2 + (n & 1)];
}
static inline void k053260MainWrite(struct K053260* k, unsigned n, uint8_t data) {
	k->ports[n & 1] = data;
}
void k053260Frame(struct K053260* k, int64_t clocks);
void k053260Loaded(struct K053260* k);

#endif
