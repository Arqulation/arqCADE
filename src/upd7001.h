/* Copyright (c) AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/upd7001.cpp (BSD-3-Clause). */

// NEC's uPD7001: an analog-to-digital converter of eight bits, given out one by one, the highest first. It measures as soon as it is no longer
// selected, and pulls its line low when it is done; selected again, it gives the bits on that line. Its choice of four inputs isn't here: only the first
// is ever wired.

#ifndef ARQCADE_UPD7001_H
#define ARQCADE_UPD7001_H

#include <stdbool.h>
#include <stdint.h>

enum { UPD7001_MEASURES = 56, UPD7001_OPENS = 5 };  // clocks
struct Upd7001 {               // part of a board's state
	int64_t since;             // it was selected or let go, in its clocks
	uint8_t selected, clock, bit, shift, measured;
	uint8_t spare[3];
};

static inline bool upd7001Done(const struct Upd7001* u, int64_t now) {
	return !u->selected && u->measured && now - u->since >= UPD7001_MEASURES;
}

static inline void upd7001Set(struct Upd7001* u, bool off, bool clock, uint8_t level, int64_t now) {  // level: what is on the input
	if (off == u->selected) {
		if (!off && upd7001Done(u, now)) {
			u->shift = level;
		}
		u->selected = !off, u->since = now, u->measured = 1;
	}
	if (u->selected && !clock && u->clock) {
		u->bit = u->shift >> 7;
	} else if (u->selected && clock && !u->clock) {
		u->shift = (uint8_t) (u->shift << 1);
	}
	u->clock = clock;
}

static inline bool upd7001Line(const struct Upd7001* u, int64_t now) {
	return u->selected ? now - u->since < UPD7001_OPENS || u->bit : !upd7001Done(u, now);
}

static inline void upd7001Frame(struct Upd7001* u, int64_t clocks) {  // so many went by
	u->since = u->since > -1000 ? u->since - clocks : u->since;
}

#endif
