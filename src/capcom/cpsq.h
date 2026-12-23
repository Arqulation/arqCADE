/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound side that CPS1's QSound boards and the CPS2 have: a Z80 at 8 MHz, QSound, and RAM that the 68000 reaches
// too. It runs behind the 68000 and is brought up to its time whenever one can see the other.

#ifndef ARQCADE_CPSQ_H
#define ARQCADE_CPSQ_H

#include "../board.h"

// Finds its ROMs, sets arcOutput.soundRate and registers its state. ticks: a second's; opcodes: what the Z80 fetches from
// its first 32 KiB where that is encrypted, or NULL. False if there's no program; problem may say what else is missing.
bool cpsqLoad(uint64_t ticks, const uint8_t* opcodes, char* problem, size_t size);
void cpsqPower(void);
void cpsqTo(uint64_t ticks);  // brought up to a time in the frame
// The shared RAMs (0 at the Z80's 0xc000, 1 at 0xf000), once it is up to the time: where is a byte's number there.
uint8_t cpsqRead(unsigned ram, unsigned where);
void cpsqWrite(unsigned ram, unsigned where, uint8_t data);
void cpsqHold(bool held);     // the Z80's reset line
void cpsqFrame(uint64_t ticks);  // the frame ends at a time: its sound goes to arcSound

#endif
