/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What stands between the sound chips and the speaker on a board that filters: in whole numbers, so that every machine gives the same sound.
// Coefficients are in 2^-28, for a sampling rate that the board knows; the samples can be of any scale within 28 bits.

#ifndef ARQCADE_FILTER_H
#define ARQCADE_FILTER_H

#include <stdint.h>

// A resistor and a capacitor: y = b0 x + b1 (the x before) + p (the y before)
struct ArcPole { int32_t x, y; };  // part of a board's state
struct ArcPoleOf { int32_t b0, b1, p; };
static inline int32_t arcPole(struct ArcPole* f, const struct ArcPoleOf* c, int32_t x) {
	int64_t const sum = (int64_t) c->b0 * x + (int64_t) c->b1 * f->x + (int64_t) c->p * f->y;
	f->x = x;
	return f->y = (int32_t) ((sum + (1 << 27)) >> 28);
}

// A low-pass of the second order, as around one amplifier: y = b0 (x + 2 (the x before) + (the one before it)) - a1 (the y before) - a2 (the one before it)
struct ArcPair { int32_t x[2], y[2]; };
struct ArcPairOf { int32_t b0, a1, a2; };
static inline int32_t arcPair(struct ArcPair* f, const struct ArcPairOf* c, int32_t x) {
	int64_t const sum = c->b0 * ((int64_t) x + 2 * (int64_t) f->x[0] + f->x[1]) - (int64_t) c->a1 * f->y[0] - (int64_t) c->a2 * f->y[1];
	f->x[1] = f->x[0], f->x[0] = x;
	f->y[1] = f->y[0];
	return f->y[0] = (int32_t) ((sum + (1 << 27)) >> 28);
}

// A capacitor in the line: what stays is let go, k of the difference with each sample
static inline int32_t arcBlock(int64_t* level, int32_t k, int32_t x) {
	int32_t const y = (int32_t) (x - (*level >> 28));
	*level += (int64_t) y * k;
	return y;
}

#endif
