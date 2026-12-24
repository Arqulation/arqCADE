/* Copyright (c) Sean Gonsalves
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k007452.cpp (BSD-3-Clause). */

// Konami's 007452 multiplies two bytes and divides one word by another, as soon as the last byte of either is written.

#ifndef ARQCADE_KONAMI_K007452_H
#define ARQCADE_KONAMI_K007452_H

#include <stdint.h>

enum { K007452_FACTOR = 1, K007452_DIVIDEND = 5 };  // the bytes that begin it
struct K007452 {                 // part of a board's state
	uint8_t registers[6];        // two factors; the divisor and what is divided, the upper bytes first
	uint8_t results[6];          // the product, the remainder and the quotient, the lower bytes first
};

static inline uint8_t k007452Read(const struct K007452* k, unsigned n) {
	n &= 7;
	return n < 6 ? k->results[n] : 0;
}

static inline void k007452Result(struct K007452* k, unsigned n, unsigned word) {
	k->results[n] = (uint8_t) word, k->results[n + 1] = (uint8_t) (word >> 8);
}

static inline void k007452Write(struct K007452* k, unsigned n, uint8_t data) {
	uint8_t* const r = k->registers;
	n &= 7;
	if (n >= 6) {
		return;
	}
	r[n] = data;
	if (n == K007452_FACTOR) {
		k007452Result(k, 0, (unsigned) r[0] * r[1]);
	} else if (n == K007452_DIVIDEND) {
		unsigned const by = (unsigned) (r[2] << 8 | r[3]), what = (unsigned) (r[4] << 8 | r[5]);
		k007452Result(k, 2, by ? what % by : 0);
		k007452Result(k, 4, by ? what / by : 0xFFFF);
	}
}

#endif
