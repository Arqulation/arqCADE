/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/x1_012.cpp (BSD-3-Clause). */

#include "x1012.h"

#include <stddef.h>

enum { COLUMNS = 64, WIDE = 1024, HIGH = 512, LINES = 256, COLORS = 0x800, SECOND_MAP = 0x1000, TURN_X = 0x8000, TURN_Y = 0x4000, NUMBER = 0x3FFF, SHADE = 31,
	EARLY = 16, PALETTE = 0x200 };

static void tileLine(const struct X1012Colors* c, unsigned color, const uint8_t* dots, int step, int n, enum X1012How how, uint16_t shades, uint16_t* to) {
	unsigned const base = (color & c->color) << 4;
	for (int i = 0; i < n; i++, dots += step) {
		unsigned const dot = *dots;
		if (!dot && how != X1012_WHOLE) {
			continue;
		}
		unsigned const own = c->first + ((base + (dot & c->dot)) & (PALETTE - 1u)), darker = shades + (to[i] & (PALETTE - 1u));
		to[i] = (uint16_t) (how == X1012_SHADES && color == SHADE ? darker : own);
	}
}

void x1012Draw(const struct X1012* x, const struct X1012Wiring* w, bool turned, enum X1012How how, int from, int to, uint16_t picture[][X1012_WIDTH]) {
	const uint16_t* const map = x->map + (x->control[2] & 8 ? SECOND_MAP : 0);
	const struct X1012Colors* const colors = &w->colors[x->control[2] >> 4 & 1];
	int const height = w->bottom - w->top, across = x->control[0] + EARLY - (turned ? w->leftTurned : w->left), down = x->control[1] - (LINES - height) / 2;
	from = from < w->top ? w->top : from, to = to > w->bottom ? w->bottom : to;
	for (int y = from; y < to; y++) {
		// (A program that turns the picture over gives the layer other places: MAME's authors found these sums to fit.)
		unsigned const line = (unsigned) (turned ? LINES - 1 - y + down - height : y + down) & (HIGH - 1);
		const uint16_t* const row = map + line / 16 * COLUMNS;
		for (int sx = 0; sx < w->width;) {
			unsigned const at = (unsigned) (turned ? WIDE - 1 - across - sx : across + sx) & (WIDE - 1);
			uint16_t const tile = row[at / 16], number = w->number ? w->number(tile & NUMBER) : tile & NUMBER;
			unsigned const in = at & 15;
			int const left = turned ? (int) in + 1 : 16 - (int) in, n = left < w->width - sx ? left : w->width - sx;
			const uint8_t* const dots = w->tiles + (size_t) (number % w->count) * 256 + (tile & TURN_Y ? 15 - (line & 15) : line & 15) * 16;
			bool const back = turned != !!(tile & TURN_X);
			tileLine(colors, row[at / 16 + COLORS] & 31, dots + (tile & TURN_X ? 15 - in : in), back ? -1 : 1, n, how, w->shades, &picture[y][sx]);
			sx += n;
		}
	}
}
