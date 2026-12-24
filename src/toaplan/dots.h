/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Eight dots at once, in a vector that compilers make NEON's or SSE's.

#ifndef ARQCADE_DOTS_H
#define ARQCADE_DOTS_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef uint16_t Dots __attribute__((vector_size(16)));

static inline Dots dotsLoad(const uint16_t* at) {
	Dots d;
	memcpy(&d, at, sizeof(d));
	return d;
}

static inline void dotsStore(uint16_t* at, Dots d) {
	memcpy(at, &d, sizeof(d));
}

// Dots of four bits, the leftmost in the lowest; or the other way round
static inline Dots dotsOf(uint32_t nibbles, bool flip) {
	static const Dots places[2] = { { 4096, 256, 16, 1, 4096, 256, 16, 1 }, { 1, 16, 256, 4096, 1, 16, 256, 4096 } };
	uint64_t const low = (nibbles & 0xFFFF) * UINT64_C(0x0001000100010001), high = (nibbles >> 16) * UINT64_C(0x0001000100010001);
	uint64_t const four[2] = { flip ? high : low, flip ? low : high };
	Dots d;
	memcpy(&d, four, sizeof(d));
	return d * places[flip] >> 12;
}

// Eight dots in four bytes, the left one of each two in the upper half, put in that order
static inline uint32_t dotsInOrder(const uint8_t at[4]) {
	uint32_t const pairs = at[0] | (uint32_t) at[1] << 8 | (uint32_t) at[2] << 16 | (uint32_t) at[3] << 24;
	return (pairs >> 4 & 0x0F0F0F0F) | (pairs & 0x0F0F0F0F) << 4;
}

// Dots that have a byte each
static inline Dots dotsWide(const uint8_t at[8]) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	Bytes b;
	memcpy(&b, at, sizeof(b));
	return __builtin_convertvector(b, Dots);
}

static inline Dots dotsPick(Dots where, Dots one, Dots other) {
	return (one & where) | (other & ~where);
}

// Dots of one color and priority, which is in the upper four bits of `look`, over what is there: where they aren't clear, and no dot of a higher priority is
static inline Dots dotsOver(Dots dots, uint16_t look, Dots below) {
	Dots const above = dots | look;
	return dotsPick((Dots) (dots != 0) & (Dots) (above >= (below & 0xF000)), above, below);
}

#endif
