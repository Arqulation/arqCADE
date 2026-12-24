/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/x1_012.cpp (BSD-3-Clause). */

// Seta's X1-012, with the X1-011 that mixes its dots into the picture: a layer of 1024 x 512 dots, made of tiles of 16 x 16. It has two maps, one of
// which is shown. Tiles have 4 or 6 bits to a dot; those of 6 can take their colors in two ways, which are the board's.

#ifndef ARQCADE_X1012_H
#define ARQCADE_X1012_H

#include <stdbool.h>
#include <stdint.h>

enum { X1012_MAPS = 0x2000, X1012_WIDTH = 512 };  // words of its RAM; and dots from one line of the picture to the next
struct X1012 {                        // part of a board's state
	uint16_t map[X1012_MAPS];         // two maps; each has its tiles' numbers and turns first, then their colors
	uint16_t control[3];              // how far the layer is moved, across and down; bit 3: the second map; bit 4: the second way to colors
	uint16_t spare;
};
struct X1012Colors {
	uint16_t first;                   // in the palette
	uint8_t color, dot;               // the bits of a tile's color, whose steps are of 16, and of a dot that are added to it
};
struct X1012Wiring {
	const uint8_t* tiles;             // 256 dots each
	uint32_t count;
	struct X1012Colors colors[2];
	int16_t left, leftTurned;         // how far the board has moved the layer already; and the same for a picture that is turned over
	uint16_t top, bottom, width;      // the lines and dots of the picture that are seen
	uint16_t shades;                  // the second palette, for a layer that shades what is under it
	uint16_t (*number)(uint16_t code);  // on boards that have more tiles than the map can number, or NULL
};
enum X1012How { X1012_WHOLE, X1012_OVER, X1012_SHADES };  // dots of 0 are drawn too; or not; or not, and those of the last color only darken

static inline void x1012Write(struct X1012* x, unsigned word, uint16_t data, uint16_t mask) {  // the three control words
	x->control[word % 3] = (uint16_t) ((x->control[word % 3] & ~mask) | (data & mask));
}
// The lines from `from` up to `to`, without it, over what is there
void x1012Draw(const struct X1012* x, const struct X1012Wiring* w, bool turned, enum X1012How how, int from, int to, uint16_t picture[][X1012_WIDTH]);

#endif
