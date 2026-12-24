/* Copyright (c) Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/alpha68k_spr.cpp (BSD-3-Clause). */

#include "columns.h"

enum { ROWS = 32, SIZE = 16 };

void columnsDraw(struct ArcCanvas* c, const uint16_t* ram, const struct ColumnsLook* how, unsigned group, unsigned first, unsigned end, bool turned) {
	for (unsigned column = first; column < end; column++) {
		const uint16_t *const place = ram + column * 2 * ROWS + 2 * group, *tile = ram + 0x800 * group + column * 2 * ROWS;
		int x = (place[0] & 0xFF) << how->fine | place[1] >> (16 - how->fine), y = -(int) place[1];
		x = ((x + SIZE) & 0x1FF) - SIZE;
		if (turned) {
			x = 240 - x, y = 240 - y;
		}
		for (unsigned i = 0; i < ROWS; i++, tile += 2, y += turned ? -SIZE : SIZE) {
			struct ArcCell cell;
			int const at = (y & 0x1FF) - how->top;
			if (at >= c->bottom || at + SIZE <= c->top) {
				continue;
			}
			const struct ArcTiles* const from = how->look(tile[1], (uint8_t) tile[0], &cell);
			arcDraw(c, from, cell.tile, cell.pens, cell.flipX != turned, cell.flipY != turned, x - how->left, at);
		}
	}
}
