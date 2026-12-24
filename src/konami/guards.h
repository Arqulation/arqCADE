/* Copyright (c) R. Belmont, Acho A. Tang, Phil Stroffolino, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/konamigx_m.cpp (BSD-3-Clause). */

// Konami's 053990 and 055550, which stand beside the 68000 and do small jobs in the board's memory for it: they fill and copy blocks, add tables
// up, and find out which things of a game touch each other. A write to one of their 32 words starts one. What they do is known from the programs
// only: how long they take, and all that no program asks of them, is not.

#ifndef ARQCADE_KONAMI_GUARDS_H
#define ARQCADE_KONAMI_GUARDS_H

#include <stdint.h>

enum { GUARD_WORDS = 32 };

void k053990Write(uint16_t words[GUARD_WORDS], unsigned n, uint16_t data, uint16_t mask);
void k055550Write(uint16_t words[GUARD_WORDS], unsigned n, uint16_t data, uint16_t mask);

#endif
