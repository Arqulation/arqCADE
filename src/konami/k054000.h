/* Copyright (c) David Haywood, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k054000.cpp (BSD-3-Clause). */

// Konami's 054000: a program gives it the centers and half the sizes of two rectangles, and it says whether they are apart.

#ifndef ARQCADE_K054000_H
#define ARQCADE_K054000_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { K054000_REGISTERS = 32 };
struct K054000 {                       // part of a board's state
	uint8_t registers[K054000_REGISTERS];
};

// What a register is: the first of three for a center (the first rectangle's are followed by a number to add to it), or a half size
enum { K054000_X = 1, K054000_WIDTH = 6, K054000_HEIGHT = 7, K054000_Y = 9, K054000_WIDTH_2 = 14, K054000_HEIGHT_2 = 15, K054000_Y_2 = 17, K054000_X_2 = 21,
	K054000_APART = 24 };

static inline void k054000Power(struct K054000* k) {
	memset(k, 0, sizeof(*k));
	k->registers[K054000_WIDTH] = k->registers[K054000_HEIGHT] = k->registers[K054000_WIDTH_2] = k->registers[K054000_HEIGHT_2] = 1;
}

static inline void k054000Write(struct K054000* k, unsigned n, uint8_t data) {
	k->registers[n & (K054000_REGISTERS - 1)] = data;
}

static inline bool k054000Apart(const uint8_t* first, const uint8_t* second, unsigned size, unsigned size2) {
	int32_t const a = (first[0] << 16 | first[1] << 8 | first[2]) + (int8_t) first[3], b = second[0] << 16 | second[1] << 8 | second[2], away = a - b;
	return away > 511 || away <= -1024 || (unsigned) ((away < 0 ? -away : away) & 0x1FF) > ((size + size2) & 0x1FF);
}

static inline uint8_t k054000Read(const struct K054000* k, unsigned n) {
	const uint8_t* const r = k->registers;
	return (n & (K054000_REGISTERS - 1)) == K054000_APART && (k054000Apart(&r[K054000_X], &r[K054000_X_2], r[K054000_WIDTH], r[K054000_WIDTH_2])
		|| k054000Apart(&r[K054000_Y], &r[K054000_Y_2], r[K054000_HEIGHT], r[K054000_HEIGHT_2]));
}

#endif
