/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The recorded voices of some of Capcom's boards of 1986 and 1987: a Z80 with nothing but a ROM, a byte that another processor gives it, and an
// MSM5205 at 384 kHz that interrupts it for each nibble. A board has one at most.

#ifndef ARQCADE_CAPCOM_CAPVOICE_H
#define ARQCADE_CAPCOM_CAPVOICE_H

#include "../board.h"
#include "../dac.h"
#include "../msm5205.h"

struct CapVoice {            // part of a board's state
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct ArcDac dac;
	int64_t edge, due;       // when VCK turns next, and when the nibble on the MSM5205's pins counts, in ticks from the frame's start
	struct Msm5205 msm;
	uint8_t pins, vck, latch;
	uint8_t spare;
};

// At load. program: 64 KB; hertz: its Z80's; base: the board's ticks a second, a multiple of 192,000; gain: how loud it is, of a full scale
void capVoiceWire(struct CapVoice* state, const uint8_t* program, uint32_t hertz, uint64_t base, double gain);
void capVoicePower(void);
void capVoiceTo(uint64_t ticks);          // before the one below
void capVoiceWrite(uint8_t data);
void capVoiceFrame(uint64_t ticks, int32_t* sums, unsigned n);  // the frame ends: adds its n pairs
void capVoiceLoaded(void);

#endif
