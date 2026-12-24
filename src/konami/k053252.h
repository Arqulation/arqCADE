/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/k053252.cpp (LGPL-2.1+). */

// Konami's 053252 makes a board's picture timing and two interrupts. The programs give it numbers that fit their board, which has the same ones
// in its table: what it is asked for here is the line that the beam is at, and what a program writes tells the board which interrupt is done with.

#ifndef ARQCADE_K053252_H
#define ARQCADE_K053252_H

#include <stdint.h>

enum { K053252_REGISTERS = 16, K053252_LINES = 8, K053252_DONE_1 = 14, K053252_DONE_2 = 15 };
struct K053252 {                       // part of a board's state
	uint8_t registers[K053252_REGISTERS];
};

static inline void k053252Write(struct K053252* k, unsigned n, uint8_t data) {
	k->registers[n & (K053252_REGISTERS - 1)] = data;
}

static inline uint8_t k053252Read(const struct K053252* k, unsigned n, unsigned line) {
	const uint8_t* const r = k->registers;
	unsigned const lines = ((unsigned) (r[K053252_LINES] << 8 | r[K053252_LINES + 1]) & 0x1FF) + 1, count = line - lines;
	n &= K053252_REGISTERS - 1;
	return n == K053252_DONE_1 ? count >> 8 & 1 : n == K053252_DONE_2 ? (uint8_t) count : r[n];
}

#endif
