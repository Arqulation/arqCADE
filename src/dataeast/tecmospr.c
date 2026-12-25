/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/tecmo_spr.cpp (BSD-3-Clause). */

#include "tecmospr.h"

static uint32_t spread(unsigned n) {  // its three bits, a place apart
	return (n & 1) | (n & 2) << 1 | (n & 4) << 2;
}

void tecmoSpriteDraw(struct ArcCanvas* c, const struct ArcTiles* tiles, const struct TecmoSprite* s) {
	for (unsigned row = 0; row < s->down; row++) {
		int const y = s->y + 8 * (int) (s->flipY ? s->down - 1 - row : row);
		for (unsigned column = 0; column < s->across; column++) {
			int const x = s->x + 8 * (int) (s->flipX ? s->across - 1 - column : column);
			arcDraw(c, tiles, s->tile + (spread(column) | spread(row) << 1), s->pens, s->flipX, s->flipY, x, y);
		}
	}
}
