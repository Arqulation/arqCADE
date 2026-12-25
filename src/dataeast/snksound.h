/* Copyright (c) Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/snk68.cpp, prehisle.cpp, bbusters.cpp and mechatt.cpp (BSD-3-Clause). */

// The sound part of SNK's 68000 boards of 1988 and 1989: a Z80 at 4 MHz whose latch asks for its NMI, with a YM3812 and a µPD7759, or with a YM2610
// or a YM2608. Times are in the board's ticks from the frame's start.
#pragma once

#include "../board.h"
#include "../ym2610.h"

enum SnkChip { SNK_YM3812, SNK_YM2610, SNK_YM2608 };
// How the Z80 gets at all of it: SNK's, where it can answer, the same without that, or Alpha's oldest, all in its memory and with an interrupt for the latch
enum SnkWiring { SNK_ANSWERS, SNK_CLEARS, SNK_IN_MEMORY };
struct SnkSound {
	const uint8_t* program;        // 64 KB, of which the last 4 aren't seen
	enum SnkChip chip;
	enum SnkWiring wiring;
	struct Ym2610Rom samples;      // of the two last
	const struct ArcMemory* speech;  // the µPD7759's, or NULL
	double fm, psg, spoken;        // MAME's gains
};

void snkSoundLoad(const struct SnkSound* sound, uint64_t ticksSecond);
void snkSoundPower(void);
void snkSoundTo(uint64_t ticks);
void snkSoundLatch(uint64_t ticks, uint8_t data);
uint8_t snkSoundAnswer(uint64_t ticks);  // what its program has written for the main one
unsigned snkSoundFrame(uint64_t ticks, int32_t* sums);  // the frame's sound into sums; how many pairs
