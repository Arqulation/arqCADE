/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053251.cpp (BSD-3-Clause). */

// Konami's 053251: of five sources of dots it lets the one through whose number is the lowest, and puts the number of its first color before it.

#ifndef ARQCADE_K053251_H
#define ARQCADE_K053251_H

#include <stdint.h>

struct K053251 {           // part of a board's state
	uint8_t registers[16]; // 0 to 4: a source's number, unless the board gives it one
};
static inline void k053251Write(struct K053251* k, unsigned n, uint8_t data) {
	k->registers[n & 15] = data & 0x3F;
}
static inline unsigned k053251Priority(const struct K053251* k, unsigned source) {
	return k->registers[source];
}
// A source's first color, in 16s
static inline unsigned k053251Colors(const struct K053251* k, unsigned source) {
	return source < 3 ? 32u * (k->registers[9] >> (2 * source) & 3) : 16u * (k->registers[10] >> (3 * (source - 3)) & 7);
}

// What a board with maps of tiles and sprites makes of it for a picture
enum { K053251_MAPS = 3, K053251_MOST = 5 };
struct K053251Order {
	unsigned colors[K053251_MOST], sprites;  // the maps' and the sprites' first colors, in 16s
	unsigned number[K053251_MOST];           // the maps', from the back to the front
	uint8_t map[K053251_MOST];               // and which they are
	uint8_t maps;                            // how many there are
};
// Puts the numbers and the maps in order. Of two maps with the same number the one named later is behind, unless there are only three. (As in MAME.)
void k053251Sort(struct K053251Order* o);
// All of it for a board with three. `source`: each map's place at the chip, whose first is the color behind everything and whose second the sprites
void k053251Order(struct K053251Order* o, const struct K053251* k, const uint8_t source[K053251_MAPS]);
// The maps that hide a sprite with this number, if they leave 1, 2, 4 ... as their marks from the back to the front
uint32_t k053251Under(const struct K053251Order* o, unsigned number);

#endif
