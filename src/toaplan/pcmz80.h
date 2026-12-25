/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Z80s that do nothing but play samples out of their ROM through DACs, and have no RAM at all: SunA's boards have one or two of them, which
// another processor sends commands to.

#ifndef ARQCADE_PCMZ80_H
#define ARQCADE_PCMZ80_H

#include "../board.h"

enum { PCM_Z80S = 2 };
struct PcmZ80 {
	const char* tag;         // its ROM
	uint32_t hertz;
	uint16_t fixed;          // below this address is always the ROM's beginning
	uint8_t banks;           // of 64 KiB, which port 3 chooses from; 0 for a board without
	uint8_t bits;            // of its DACs: 4 or 8
	uint8_t dacs;            // on the ports from 0 on: one, or a left and a right, or those twice
	bool mono;               // they all go to one speaker
	bool asks;               // a command interrupts it until it is taken
	double gain;             // as MAME has it
};

bool pcmLoad(const struct PcmZ80* z80s, unsigned count, uint32_t ticks);  // the board's ticks a second. Registers the state; false if a memory is missing
void pcmPower(void);         // when the mix's rate is known
void pcmLoaded(void);
void pcmCommand(uint64_t ticks, unsigned n, uint8_t data);
void pcmMix(uint32_t ticks, int32_t* sums, unsigned n);  // at the frame's end

#endif
