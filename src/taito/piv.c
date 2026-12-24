/* Copyright (c) David Graves
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/wgp.cpp (BSD-3-Clause). */

#include "piv.h"

#include <string.h>

enum { SQUARE = 320, ABOVE = 24 };  // what is drawn before it is turned, and how many of its lines are above the picture's line 0
enum { LAYERS = 3, ORDER = 6, ZOOM = 8, SWAPPED = 0x2D, SAME_SIZE = 0x7F, SIDE = 1024, SHOWN = 0xE00, SHOWN_COUNT = 0x200, SPRITES = 0x6000 };
enum { BACK = 1, ROAD = 2, TAKEN = 0x80 };  // what is in `over`: that a dot is one of the second or the third background's, or a sprite's

void pivTurn(struct Piv* p, unsigned n, uint16_t data) {
	if (n & 1) {
		p->turnAt = data & 7;
	} else {
		p->turn[p->turnAt & 7] = data;
	}
}

// A place across has 5 bits that go unused in its middle: a tile has 32 of them, for its 16 dots.
static unsigned across(uint16_t place) {
	return (place & 0xFFE0u) >> 1 | (place & 15);
}

// (y: a line of the picture; those above and below it are only seen when it is turned)
static void layerLine(const struct Piv* p, const struct PivRom* rom, unsigned layer, int y, bool whole, uint16_t* line, uint8_t* over, uint8_t bit) {
	uint32_t const stepY = 0x10000u - ((uint32_t) (p->control[ZOOM + layer] & 0xFF) - SAME_SIZE) * 512;
	unsigned const row = (((uint32_t) p->control[3 + layer] << 16) + (uint32_t) (16 + y) * stepY) >> 16 & (SIDE - 1);
	const uint16_t* const numbers = p->ram + 0x1000 + layer * 0x1000 + (row >> 4) * 64;
	const uint16_t* const looks = numbers + 0x8000;
	uint16_t const look = p->ram[0x4400 + layer * 0x400 + row];
	uint16_t const colors = (uint16_t) (((look >> 8 & 15) << 1 | (look >> 8 & 0xE0)) << 4);
	uint32_t const step = 0x10000u - ((uint32_t) (look & 0xFF) - SAME_SIZE) * 256;
	uint32_t x = (across((uint16_t) -p->control[layer]) + 32 - (across(p->ram[0x5000 + layer * 0x1000 + row]) & (SIDE - 1))) << 16;
	unsigned tile = ~0u;
	uint64_t dots = 0;
	uint16_t color = 0;
	for (int i = 0; i < PIV_WIDTH; i++, x += step) {
		unsigned const at = x >> 16 & (SIDE - 1);
		if (at >> 4 != tile) {
			tile = at >> 4;
			uint16_t const own = looks[tile];
			memcpy(&dots, rom->tiles + (numbers[tile] & 0x3FFFu) % rom->tileCount * 128 + (own & 0x80 ? ~row & 15 : row & 15) * 8, 8);
			if (own & 0x40) {
				dots = __builtin_bswap64(dots);
				dots = (dots >> 4 & 0x0F0F0F0F0F0F0F0F) | (dots & 0x0F0F0F0F0F0F0F0F) << 4;
			}
			color = (uint16_t) (((own & 0x3F) << 4) + colors);
		}
		unsigned const dot = dots >> (4 * (at & 15)) & 15;
		if (dot || whole) {
			line[i] = (uint16_t) (color + dot);
			over[i] |= bit;
		}
	}
}

// A piece at any size: a sprite's own dots that are under something keep the later sprites out all the same
static void piece(const uint8_t* from, uint16_t color, int x, int y, int w, int h, int top, int bottom, uint8_t under, uint16_t to[][PIV_WIDTH], uint8_t over[][PIV_WIDTH]) {
	if (w < 1 || h < 1 || x >= PIV_WIDTH || x + w <= 0 || y >= bottom || y + h <= top) {
		return;
	}
	int const stepX = (16 << 16) / w, stepY = (16 << 16) / h;
	int const firstX = x < 0 ? -x : 0, endX = x + w > PIV_WIDTH ? PIV_WIDTH - x : w;
	for (int j = y < top ? top - y : 0; j < h && y + j < bottom; j++) {
		uint64_t dots;
		memcpy(&dots, from + (j * stepY >> 16) * 8, 8);
		uint16_t* const line = to[y + j + ABOVE];
		uint8_t* const mark = over[y + j + ABOVE];
		for (int i = firstX; dots && i < endX; i++) {
			unsigned const dot = dots >> ((i * stepX >> 16) * 4) & 15;
			if (dot && !(mark[x + i] & TAKEN)) {
				if (!(mark[x + i] & under)) {
					line[x + i] = color | (uint16_t) dot;
				}
				mark[x + i] |= TAKEN;
			}
		}
	}
}

