/* Copyright (c) Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/ad_sound.cpp (BSD-3-Clause). */

// Alpha Denshi's two sound boards. 59MC07 has an 8085, an 8155, an MSM5232 whose clock is set by hand, an AY-3-8910 whose ports strike three drums and two
// cymbals, and two DACs. 60MC01 has a Z80 and an AY-3-8910; there is room on it for more.

#ifndef ARQCADE_DATAEAST_ADSOUND_H
#define ARQCADE_DATAEAST_ADSOUND_H

#include "../board.h"

enum AdSound { AD_59MC07, AD_60MC01 };

// percent: how far the MSM5232's trimmer is turned. Sets arcOutput.soundRate, and has its state kept
bool adSoundLoad(enum AdSound board, unsigned percent, uint64_t ticksSecond, char* problem, size_t size);
void adSoundPower(void);
void adSoundLatch(uint64_t ticks, uint8_t data);
unsigned adSoundFrame(uint64_t ticks, int32_t* sums);  // to the frame's end: its sound, and how many pairs that is

#endif
