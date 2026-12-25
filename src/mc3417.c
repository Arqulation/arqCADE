/* Copyright (c) Aaron Giles, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/hc55516.cpp (BSD-3-Clause), and Motorola's MC3417 data sheet. */

#include "mc3417.h"

#include <string.h>

// What a sixteenth of a millisecond leaves of a charge, in 2^-28: 4 ms for the slope's capacitor, 1 ms for the level's
static const int64_t slopeStays = 264273750, levelStays = 252171774;
static const int32_t least = 697932, most = 18377762;  // the slope's ends
static const int32_t loud = 10000;                     // of the level 1

static int32_t part(int64_t value, int64_t of) {
	return (int32_t) ((value * of + (1 << 27)) >> 28);
}

int32_t mc3417Clock(struct Mc3417* c, bool bit, bool isFour) {
	unsigned const mask = isFour ? 15 : 7;
	c->bits = (uint8_t) (c->bits << 1 | bit);
	c->level = part(bit ? c->level - c->slope : c->level + c->slope, levelStays);
	if (!(c->bits & mask) || (c->bits & mask) == mask) {
		c->slope = most - part(most - c->slope, slopeStays);
	} else {
		c->slope = part(c->slope, slopeStays);
		c->slope = c->slope < least ? least : c->slope;
	}
	return (int32_t) (((int64_t) c->level * loud) >> 24);
}

void mc3417Power(struct Mc3417* c) {
	memset(c, 0, sizeof(*c));
}

void mc3417Loaded(struct Mc3417* c) {
	int32_t const far = 1 << 29;  // (it can't get further than sixteen of the steepest slopes)
	c->slope = c->slope < 0 ? 0 : c->slope > most ? most : c->slope;
	c->level = c->level > far ? far : c->level < -far ? -far : c->level;
}
