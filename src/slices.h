/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQCADE_SLICES_H
#define ARQCADE_SLICES_H

// When a processor sees something that comes at a time: here with the first instruction that starts at that time or after it, and with the first cycle that
// starts then. In the mode for comparisons it is as MAME has it, since a wait for the blank or an interrupt out of a loop that differs by one cycle makes
// the whole program differ by a turn of that loop.
//
// MAME runs a processor for the whole cycles that fit in before something comes. It counts time in attoseconds and cuts off what is below: a cycle, a dot of
// the picture, or a picture where a screen has so many of them a second, are all a hair too short. So what should come at the very end of a cycle comes a
// hair after it, or before, and that cycle after it. `rate` is MAME's dots or pictures a second.

#include "board.h"

static inline bool isEarly(uint64_t hertz, uint64_t rate) {
	uint64_t const second = 1000000000000000000;
	return second % rate > second % hertz;
}

// Up to where to run a processor before something comes, in its cycles. It comes `part` / `parts` of a tick after `ticks`.
static inline int64_t cyclesBeforePart(const struct ArcClock* c, uint64_t ticks, uint64_t part, uint64_t parts, uint64_t rate) {
	uint64_t const sum = (ticks * c->hertz + c->rest) * parts + part * c->hertz, base = c->base * parts;
	return (int64_t) (sum / base) - (arcMameLike && !(sum % base) && isEarly(c->hertz, rate));
}

static inline int64_t cyclesBefore(const struct ArcClock* c, uint64_t ticks, uint64_t rate) {
	return cyclesBeforePart(c, ticks, 0, 1, rate);
}

// The part of a tick, in 1/2^32, by which a frame of `exact` ticks is longer than a whole number of them: a hair more, so that what adds up to a tick
// makes one
static inline uint32_t partOfTick(double exact) {
	double const part = exact - (uint32_t) exact;
	return part > 0 ? (uint32_t) (part * 4294967296.0) + 2 : 0;
}

// MAME's 6502s look at their interrupts after the first cycle of the next instruction.
static inline int64_t cyclesBefore6502(const struct ArcClock* c, uint64_t ticks, uint64_t rate) {
	return cyclesBefore(c, ticks, rate) - arcMameLike;
}

// Whether it has come when a cycle starts
static inline bool isTherePart(const struct ArcClock* c, int64_t cycle, uint64_t ticks, uint64_t part, uint64_t parts, uint64_t rate) {
	uint64_t const sum = (ticks * c->hertz + c->rest) * parts + part * c->hertz;
	return cycle >= cyclesBeforePart(c, ticks, part, parts, rate) + (!arcMameLike && sum % (c->base * parts));
}

static inline bool isThere(const struct ArcClock* c, int64_t cycle, uint64_t ticks, uint64_t rate) {
	return isTherePart(c, cycle, ticks, 0, 1, rate);
}

// The same of what nothing tells MAME of, but which it compares with the time: a blank's end. (Its 6809 counts a cycle before the cycle's access, and so
// asks for the time at the cycle's end.)
static inline bool isOverPart(const struct ArcClock* c, int64_t cycle, uint64_t ticks, uint64_t part, uint64_t parts, uint64_t rate) {
	uint64_t const sum = (ticks * c->hertz + c->rest) * parts + part * c->hertz, base = c->base * parts;
	return cycle >= (int64_t) (sum / base) + (sum % base ? 1 : arcMameLike && isEarly(rate, c->hertz));
}

static inline bool isOver(const struct ArcClock* c, int64_t cycle, uint64_t ticks, uint64_t rate) {
	return isOverPart(c, cycle, ticks, 0, 1, rate);
}

// When the 68000 that runs reads: it takes the data at the end of the read's four cycles, but MAME's at their start.
static inline int64_t readCycle68k(void) {
	enum { READ_CYCLES = 4 };
	return arc68kNow() - (arcMameLike ? READ_CYCLES : 0);
}

#endif
