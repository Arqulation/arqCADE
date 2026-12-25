/* Copyright (c) Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/gaelcrpt.cpp (BSD-3-Clause). */

// The cipher of Gaelco's video memory: what the program writes there is deciphered on its way in. The second word of a longword depends on the first.

#ifndef ARQCADE_GAELCRPT_H
#define ARQCADE_GAELCRPT_H

#include "../board.h"

struct GaelcoCipher {           // part of a board's state
	int64_t clock;              // when the last word was written, which was the first of a longword
	uint32_t place;             // and the address behind it
	uint16_t written, plain;    // as the program gave it, and what it meant
};

// one and two: the numbers that are a board's own. clock: the 68000's time, by which the halves of a longword are told from two words.
uint16_t gaelcoPlain(struct GaelcoCipher* c, unsigned one, unsigned two, uint32_t address, uint16_t data, int64_t clock);

#endif
