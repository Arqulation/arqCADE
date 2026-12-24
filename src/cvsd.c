/* Copyright (c) Aaron Giles, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/hc55516.cpp (BSD-3-Clause), which thanks Zonn Moore. */

#include "cvsd.h"

#include <string.h>

enum { SLOPE = 0xFFF, SLOPE_TOP = 0xFC0, SLOPE_SHIFT = 6, SLOPE_LESS = 0xFC1, LEAK_SHIFT = 4, SAME = 7, LIMIT = 0x180, LEAST = 2 };

static int32_t ten(int32_t value) {  // of ten bits, the highest the sign
	return ((value & 0x3FF) ^ 0x200) - 0x200;
}

static int32_t out(const struct ArcCvsd* c) {
	return c->level * 64 + ((((unsigned) c->level & 0x3FF) ^ 0x200) >> 4);
}

// Near either end it doesn't move any further that way, and its slope stays as it is.
static bool frozen(const struct ArcCvsd* c) {
	return c->bit ? c->level <= -LIMIT : c->level >= LIMIT;
}

void arcCvsdPower(struct ArcCvsd* c) {
	memset(c, 0, sizeof(*c));
	c->slope = 0x3F;  // (as it is after its FZ pin has been low for a while)
}

int32_t arcCvsdRise(struct ArcCvsd* c, bool bit) {
	c->bit = bit;
	bool const still = frozen(c);
	c->bits = (uint8_t) (c->bits << 1 | (c->quiet ? !(c->bits & 1) : bit));
	if (!still) {
		unsigned const last = c->bits & SAME;
		c->slope = (c->slope + ((~(unsigned) c->slope & SLOPE_TOP) >> SLOPE_SHIFT) + (last && last != SAME ? SLOPE_LESS : 0)) & SLOPE;
		c->level = (int16_t) ten(c->level + (~c->level >> LEAK_SHIFT) + 1);
	}
	return out(c);
}

int32_t arcCvsdFall(struct ArcCvsd* c) {
	if (!frozen(c)) {
		int32_t const step = c->slope >> SLOPE_SHIFT > LEAST ? c->slope >> SLOPE_SHIFT : LEAST;
		c->level = (int16_t) ten(c->level + (c->bits & 1 ? -step : step));
	}
	return out(c);
}

void arcCvsdLoaded(struct ArcCvsd* c) {
	c->level = (int16_t) ten(c->level);
	c->slope &= SLOPE, c->bit &= 1, c->quiet &= 1;
}
