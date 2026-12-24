/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/irem.cpp (BSD-3-Clause). */

// Irem's sound sides of 1982 to 1987 with a 6803, two AY-3-8910s and one or two MSM5205s: the board made for the M52, which the M57 and others have
// too; the same with a larger program and a second MSM5205 (M58); and the M62's own. A program without bit 7 asks for the 6803's attention, and one
// with it takes the question back.

#ifndef ARQCADE_IREM_M52SOUND_H
#define ARQCADE_IREM_M52SOUND_H

#include "../board.h"

enum M52Sound { M52SOUND_SMALL, M52SOUND_LARGE, M52SOUND_M62 };

// From load(): which it is, its program, and the board's ticks a second. Sets arcOutput.soundRate. False if the program isn't there.
bool m52SoundLoad(enum M52Sound which, const struct ArcMemory* program, uint32_t base);
void m52SoundPower(void);
void m52SoundSend(uint64_t ticks, uint8_t data);
void m52SoundFrame(uint32_t length);  // runs it to the frame's end, and finishes the frame's sound

#endif
