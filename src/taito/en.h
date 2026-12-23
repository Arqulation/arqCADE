/* Copyright (c) Bryan McPhail, Aaron Giles, R. Belmont, Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_en.cpp, sound/esqpump.cpp and sound/mb87077.cpp (BSD-3-Clause). */

// The sound side of Taito's boards with a 68EC020: a 68000 with RAM that the other shares, Ensoniq's 32 voices (ES5505) and
// its effects (ES5510), and a chip that sets how loud it all is.

#ifndef ARQCADE_TAITO_EN_H
#define ARQCADE_TAITO_EN_H

#include "../board.h"

double enRate(void);
bool enLoad(uint64_t ticksSecond, char* problem, size_t size);  // and has its state kept
void enLoaded(void);              // after a state is put back
void enPower(void);               // held in reset
void enTo(uint64_t ticks);        // runs it; before those below, to the time they are at
void enHold(bool held);
uint8_t enSharedRead(unsigned n);
void enSharedWrite(unsigned n, uint8_t data);
void enBank(unsigned bank);       // what its program's second window shows, on a board that lets the other processor choose
void enLate(uint64_t ticks);      // after enPower: it came this long after the frame's start
unsigned enFrame(uint64_t ticks, int32_t* sums);  // to the frame's end: its sound, and how many pairs that is

#endif
