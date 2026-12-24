/* Copyright (c) Philip Bennett, Carlos A. Lozano, Rob Rosenbrock, Phil Stroffolino, Ernesto Corvi, David Haywood, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/ddragon.cpp (BSD-3-Clause). */
#pragma once

#include "../board.h"
#include "../msm5205.h"

// Two MSM5205s, each with a ROM of its own that it plays from: a program says where to begin and where to end, in blocks of 512 bytes, and sees
// whether it still plays. Technos' boards of 1987 have them.

struct MsmPair {              // part of a board's state
	struct MsmVoice {
		int64_t at;           // when it takes its next half byte, in the board's ticks
		struct Msm5205 msm;
		uint16_t from, to;    // where it is, and where it ends
		uint8_t data, lower;  // the byte, and whether its lower half comes next
		uint8_t idle;
		uint8_t spare[5];
	} voice[2];
};
struct MsmPairWiring {
	const uint8_t* rom[2];
	uint32_t size[2];
	int64_t ticks;            // from one half byte to the next
	double gain;              // as MAME has it
};

void msmPairLoad(const struct MsmPairWiring* wiring);
void msmPairPower(struct MsmPair* p, uint64_t ticksSecond, bool idle);
void msmPairTo(struct MsmPair* p, uint64_t ticks);
void msmPairWrite(struct MsmPair* p, uint64_t ticks, unsigned place, uint8_t data);  // place: 0 to 7, those of one chip two apart
uint8_t msmPairIdle(struct MsmPair* p, uint64_t ticks);                              // a bit for each
void msmPairFrame(struct MsmPair* p, uint64_t ticks, int32_t* sums, unsigned n);     // at a frame's end
void msmPairLoaded(struct MsmPair* p);
