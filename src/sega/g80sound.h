/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The sound of Sega's G-80 games, which have eight different boards for it, the Universal Sound Board and the speech board. The main board says when,
// in its own ticks from the frame's start.

#ifndef ARQCADE_G80SOUND_H
#define ARQCADE_G80SOUND_H

#include "../board.h"

enum G80Kind { G80_ASTROB, G80_005, G80_SPACEOD, G80_MONSTERB, G80_PIGNEWT, G80_SINDBADM, G80_ELIM, G80_SPACFURY, G80_ZEKTOR, G80_TACSCAN, G80_STARTREK };

bool g80SoundLoad(enum G80Kind kind, uint64_t base, char* problem, size_t size);  // ticks a second; false: a ROM of its own isn't there
double g80SoundRate(void);                                                        // samples a second
void g80SoundPower(void);
uint8_t g80SoundRead(uint64_t ticks, uint8_t port, uint8_t row);  // one of the Z80's ports; `row`: the inputs at the 8255's port B
void g80SoundWrite(uint64_t ticks, uint8_t port, uint8_t data);
void g80SoundFrame(uint64_t ticks);                               // the frame ends: its sound goes out

#endif
