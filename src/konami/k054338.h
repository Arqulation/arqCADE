/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k054338.cpp (BSD-3-Clause). */

// Konami's 054338, which puts the picture together from the colors that the other chips give it: a color behind everything, three shadows (or lights)
// that add a number of their own to each of a color's parts, and the share of what lies in front where two dots are mixed.

#ifndef ARQCADE_K054338_H
#define ARQCADE_K054338_H

#include <stdbool.h>
#include <stdint.h>

enum { K054338_REGISTERS = 16, K054338_WHOLE = 31 };
enum { K054338_CONTROL = 15, K054338_ON = 0x01, K054338_MIXES = 0x02, K054338_SHADOWS_FIRST = 0x04, K054338_AROUND = 0x20 };  // the last register's bits

struct K054338 {           // part of a board's state
	uint16_t registers[K054338_REGISTERS];
};
static inline uint32_t k054338Behind(const struct K054338* k) {
	return (k->registers[0] & 0xFFu) << 16 | k->registers[1];
}
// What a mix is of, 1 to 3: how much of the front dot, of 31, and whether the back one is added whole instead of what remains
struct K054338Mix {
	uint8_t share;
	bool adds;
};
static inline struct K054338Mix k054338Mix(const struct K054338* k, unsigned which) {
	unsigned const byte = k->registers[13 + (which >> 1)] >> (which & 1 ? 0 : 8) & 0xFF;
	return (struct K054338Mix) { byte & 31, byte & 32 };
}

struct K054338Shadow {
	int add[3];            // to red, green and blue
	bool around;           // what is more than 255 or less than 0 isn't cut off
};
static inline struct K054338Shadow k054338Shadow(const struct K054338* k, unsigned which) {  // 1 to 3
	struct K054338Shadow s = { .around = k->registers[K054338_CONTROL] & K054338_AROUND };
	for (unsigned i = 0; i < 3; i++) {
		int const word = k->registers[2 + 3 * (which - 1) + i] & 0x1FF;
		s.add[i] = word - (word & 0x100 ? 0x200 : 0);
	}
	return s;
}
// (MAME looks a shadowed color up by five bits of each part.)
static inline uint32_t k054338Shade(const struct K054338Shadow* s, uint32_t color, bool five) {
	uint32_t shaded = 0;
	for (unsigned i = 0; i < 3; i++) {
		int part = color >> (16 - 8 * i) & 0xFF;
		part = (five ? (part & 0xF8) | part >> 5 : part) + s->add[i];
		part = s->around ? part & 0xFF : part < 0 ? 0 : part > 255 ? 255 : part;
		shaded = shaded << 8 | (uint32_t) part;
	}
	return shaded;
}
static inline uint32_t k054338Mixed(struct K054338Mix mix, uint32_t front, uint32_t back) {
	uint32_t mixed = 0;
	for (unsigned shift = 0; shift < 24; shift += 8) {
		unsigned const a = (front >> shift & 0xFF) * mix.share, b = (back >> shift & 0xFF) * (mix.adds ? K054338_WHOLE : (unsigned) K054338_WHOLE - mix.share);
		unsigned const part = (a + b + K054338_WHOLE / 2) / K054338_WHOLE;
		mixed |= (part > 255 ? 255u : part) << shift;
	}
	return mixed;
}
// (As MAME reckons, which knows no adding)
static inline uint32_t k054338MixedMame(struct K054338Mix mix, uint32_t front, uint32_t back) {
	unsigned const level = mix.share << 3 | mix.share >> 2;
	uint32_t mixed = 0;
	for (unsigned shift = 0; shift < 24; shift += 8) {
		mixed |= ((front >> shift & 0xFF) * level + (back >> shift & 0xFF) * (256 - level)) >> 8 << shift;
	}
	return level == 255 ? front : mixed;
}

#endif
