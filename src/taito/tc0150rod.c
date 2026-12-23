/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0150rod.cpp (BSD-3-Clause). How its priorities work is what MAME's authors found to look right. */

#include "tc0150rod.h"

// A line of a road, four words: its right edge, its left, its body, and the line of the ROM. In the first three bit 15 is for
// what is beyond that edge being drawn, bit 13 for priority, and bits 11 and 12 for the color.
enum { RIGHT, LEFT, BODY, LOOK, WORDS };
enum { BEYOND = 0x8000, RAISED = 0x2000, CONTROL = 0xFFF, SECOND_ON = 0x800 };
enum { WIDTH = TC0150_WIDTH, MIDDLE = 0xA7, AROUND = 0x7FF, HALF = 0x400 };
enum { NOTHING = 0x8000, HOLE = 0xF000, SEEN = 0x8FFF, RANK = 0x7000 };  // a dot: nothing at all, or clear yet over the other road

struct Road {
	uint16_t word[WORDS];
	unsigned rank[3];      // of its edges and its body, by the numbers above
	bool there;
	bool second;
};

static unsigned dotAt(const struct Tc0150Rom* rom, unsigned tile, unsigned x) {
	const uint8_t* const p = rom->dots + ((tile << 9 | (x >> 3) << 1) & (rom->size - 1));
	unsigned const bit = 7 - (x & 7);
	return (p[1] >> bit & 1u) << 1 | (p[0] >> bit & 1u);
}

// Its dots go from right to left: i counts from the right edge of the picture
static void draw(const struct Tc0150Rom* rom, const struct Road* r, uint16_t* out) {
	unsigned const tile = r->word[LOOK] & 0x3FF, bank = r->word[LOOK] >> 10 & 0x3C, shift = r->word[BODY] & AROUND;
	int const middle = 0x5FF - (int) ((MIDDLE - shift) & AROUND);
	int left = middle - (r->word[LEFT] & 0x3FF), right = middle + 1 + (r->word[RIGHT] & 0x3FF);
	unsigned const first = rom->early ? 1 : 4;
	int const begin = left + 1 < 0 ? 0 : left + 1, end = right > WIDTH ? WIDTH : right;
	int rightOver = 0, leftOver = 0;
	if (right < 0) {
		rightOver = -right, right = 0;
	}
	if (left >= WIDTH) {
		leftOver = left - WIDTH + 1, left = WIDTH - 1;
	}

	unsigned color = ((rom->colors + bank + (r->word[BODY] >> 11 & 3)) << 4) + first, rank = r->rank[BODY] << 12;
	unsigned x = (MIDDLE - shift + (unsigned) begin) & AROUND;
	if (r->there && tile && (!r->second || x >= HALF)) {  // (the body is the second half of the ROM's line)
		for (int i = begin; i < end; i++, x = (x + 1) & AROUND) {
			unsigned const dot = dotAt(rom, tile, x);
			out[WIDTH - 1 - i] = (uint16_t) (dot || !rom->clear ? (color + (rom->early ? (dot - 1) & 3 : dot)) | rank : HOLE);
		}
	}

	color = ((rom->colors + bank + (r->word[LEFT] >> 11 & 2)) << 4) + first, rank = r->rank[LEFT] << 12;
	bool beyond = r->word[LEFT] & BEYOND;
	if (middle > WIDTH - 2 + HALF / 2) {  // the road is all off to one side
		if (beyond && r->there) {
			for (int i = 0; i < WIDTH; i++) {
				out[i] = (uint16_t) (color + (rom->early ? 3 : 0));
			}
		}
	} else if (left >= 0 && r->there) {
		int at = (HALF / 2 - 1 - leftOver) & AROUND;
		for (int i = left; i >= 0; i--, at--) {
			if (at < 0 && r->second) {
				break;
			}
			unsigned const dot = dotAt(rom, tile, (unsigned) at & AROUND);
			if (dot || beyond) {
				out[WIDTH - 1 - i] = (uint16_t) ((color + (rom->early ? (dot - 1) & 3 : dot)) | (dot ? rank : 0));
			}
		}
	}

	color = ((rom->colors + bank + (r->word[RIGHT] >> 11 & 2)) << 4) + first, rank = r->rank[RIGHT] << 12;
	beyond = r->word[RIGHT] & BEYOND;
	if (r->there) {
		x = (unsigned) (HALF / 2 + rightOver) & AROUND;
		for (int i = right; i < WIDTH; i++) {
			unsigned const dot = dotAt(rom, tile, x);
			if (dot || beyond) {
				out[WIDTH - 1 - i] = (uint16_t) ((color + (rom->early ? (dot - 1) & 3 : dot)) | (dot ? rank : 0));
			}
			if (++x >= HALF && r->second) {
				break;
			}
			x &= AROUND;
		}
	}
}

static struct Road roadAt(const uint16_t* ram, unsigned from, int row, bool second) {
	struct Road r = { .second = second };
	for (unsigned i = 0; i < WORDS; i++) {
		r.word[i] = ram[(from + (unsigned) row * WORDS + i) & 0xFFF];
	}
	return r;
}

void tc0150Line(const uint16_t* ram, const struct Tc0150Rom* rom, int y, uint16_t* line, uint8_t* over) {
	uint16_t const control = ram[CONTROL];
	int const row = y + rom->y;
	struct Road a = roadAt(ram, (control & 0x300u) << 2, row, false), b = roadAt(ram, control & 0xC00u, row, true);
	a.there = a.word[LEFT] || a.word[RIGHT];
	b.there = (b.word[LEFT] || b.word[RIGHT]) && ((control & SECOND_ON) || rom->always);
	if (!a.there && !b.there) {
		return;
	}
	a.rank[LEFT] = a.rank[RIGHT] = 1;
	a.rank[BODY] = 2u + (a.word[BODY] & RAISED ? 2 : 0) + (b.word[BODY] & RAISED ? 1 : 0);
	b.rank[LEFT] = 3u - (a.word[LEFT] & RAISED ? 1 : 0) - (b.word[LEFT] & RAISED ? 2 : 0);
	b.rank[RIGHT] = 3u - (a.word[RIGHT] & RAISED ? 1 : 0) - (b.word[RIGHT] & RAISED ? 2 : 0);
	b.rank[RIGHT] += !b.rank[RIGHT];
	b.rank[BODY] = 4;

	uint16_t dots[2][WIDTH];
	for (unsigned i = 0; i < WIDTH; i++) {
		dots[0][i] = dots[1][i] = NOTHING;
	}
	draw(rom, &a, dots[0]);
	draw(rom, &b, dots[1]);
	uint8_t const bit = row > (control & 0xFF) ? 2 : 1;
	for (unsigned i = 0; i < WIDTH; i++) {
		uint16_t const one = dots[0][i], two = dots[1][i];
		uint16_t const dot = one == NOTHING || (two != NOTHING && (two & RANK) > (one & RANK)) ? two : one;
		if (!(dot & NOTHING)) {
			line[i] = dot & SEEN;
			over[i] |= bit;
		}
	}
}
