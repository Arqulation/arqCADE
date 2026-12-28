/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Eight dots at once, in a vector that GCC and Clang make SSE2's or NEON's, or plain code where a processor has neither: one source, and the same bytes
// from all of them.

#ifndef ARQCADE_SIMD_H
#define ARQCADE_SIMD_H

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

// The same out of a number, the first one the lowest. (Between zeros, and not as dotsWide does it: GCC 10 would take the bytes one by one.)
static inline Dots dotsBytes(uint64_t eight) {
	typedef uint8_t Bytes __attribute__((vector_size(16)));
	typedef uint64_t Halves __attribute__((vector_size(16)));
	Bytes const bytes = (Bytes) (Halves) { eight, 0 }, zeros = { 0 };
#ifdef __clang__
	return (Dots) __builtin_shufflevector(bytes, zeros, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
#else
	return (Dots) __builtin_shuffle(bytes, zeros, (Bytes) { 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23 });
#endif
}

// Dots that have a byte each, the last one first if that is asked for
static inline Dots dotsTurned(const uint8_t at[8], bool flip) {
	uint64_t eight;
	memcpy(&eight, at, sizeof(eight));
	return dotsBytes(flip ? __builtin_bswap64(eight) : eight);
}

// Sets bits in eight bytes
static inline void dotsMark(uint8_t to[8], Dots bits) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	Bytes b;
	memcpy(&b, to, sizeof(b));
	b |= __builtin_convertvector(bits, Bytes);
	memcpy(to, &b, sizeof(b));
}

static inline Dots dotsPick(Dots where, Dots one, Dots other) {
	return (one & where) | (other & ~where);
}

// Sixteen dots that have a byte each, over what is there: those of a tile that aren't clear, where nothing of a greater depth is
static inline void dotsRow(const uint8_t from[16], bool flip, uint16_t color, uint8_t depth, uint16_t* dots, uint8_t* front) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	typedef int8_t Signs __attribute__((vector_size(8)));
	for (unsigned half = 0; half < 2; half++) {
		uint64_t eight;
		memcpy(&eight, from + 8 * (half ^ flip), sizeof(eight));
		eight = flip ? __builtin_bswap64(eight) : eight;
		Bytes d, f;
		memcpy(&d, &eight, sizeof(d)), memcpy(&f, front + 8 * half, sizeof(f));
		Bytes const seen = (Bytes) (d != 0) & (Bytes) (f <= depth);
		f = (f & ~seen) | (seen & depth);
		memcpy(front + 8 * half, &f, sizeof(f));
		typedef int16_t Wide __attribute__((vector_size(16)));
		Dots const where = (Dots) __builtin_convertvector((Signs) seen, Wide), over = __builtin_convertvector(d, Dots) + color;
		dotsStore(dots + 8 * half, (over & where) | (dotsLoad(dots + 8 * half) & ~where));
	}
}

// Dots of one color and priority, which is in the upper four bits of `look`, over what is there: where they aren't clear, and no dot of a higher priority is
static inline Dots dotsOver(Dots dots, uint16_t look, Dots below) {
	Dots const above = dots | look;
	return dotsPick((Dots) (dots != 0) & (Dots) (above >= (below & 0xF000)), above, below);
}

// Eight dots of the picture by their halves: blue and green, and red
static inline void dotsPixels(uint32_t* to, Dots low, Dots high) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#ifdef __clang__
	Dots const one = __builtin_shufflevector(low, high, 0, 8, 1, 9, 2, 10, 3, 11), two = __builtin_shufflevector(low, high, 4, 12, 5, 13, 6, 14, 7, 15);
#else
	Dots const one = __builtin_shuffle(low, high, (Dots) { 0, 8, 1, 9, 2, 10, 3, 11 }), two = __builtin_shuffle(low, high, (Dots) { 4, 12, 5, 13, 6, 14, 7, 15 });
#endif
	memcpy(to, &one, sizeof(one)), memcpy(to + 4, &two, sizeof(two));
#else
	for (unsigned i = 0; i < 8; i++) {
		to[i] = (uint32_t) high[i] << 16 | low[i];
	}
#endif
}

// Eight colors of 5 bits each, red the highest, as the picture has them
static inline void dotsColors(uint32_t* to, Dots c) {
	Dots const red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
	Dots const high = red << 3 | red >> 2, low = (green << 3 | green >> 2) << 8 | blue << 3 | blue >> 2;
	dotsPixels(to, low, high);
}

// Eight dots the other way around
static inline Dots dotsReversed(Dots d) {
#ifdef __clang__
	return __builtin_shufflevector(d, d, 7, 6, 5, 4, 3, 2, 1, 0);
#else
	return __builtin_shuffle(d, (Dots) { 7, 6, 5, 4, 3, 2, 1, 0 });
#endif
}

// A line's dots over what is there: all of them, or those that aren't 0; and a bit in `over` for each that is taken
static inline void dotsTake(uint16_t* restrict line, uint8_t* restrict over, const uint16_t* restrict from, int width, bool whole, uint8_t bit) {
	typedef uint8_t Marks __attribute__((vector_size(8)));
	if (whole) {
		memcpy(line, from, (size_t) width * sizeof(*line));
		for (int i = 0; i < width; i++) {
			over[i] |= bit;
		}
		return;
	}
	int i = 0;
	for (; i + 8 <= width; i += 8) {
		Dots const dots = dotsLoad(from + i), seen = (Dots) (dots != 0);
		Marks marks;
		memcpy(&marks, over + i, sizeof(marks));
		marks |= __builtin_convertvector(seen, Marks) & bit;
		memcpy(over + i, &marks, sizeof(marks));
		dotsStore(line + i, dotsPick(seen, dots, dotsLoad(line + i)));
	}
	for (; i < width; i++) {
		line[i] = from[i] ? from[i] : line[i];
		over[i] |= from[i] ? bit : 0;
	}
}

// Eight dots that have a byte each, where their bit is set, the first one's the highest (or from right to left); marks: a byte that each gets, or NULL
static inline void dotsOutlined(const uint8_t from[8], uint8_t outline, bool flip, uint16_t color, uint8_t mark, uint16_t* to, uint8_t* marks) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	static const Dots places[2] = { { 128, 64, 32, 16, 8, 4, 2, 1 }, { 1, 2, 4, 8, 16, 32, 64, 128 } };
	Dots const none = { 0 }, where = (Dots) (((none + outline) & places[flip]) != 0);
	dotsStore(to, dotsPick(where, dotsTurned(from, flip) + color, dotsLoad(to)));
	if (marks) {
		Bytes const b = __builtin_convertvector(dotsPick(where, none + mark, dotsWide(marks)), Bytes);
		memcpy(marks, &b, sizeof(b));
	}
}

#endif
