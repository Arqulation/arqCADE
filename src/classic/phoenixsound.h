/* Copyright (c) Juergen Buchmueller, Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The noises that four boards of 1980 to 1982 make beside their melody chip: a shift register of 18 bits, whose speed and loudness follow capacitors
// that the program charges and lets run empty, and in the three later ones four tones of the same kind.

#ifndef ARQCADE_PHOENIXSOUND_H
#define ARQCADE_PHOENIXSOUND_H

#include "../board.h"
#include "../discrete/discrete.h"

enum { PHOENIX_SOUND_RATE = 48000 };
enum PhoenixCircuit { CIRCUIT_PHOENIX, CIRCUIT_PLEIADS, CIRCUIT_NAUGHTYB, CIRCUIT_POPFLAME };

struct PhoenixSound {          // part of a board's state
	int64_t at;                // how far it has run, in samples
	struct PhoenixTank { int32_t level, rest; } tank[5];  // the capacitors
	struct PhoenixTone { int32_t rest; uint32_t count; } tone[4];
	int32_t noiseRest, slowRest;
	uint32_t place;            // in what the shift register gives
	uint8_t latch[3];          // what the program has written: A, B and C
	uint8_t bit, slow;         // the register's output, and as it was at the last beat of a slower clock
	uint8_t spare[3];
};

// The tones' notes (15: silent) and how their clocks move
#define PHOENIX_1_DATA NODE_01
#define PHOENIX_1_FREQ NODE_02
#define PHOENIX_1_FILT NODE_03
#define PHOENIX_2_DATA NODE_04
#define PHOENIX_2_FREQ NODE_05
#define PHOENIX_3_EN NODE_06
#define PHOENIX_4_EN NODE_07
const struct ArcNodeEntry* phoenixTones(void);

void phoenixSoundLoad(enum PhoenixCircuit circuit);
void phoenixSoundPower(struct PhoenixSound* s);
void phoenixSoundTo(struct PhoenixSound* s, int64_t sample, struct ArcStream* out);  // before one of the latches changes
void phoenixSoundFrame(struct PhoenixSound* s, int64_t samples);
void phoenixSoundLoaded(struct PhoenixSound* s);

#endif
