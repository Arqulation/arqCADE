/* Copyright (c) Carlos A. Lozano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/cabal.cpp (BSD-3-Clause). */

// The sound side of cabalbl, a copy of cabal: a Z80 with a YM2151 that no interrupt but the YM2151's reaches and that an NMI tells of a command, and
// two more Z80s without any RAM, each of which feeds an MSM5205 a nibble 8,000 times a second.
// Times are the board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_CABALCOPY_H
#define ARQCADE_IREM_CABALCOPY_H

#include "../board.h"

bool cabalCopyLoad(uint32_t base);  // base: the board's ticks in a second, a multiple of 8,000; false if a program is missing
void cabalCopyPower(void);
uint8_t cabalCopyRead(uint64_t ticks);
void cabalCopyWrite(uint64_t ticks, unsigned at, uint8_t data);  // at 0 and 1 a command's two bytes, at 4 the NMI
void cabalCopyFrame(uint32_t length);  // to the frame's end; its sound goes out

#endif
