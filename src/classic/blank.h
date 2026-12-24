/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// When a frame ends for a processor. MAME counts time in whole attoseconds (10^-18 s) and cuts every period to them: where a dot's period loses more
// by that than a cycle's, its blank comes a hair before the cycle that it belongs to, and an instruction that ends one cycle sooner is the last one before
// it. Then an interrupt is taken an instruction earlier every now and then, and all that a program counts parts from there. So beside MAME, and only
// there, the frame is a cycle shorter.

#ifndef ARQCADE_BLANK_H
#define ARQCADE_BLANK_H

#include "../board.h"

static inline int64_t blankCycles(const struct ArcClock* c, uint64_t ticks, uint32_t dotHertz) {
	uint64_t const second = 1000000000000000000u;
	return arcCycles(c, ticks) - (arcMameLike && !((ticks * c->hertz + c->rest) % c->base) && second % dotHertz > second % c->hertz);
}

#endif
