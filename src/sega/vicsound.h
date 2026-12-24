/* Copyright (c) Derrick Renaud, Couriersud, Aaron Giles, Ariane Fugmann, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/vicdual_a.cpp, sega/vicdual.cpp and sega/vicdual-97271p.cpp (BSD-3-Clause). */

// The sound boards of Sega's and Gremlin's character boards (vicdual.c). Each game had circuits of its own, set off by the bits of one or two output
// ports. One of them has been worked out part by part. The others are played from recordings, and one has an 8035 for its music besides.

#ifndef ARQCADE_VICSOUND_H
#define ARQCADE_VICSOUND_H

#include "../board.h"

enum VicSound {                 // what a board has, one bit each
	VIC_CIRCUIT = 1, VIC_MUSIC = 2, VIC_PIT = 4,  // the car game's circuit; the 8035, with a PSG or with an 8253
};
// pack: which recordings, by the name of their zip; NULL for none. base: the board's ticks a second.
bool vicSoundLoad(unsigned has, const char* pack, uint64_t base, char* problem, size_t size);
void vicSoundUnload(void);
void vicSoundPower(void);
void vicSoundBits(unsigned port, uint8_t data, uint64_t ticks);    // of the recordings' two ports, or the first alone
void vicSoundCircuit(const uint8_t* order, uint8_t data, uint64_t ticks);  // order: which bit is each of the circuit's inputs
extern const uint8_t vicCircuitAlone[7], vicCircuitBeside[7];     // as the game has them by itself, and beside a second one
void vicSoundFrame(uint64_t ticks);

#endif
