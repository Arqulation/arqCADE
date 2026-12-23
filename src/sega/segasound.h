/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaorun.cpp, segaxbd.cpp and segaybd.cpp (BSD-3-Clause). */

// The sound side that Out Run's board and the X and Y Boards have: a Z80, a YM2151 and the 315-5218's 16 voices of samples, all at
// 4 MHz. A board may have a second one, which has no YM2151.

#ifndef ARQCADE_SEGASOUND_H
#define ARQCADE_SEGASOUND_H

#include "../board.h"

enum { SEGA_SOUNDS = 2, SEGA_SOUND_HERTZ = 4000000, SEGA_SOUND_RATE = SEGA_SOUND_HERTZ / 64 };
struct SegaSoundRom {
	const uint8_t* program;  // 0xF000 bytes
	const uint8_t* samples;
	uint32_t samplesMask;    // their size less one
	bool fm;
	bool crossed;            // the YM2151's left is on the right
	double fmGain, samplesGain;
};

void segaSoundLoad(unsigned which, const struct SegaSoundRom* rom, uint64_t ticksSecond);  // and has its state kept
void segaSoundPower(unsigned which);
void segaSoundLate(unsigned which, uint64_t ticks);  // after that: power comes on this long into the frame
void segaSoundLoaded(unsigned which);  // after a state is put back
void segaSoundTo(unsigned which, uint64_t ticks);           // runs it; before the two below, to the time they are at
void segaSoundByte(unsigned which, uint8_t data);           // for its program, with an NMI
void segaSoundHold(unsigned which, bool held);              // in reset
// To the frame's end: adds its sound and says how many pairs that is, which one without a YM2151 is told
unsigned segaSoundFrame(unsigned which, uint64_t ticks, int32_t* sums, unsigned count);

#endif
