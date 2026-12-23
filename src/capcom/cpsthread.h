/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Fast mode's drawing thread. The board sends it what the chips and their RAM are written, in order, with each line's
// start and each line to draw; the thread does the same to a copy of its own. So a line is drawn from exactly what
// it would have been drawn from on the board's thread, however late.

#ifndef ARQCADE_CPSTHREAD_H
#define ARQCADE_CPSTHREAD_H

#include "cpsvideo.h"

#include <stdbool.h>

enum CpsDraw { CPSDRAW_RAM, CPSDRAW_A, CPSDRAW_B, CPSDRAW_STEP, CPSDRAW_LINE,
	CPSDRAW_MOVE };  // MOVE: the CPS2's sprites' offsets, X's (where 0) or Y's (1)

bool cpsThreadStart(void);  // false when there can't be one
void cpsThreadStop(void);
// Before a frame: the chips and the RAM as they are (when something other than the calls below has changed them)
void cpsThreadCopy(const struct CpsVideo* video, const uint16_t* ram);
void cpsThreadRom(const uint8_t* rom, size_t size, uint32_t* picture);
// The CPS2's sprites, copied (NULL for a CPS1), before a frame's first order. CPSDRAW_MOVE changes their offsets.
void cpsThreadSprites(const struct Cps2Sprites* sprites);
void cpsThreadPut(enum CpsDraw what, uint32_t where, uint16_t data, uint16_t mask);
void cpsThreadGo(void);     // what has been put so far is there for it to do
void cpsThreadFinish(void); // waits until it has done all of it

#endif
