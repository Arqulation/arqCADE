/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/pspikes.cpp (BSD-3-Clause). */

// The sound of Video System's boards of 1989 to 1996: a Z80 with a YM2610, or on the older ones a YM2608, 2 KiB of RAM and the program's second part in
// banks of 32 KiB. What the main processor says waits in a latch and brings an NMI, and the main processor can see whether it has been heard. Times are
// the board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_VSSOUND_H
#define ARQCADE_IREM_VSSOUND_H

#include "../board.h"

struct VsSoundWires {
	uint8_t chip, bank, latch, heard;  // ports: the first of the YM2610's four; the bank at 8000h; the latch; what is written to when it was read
	uint8_t banks;                     // a power of two
	bool one;                          // everything on one speaker
	bool older;                        // the chip is a YM2608, whose second port chooses the bank
	bool deaf;                         // the latch doesn't reach the NMI: the Z80 asks at the port `heard` whether something waits
	uint8_t unseen;                    // lines of a port's address that nothing looks at
	uint32_t hertz, chipHertz;         // the Z80's clock and the YM2610's
	double fm, psg;                    // how loud they are, as MAME has them
};
// base: the board's ticks in a second. The samples are the game's "ymsnd:adpcma" and "ymsnd:adpcmb", or a YM2608's "ymsnd".
void vsSoundLoad(const struct VsSoundWires* wires, const uint8_t* program, const uint8_t* banks, uint32_t base);
void vsSoundPower(void);
void vsSoundTo(uint64_t ticks);
void vsSoundSend(uint64_t ticks, uint8_t data);
bool vsSoundWaits(uint64_t ticks);     // it hasn't been heard yet
void vsSoundFrame(uint32_t length);    // to the frame's end; its sound goes out

#endif
