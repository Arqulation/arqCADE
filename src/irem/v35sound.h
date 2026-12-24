/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m92.cpp and m107.cpp (BSD-3-Clause). */

// The sound of Irem's M92 and M107: a V35 of Irem's own (iremcpu.h) with a YM2151 and a GA20, and a latch each way between it and the
// main processor. Times are in the YM2151's clocks from the frame's start, of which the V35 gets four.

#ifndef ARQCADE_IREM_V35SOUND_H
#define ARQCADE_IREM_V35SOUND_H

#include "../board.h"
#include "iremcpu.h"

enum { V35SOUND_HERTZ = 14318181, V35SOUND_DIVIDER = 4 };  // an ArcClock: the first's cycles, with a base this many times the board's ticks
#define V35SOUND_RATE ((double) V35SOUND_HERTZ / V35SOUND_DIVIDER / 64)  // of the samples that it makes

bool v35SoundLoad(enum IremCipher which);    // false without its memories; else its part of the state is registered
void v35SoundPower(bool stereo);             // the YM2151 on two speakers, or all of it on one
void v35SoundTo(int64_t clock);
void v35SoundReset(int64_t clock, bool held);
void v35SoundSend(int64_t clock, uint8_t data);
uint8_t v35SoundAnswer(int64_t clock);       // which takes it away
bool v35SoundAnswers(void);                  // whether there is one that waits
void v35SoundFrame(int64_t clock, int64_t passed);  // to the frame's end, whose sound goes out; and the clocks that the next one begins after

#endif
