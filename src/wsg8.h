/* Copyright (c) Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/namco.cpp (BSD-3-Clause). */

// Namco's sound of eight voices. The 15XX goes through eight waves in a PROM, as the logic of three voices does (wsg.h). The CUS30 has sixteen waves in
// its own memory, two samples to a byte, noise for each voice, and on some boards two sides. Both are part of a memory of 1 KiB that two processors share.
// Times are in samples, two of them to each of its 24000 clocks a second, from the frame's start.

#ifndef ARQCADE_WSG8_H
#define ARQCADE_WSG8_H

#include "board.h"

enum { WSG8_RATE = 48000, WSG8_VOICES = 8, WSG8_RAM = 0x400 };
struct Wsg8Wiring {
	const uint8_t* waves;        // the 15XX's PROM of 256 numbers; NULL: it is a CUS30
	bool sides;                  // the CUS30's voices are heard on two sides
	bool slow;                   // it has half that clock
};
struct Wsg8 {                    // part of a board's state
	int64_t at;                  // how far it has run
	uint32_t phase[WSG8_VOICES]; // of 23 bits: the upper five are the place in the wave
	uint32_t seed[WSG8_VOICES];  // the noises'
	uint16_t rest[WSG8_VOICES];
	uint8_t hold[WSG8_VOICES], high[WSG8_VOICES];
	uint8_t on, spare[7];
	uint8_t ram[WSG8_RAM];       // the 15XX's registers are the first 64 bytes; the CUS30's come after its 256 bytes of waves
};

void wsg8Power(struct Wsg8* w);  // silent, its memory zeros
void wsg8To(struct Wsg8* w, const struct Wsg8Wiring* wiring, int64_t sample, struct ArcStream* to);
uint8_t wsg8Read(const struct Wsg8* w, const struct Wsg8Wiring* wiring, unsigned at);  // its registers, after wsg8To, and the memory
void wsg8Write(struct Wsg8* w, const struct Wsg8Wiring* wiring, unsigned at, uint8_t data);
bool wsg8Heard(const struct Wsg8Wiring* wiring, unsigned at);  // whether a write there needs wsg8To first
void wsg8On(struct Wsg8* w, bool on);
void wsg8Frame(struct Wsg8* w, int64_t samples);
void wsg8Loaded(struct Wsg8* w);

#endif