// A list has the numbers of those that are shown, the last in front. Each has its place, where the list of its pieces is, and how
// large it is; two words more are for its own angle, which nothing here uses yet. Its pieces are four squares of four.
static void sprites(const struct Piv* p, const struct PivRom* rom, int top, int bottom, uint16_t to[][PIV_WIDTH], uint8_t over[][PIV_WIDTH]) {
	const uint16_t* const all = p->objects + SPRITES;
	for (int k = SHOWN_COUNT - 1; k >= 0; k--) {
		uint16_t const number = all[SHOWN + k];
		const uint16_t* const s = all + ((unsigned) number << 3 & 0xFFF);
		if (!number || (s[4] == 0xFFF6 && !s[5])) {
			continue;
		}
		int const size = (s[3] & 0x1FF) + 1, x = (int16_t) s[0], y = (int16_t) s[1] - 4 - (0x40 - size) / 4;
		unsigned const first = (s[2] & 0x3FFFu) * 2;
		if (first + 32 > SPRITES) {
			continue;
		}
		const uint16_t* const list = p->objects + first;
		// (What tells a sprite of four pieces from one of sixteen isn't known: these two words of its list are never like this in the others.)
		bool const small = list[10] > 0 && list[10] <= 8 && list[12] > 0 && list[12] <= 8;
		int const parts = small ? 2 : 4;
		for (unsigned i = 0; i < (small ? 4u : 16u); i++) {
			int const across = (int) ((i & 1) | (i >> 1 & 2)), down = (int) ((i >> 1 & 1) | (i >> 2 & 2));
			int const left = x + across * size / parts, high = y + down * size / parts;
			int const w = x + (across + 1) * size / parts - left, h = y + (down + 1) * size / parts - high;
			uint16_t const code = list[2 * i], look = list[2 * i + 1];
			piece(rom->pieces + code % rom->pieceCount * 128, (uint16_t) ((look & 15) << 4), left, high, w, h, top, bottom, look & 0x20 ? BACK | ROAD : 0, to, over);
		}
	}
}

// The square is turned about its middle, and made larger or smaller, by four numbers: where in it the raster's counters are 0, in 16ths of
// a dot, and how far it is from one dot to the next, as a cosine and a sine that 4096 is the whole of. At life size the picture's
// first dot is 101 3/16 counts from there, and its line 0 is 11 1/2: that is what the programs reckon with, and the middle of the
// picture is always the middle of the square. (Two numbers more are set only while a race's map spins in: they look like a second
// scale, which goes from nothing to life size there. It isn't known of what, and they are left alone.)
static void turned(const struct Piv* p, int top, uint16_t from[][PIV_WIDTH], uint16_t to[][PIV_WIDTH]) {
	int32_t const cosine = (int16_t) p->turn[2], sine = (int16_t) p->turn[3];
	int32_t const right = 16 * 101 + 3 + 8, down = 16 * 11 + 8 + 8;  // (and half a dot, for a dot's middle)
	for (int y = top; y < PIV_LINES; y++) {
		int32_t x16 = (int16_t) p->turn[0] * 4096 + right * cosine - (16 * y + down) * sine;
		int32_t y16 = (int16_t) p->turn[1] * 4096 + right * sine + (16 * y + down) * cosine;
		for (int x = 0; x < PIV_WIDTH; x++, x16 += 16 * cosine, y16 += 16 * sine) {
			uint32_t const column = (uint32_t) (x16 >> 16), row = (uint32_t) (y16 >> 16);
			to[y][x] = column < SQUARE && row < SQUARE ? from[row][column] : 0;
		}
	}
}

void pivShow(const struct Piv* p, const struct PivRom* rom, int top, bool upright, uint16_t picture[PIV_LINES][PIV_WIDTH]) {
	static uint16_t square[SQUARE][PIV_WIDTH];
	static uint8_t over[SQUARE][PIV_WIDTH];
	int const first = upright ? top : -ABOVE, end = upright ? PIV_LINES : SQUARE - ABOVE;
	bool const swapped = p->control[ORDER] == SWAPPED;
	memset(over, 0, sizeof(over));
	for (int y = first; y < end; y++) {
		uint16_t* const line = square[y + ABOVE];
		uint8_t* const mark = over[y + ABOVE];
		layerLine(p, rom, 0, y, true, line, mark, 0);
		layerLine(p, rom, swapped ? 2 : 1, y, false, line, mark, BACK);
		layerLine(p, rom, swapped ? 1 : 2, y, false, line, mark, ROAD);
	}
	sprites(p, rom, first, end, square, over);
	if (upright) {
		memcpy(picture + top, square + top + ABOVE, (size_t) (PIV_LINES - top) * sizeof(square[0]));
	} else {
		turned(p, top, square, picture);
	}
}
