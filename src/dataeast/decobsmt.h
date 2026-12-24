/* Copyright (c) R. Belmont, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/decobsmt.cpp and sound/bsmt2000.cpp (BSD-3-Clause). */

// The sound board of Data East's pinball tables, which tattass has too: a 6809, and a BSMT2000, which is a TMS320C15 whose program plays voices out of
// a ROM. The 6809 fills the voices' registers in: each word it writes waits until the other's program has fetched it.

#ifndef ARQCADE_DECOBSMT_H
#define ARQCADE_DECOBSMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The board's times are in ticks, `base` of them a second.
bool decoBsmtLoad(uint64_t base, char* problem, size_t size);  // out of the memories "decobsmt:soundcpu" and "decobsmt:bsmt", and the chip's own
void decoBsmtUnload(void);
void decoBsmtPower(void);
void decoBsmtLatch(uint64_t ticks, uint8_t data);              // a byte from the game's processor
void decoBsmtHold(uint64_t ticks, bool held);                  // the 6809, in reset
unsigned decoBsmtFrame(uint64_t ticks, int32_t* sums);         // the frame ends: its sound, and how many samples it has

#endif
