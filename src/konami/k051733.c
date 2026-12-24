/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k051733.cpp (BSD-3-Clause). */

#include "k051733.h"

#include <stdlib.h>
#include <string.h>

enum { FIRST = 0, SECOND = 2, SQUARE = 4, NEAR = 6, Y1 = 8, X1 = 10, Y2 = 12, X2 = 14, PULSES = 16, ASKS = 18 };

void k051733Power(struct K051733* k) {
	memset(k, 0, sizeof(*k));
	k->random = 0xFF;
}

static uint16_t word(const struct K051733* k, unsigned n) {
	return (uint16_t) (k->registers[n] << 8 | k->registers[n + 1]);
}

static void turn(struct K051733* k) {
	k->random = (uint16_t) (k->random << 1 | ((k->random >> 1 ^ k->random >> 8 ^ k->random >> 12) & 1));
}

static uint32_t root(uint32_t of) {
	uint32_t sum = 0;
	for (uint32_t bit = 1u << 15; bit; bit >>= 1) {
		sum |= (uint64_t) (sum | bit) * (sum | bit) <= of ? bit : 0;
	}
	return sum & ~1u;
}

// The eighth of a circle that the second object is in, as the first one sees it; FF if it isn't near
static uint8_t side(const struct K051733* k) {
	int const dx = word(k, X2) - word(k, X1), dy = word(k, Y2) - word(k, Y1), near = word(k, NEAR);
	if (abs(dx) > near || abs(dy) > near) {
		return 0xFF;
	}
	if (dy <= 0) {
		return dx <= 0 ? dy >= dx ? 0 : 6 : dy >= -dx ? 4 : 7;
	}
	return dx <= 0 ? dy > -dx ? 2 : 1 : dy > dx ? 3 : 5;
}

uint8_t k051733Read(struct K051733* k, unsigned n) {
	uint8_t const random = (uint8_t) k->random;
	int const first = (int16_t) word(k, FIRST), second = (int16_t) word(k, SECOND);
	unsigned const shift = n & 1 ? 0 : 8;
	turn(k);
	switch (n & 7) {
	case 0: case 1: return (uint8_t) (second ? first / second >> shift : 0);
	case 2: case 3: return (uint8_t) ((second ? first % second : first) >> shift);
	case 4: case 5: return (uint8_t) (root((uint32_t) word(k, SQUARE) << 16) >> shift);
	case 6: return random;
	default: return side(k);
	}
}

void k051733Write(struct K051733* k, unsigned n, uint8_t data) {
	k->registers[n & (K051733_REGISTERS - 1)] = data;
	turn(k);
}

bool k051733Pulse(struct K051733* k) {
	if (k->left--) {
		return false;
	}
	k->left = word(k, PULSES);
	return k->registers[ASKS] & 1;
}
