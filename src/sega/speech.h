/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// Sega's speech board of 1981, for the G-80: an 8035 that takes the number of a phrase and feeds its bytes to an SP0250. The game's other
// sound goes through this board too, on its way out. Boards say when, in their own ticks from the frame's start.

#ifndef ARQCADE_SPEECH_H
#define ARQCADE_SPEECH_H

#include "../board.h"

enum { SPEECH_MIX_HERTZ = 40000 };  // its stream's rate: four pulses for every sample of the chip's

struct ArcStream* segaSpeechLoad(uint64_t base);     // ticks a second; the game has the regions "speech:cpu" and "speech:data"
void segaSpeechPower(double mixRate, double gain);
void segaSpeechWrite(uint64_t ticks, uint8_t data);
void segaSpeechControl(uint64_t ticks, uint8_t data);
bool segaSpeechPasses(void);                         // the other sound is let through
void segaSpeechFrame(uint64_t ticks);                // the frame ends

#endif
