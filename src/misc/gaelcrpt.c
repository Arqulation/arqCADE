/* Copyright (c) Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/gaelcrpt.cpp (BSD-3-Clause). */

#include "gaelcrpt.h"

enum { BUS_CYCLE = 4 };         // of the 68000: the halves of a longword come right after each other

#define B(v, n) ((v) >> (n) & 1u)

static unsigned ordered(unsigned word, const uint8_t from[16]) {
	unsigned out = 0;
	for (unsigned i = 0; i < 16; i++) {
		out = out << 1 | B(word, from[i]);
	}
	return out;
}

static uint16_t decipher(unsigned one, unsigned two, unsigned w, unsigned p, unsigned word) {  // w and p: the word before, as written and plain
	static const uint8_t first[4][16] = {
		{ 1, 2, 0, 14, 12, 15, 4, 8, 13, 7, 3, 6, 11, 5, 10, 9 }, { 14, 10, 4, 15, 1, 6, 12, 11, 8, 0, 9, 13, 7, 3, 5, 2 },
		{ 2, 13, 15, 1, 12, 8, 14, 4, 6, 0, 9, 5, 10, 7, 3, 11 }, { 3, 8, 1, 13, 14, 4, 15, 0, 10, 2, 7, 12, 6, 11, 9, 5 },
	};
	static const uint8_t last[16] = { 2, 6, 0, 11, 14, 12, 7, 10, 5, 4, 8, 3, 9, 1, 13, 15 };
	unsigned const kind = B(p, 12) << 1 | B(p, 2);
	unsigned out = ordered(word, first[B(p, 8) << 1 | B(p, 7)]) ^ two, k;
	switch (kind) {
	case 0: k = 0x3A; break;
	case 1: k = B(p, 0) | B(p, 1) << 1 | B(p, 1) << 2 | B(w, 3) << 3 | B(w, 8) << 4 | B(w, 15) << 5; break;
	case 2: k = B(w, 5) | B(p, 5) << 1 | B(w, 7) << 2 | B(w, 3) << 3 | B(w, 13) << 4 | B(w, 14) << 5; break;
	default: k = B(w, 0) | B(w, 9) << 1 | B(w, 6) << 2 | B(p, 4) << 3 | B(w, 2) << 4 | B(p, 11) << 5; break;
	}
	k ^= one;
	out = ((out & 0xFFC0) | ((out + k) & 0x3F)) ^ one;
	switch (kind) {
	case 0: k = B(word, 9) | B(out, 2) << 1 | B(word, 5) << 2 | B(out, 5) << 3 | B(out, 4) << 4; break;
	case 1: k = B(p, 2) | B(w, 4) << 1 | B(p, 14) << 2 | B(out, 1) << 3 | B(p, 12) << 4; break;
	case 2: k = B(w, 6) | B(p, 6) << 1 | B(p, 15) << 2 | B(out, 0) << 3 | B(p, 7) << 4; break;
	default: k = B(p, 2) | B(p, 9) << 1 | B(w, 5) << 2 | B(p, 1) << 3 | B(w, 10) << 4; break;
	}
	k ^= one;
	out = (out & 0x3F) | ((out + (k << 6)) & 0x7C0) | ((out + (k << 11)) & 0xF800);
	return (uint16_t) ordered(out ^ (one << 6 | one << 11), last);
}

uint16_t gaelcoPlain(struct GaelcoCipher* c, unsigned one, unsigned two, uint32_t address, uint16_t data, int64_t clock) {
	if (c->place == address && clock - c->clock <= BUS_CYCLE && clock >= c->clock) {
		c->place = 0;
		return decipher(one, two, c->written, c->plain, data);
	}
	c->clock = clock, c->place = address + 2;
	c->written = data;
	return c->plain = decipher(one, two, 0, 0, data);
}
