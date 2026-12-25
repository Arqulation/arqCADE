/* Copyright (c) Manuel Abadia, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco_cus4xtmap.cpp (BSD-3-Clause). */

#include "cus4x.h"

enum { COLUMNS = 64, ROWS = 32, SETS = 256, COLORS = 8 };

static const struct Cus4x* shown;
static const struct Cus4xView* view;
static unsigned shownMap, shownSolid;
static uint16_t pens[2][SETS][COLORS];

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t* const at = &shown->ram[shownMap << 12 | (row * COLUMNS + column) << 1];
	uint32_t const tile = at[0] | (at[1] & 3u) << 8;
	return (struct ArcCell) { view->tile ? view->tile(shownMap, tile) : tile, pens[shownSolid][at[1]], false, false };
}

void cus4xMove(struct Cus4x* c, unsigned map, unsigned at, uint8_t data) {
	switch (at) {
	case 0: c->x[map] = (uint16_t) ((c->x[map] & 0xFF) | data << 8); break;
	case 1: c->x[map] = (uint16_t) ((c->x[map] & 0xFF00) | data); break;
	case 2: c->y[map] = data; break;
	default: break;
	}
}

void cus4xDraw(struct ArcCanvas* to, const struct Cus4x* c, const struct Cus4xView* v, unsigned map, bool solid, bool turned) {
	if (!pens[1][SETS - 1][COLORS - 1]) {
		for (unsigned i = 0; i < SETS * COLORS; i++) {
			pens[1][i / COLORS][i % COLORS] = (uint16_t) i;
			pens[0][i / COLORS][i % COLORS] = i % COLORS == COLORS - 1 ? ARC_CLEAR : (uint16_t) i;
		}
	}
	shown = c, view = v, shownMap = map, shownSolid = solid;
	int const left = v->left + (map ? 2 : 0);
	int const x = v->column + (turned ? left - v->turnedLeft - c->x[map] : c->x[map] - left);
	int const y = v->line - (turned ? v->turnedTop + c->y[map] : v->top - c->y[map]);
	arcMap(to, &v->tiles[map], COLUMNS, ROWS, (unsigned) x & (COLUMNS * 8 - 1), (unsigned) y & (ROWS * 8 - 1), turned, turned, cell);
}
