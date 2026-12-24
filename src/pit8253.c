/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Written after Intel's data sheet of the 8253.

#include "pit8253.h"

#include <string.h>

enum Doing {
	NOTHING,   // no count since the control word, or one that waits for the gate to open (modes 1 and 5)
	LOADS,     // the next clock takes the count over
	FIRST,     // counting: in mode 2 the high part, in mode 3 the high half
	SECOND,    // in mode 2 the one low clock, in mode 3 the low half, in modes 4 and 5 the low clock at the end
	OVER,      // the count is used up, and it counts on from 65,536 with nothing to show for it
};
enum Mode { ON_ZERO, ONE_SHOT, RATE, SQUARE, STROBE, STROBE_BY_GATE };

static enum Mode modeOf(const struct Pit8253Counter* c) {
	unsigned const mode = c->control >> 1 & 7;
	return (enum Mode) (mode > STROBE_BY_GATE ? mode - 4 : mode);
}

static uint32_t countOf(const struct Pit8253Counter* c) {
	if (!(c->control & 1)) {
		return c->count ? c->count : 0x10000;
	}
	uint32_t const n = (c->count >> 12) * 1000u + (c->count >> 8 & 15) * 100u + (c->count >> 4 & 15) * 10u + (c->count & 15);
	return n ? n : 10000;
}

static bool byGate(enum Mode mode) {
	return mode == ONE_SHOT || mode == STROBE_BY_GATE;
}

// A clock has taken the count over, or a round begins again
static void start(struct Pit8253Counter* c) {
	uint32_t const n = countOf(c);
	c->doing = FIRST;
	switch (modeOf(c)) {
	case ON_ZERO: case ONE_SHOT:
		c->out = 0, c->left = n;
		break;
	case RATE:
		c->out = 1, c->left = n > 1 ? n - 1 : 1;
		break;
	case SQUARE:
		c->out = 1, c->left = (n + 1) / 2;
		break;
	default:
		c->out = 1, c->left = n;
		break;
	}
}

// What it was counting to is there
static void next(struct Pit8253Counter* c) {
	enum Mode const mode = modeOf(c);
	bool const second = c->doing == SECOND;
	if (mode == RATE || mode == SQUARE) {
		if (second) {
			start(c);
		} else {
			uint32_t const n = countOf(c);
			c->doing = SECOND, c->out = 0, c->left = mode == RATE || n < 4 ? 1 : n / 2;
		}
	} else if (mode >= STROBE && c->doing == FIRST) {
		c->doing = SECOND, c->out = 0, c->left = 1;
	} else {
		c->doing = OVER, c->out = 1, c->left = second ? 0xFFFF : 0x10000;
	}
}

int64_t pit8253Run(struct Pit8253* p, unsigned counter, int64_t clocks) {
	struct Pit8253Counter* const c = &p->counter[counter];
	int64_t high = 0;
	while (clocks > 0) {
		int64_t some = clocks;
		if (c->doing == LOADS) {
			high += c->out;
			clocks--;
			start(c);
			continue;
		}
		bool const counts = c->doing != NOTHING && (c->gate || byGate(modeOf(c)));
		if (counts && some > c->left) {
			some = c->left;
		}
		high += c->out ? some : 0;
		clocks -= some;
		if (counts) {
			c->left -= (uint32_t) some;
			if (!c->left) {
				next(c);
			}
		}
	}
	return high;
}

uint32_t pit8253Next(const struct Pit8253* p, unsigned counter) {
	const struct Pit8253Counter* const c = &p->counter[counter];
	return c->doing == LOADS ? 1 : c->doing != NOTHING && (c->gate || byGate(modeOf(c))) ? c->left : UINT32_MAX;
}

static void counted(struct Pit8253Counter* c, uint16_t count) {
	enum Mode const mode = modeOf(c);
	c->count = count;
	if (mode == ON_ZERO || mode == STROBE || (c->doing == NOTHING && !byGate(mode))) {
		c->doing = LOADS;  // (the other modes come to a new count by themselves)
	}
}

// The counting element as the program sees it
static uint16_t reads(const struct Pit8253Counter* c) {
	uint32_t left = c->doing == NOTHING || c->doing == LOADS ? countOf(c) : c->left;
	if (c->doing == FIRST || c->doing == SECOND) {
		left = modeOf(c) == SQUARE ? 2 * left : modeOf(c) == RATE && c->doing == FIRST ? left + 1 : left;
	}
	if (c->control & 1) {
		left %= 10000;
		return (uint16_t) (left / 1000 << 12 | left / 100 % 10 << 8 | left / 10 % 10 << 4 | left % 10);
	}
	return (uint16_t) left;
}

void pit8253Write(struct Pit8253* p, unsigned address, uint8_t data) {
	if ((address & 3) == 3) {
		if (data >> 6 == 3) {
			return;            // (the 8254's to read back with)
		}
		struct Pit8253Counter* const c = &p->counter[data >> 6];
		if (!(data & 0x30)) {
			if (!c->holds) {
				c->latched = reads(c), c->holds = 1;
			}
			return;
		}
		c->control = data & 0x3F;
		c->doing = NOTHING, c->half = c->readHalf = c->holds = 0;
		c->out = modeOf(c) != ON_ZERO;
		return;
	}
	struct Pit8253Counter* const c = &p->counter[address & 3];
	switch (c->control >> 4) {
	case 1:
		counted(c, data);
		break;
	case 2:
		counted(c, (uint16_t) (data << 8));
		break;
	default:
		if (!c->half) {
			c->low = data;
			if (modeOf(c) == ON_ZERO) {
				c->doing = NOTHING, c->out = 0;
			}
		} else {
			counted(c, (uint16_t) (data << 8 | c->low));
		}
		c->half ^= 1;
		break;
	}
}

uint8_t pit8253Read(struct Pit8253* p, unsigned address) {
	if ((address & 3) == 3) {
		return 0xFF;
	}
	struct Pit8253Counter* const c = &p->counter[address & 3];
	uint16_t const value = c->holds ? c->latched : reads(c);
	bool const both = c->control >> 4 == 3, high = both ? c->readHalf : c->control >> 4 == 2;
	c->readHalf ^= both;
	c->holds = c->holds && both && c->readHalf;
	return (uint8_t) (high ? value >> 8 : value);
}

void pit8253Gate(struct Pit8253* p, unsigned counter, bool open) {
	struct Pit8253Counter* const c = &p->counter[counter];
	enum Mode const mode = modeOf(c);
	if (open && !c->gate && (byGate(mode) ? c->control != 0 : (mode == RATE || mode == SQUARE) && c->doing != NOTHING)) {
		c->doing = LOADS;
	} else if (!open && (mode == RATE || mode == SQUARE)) {
		c->out = 1;
	}
	c->gate = open;
}

void pit8253Power(struct Pit8253* p) {
	memset(p, 0, sizeof(*p));
	for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
		p->counter[i].control = 0x30, p->counter[i].gate = 1, p->counter[i].left = 1;
	}
}

void pit8253Loaded(struct Pit8253* p) {
	for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
		struct Pit8253Counter* const c = &p->counter[i];
		c->control = (uint8_t) ((c->control & 0x3F) | (c->control & 0x30 ? 0 : 0x30)), c->doing %= OVER + 1;
		c->left = c->left && c->left <= 0x10000 ? c->left : 1;
		c->out &= 1, c->gate &= 1, c->half &= 1, c->readHalf &= 1, c->holds &= 1;
	}
}
