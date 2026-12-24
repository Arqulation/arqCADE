/* Copyright (c) David Haywood, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/kenseim.cpp (BSD-3-Clause). */

// The board beside a CPS1 that works two rows of moles (see kenseim.c). Times are in the ticks of the board that it is on, from the frame's start.

#ifndef ARQCADE_CAPCOM_KENSEIM_H
#define ARQCADE_CAPCOM_KENSEIM_H

#include "../board.h"

struct KenseiPanel {
	uint8_t moles[2];   // each side's that are up, bit 0 the big one
	uint8_t starts[2];  // the start buttons' lamps
	uint32_t meters;    // 20 lamps, ten a side
};

bool kenseiLoad(uint64_t second);  // second: how many ticks there are in one. False: a memory is missing.
void kenseiPower(uint64_t second);
void kenseiTo(uint64_t ticks);
void kenseiFrame(uint64_t ticks);
uint16_t kenseiIn(unsigned n, uint16_t outside);  // what the CPS1 reads at IN0 or IN1, where outside is the rest of it
void kenseiAnswer(uint16_t data);                 // the CPS1's coin outputs
struct KenseiPanel kenseiPanel(void);

#endif
