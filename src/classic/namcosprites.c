/* Copyright (c) Manuel Abadia, Nicola Salmoria, Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcos1_sprite.cpp (BSD-3-Clause). */

#include "namcosprites.h"

#include <string.h>

enum { COPY = 0x7F2, LEFT = 0x7F4, TURN = 0x7F6, UP = 0x7F7, ENTRY = 16, SIDE = 32, COLORS = 16, TAKEN = 31, DARKENED = 0x80, SHADOW = 0x7F };

void namcoSpritesWrite(struct NamcoSprites* s, unsigned at, uint8_t data) {
	s->ram[at] = data;
	s->copies |= at == COPY;
}

void namcoSpritesBlank(struct NamcoSprites* s) {
	for (unsigned i = 0; s->copies && i < NAMCO_SPRITES_RAM; i += ENTRY) {
		memmove(&s->ram[i + 10], &s->ram[i + 4], 6);
	}
	s->copies = 0;
}

bool namcoSpritesTurned(const struct NamcoSprites* s) {
	return s->ram[TURN] & 1;
}

void namcoSpritesDraw(struct ArcCanvas* to, uint8_t* layers, const struct NamcoSprites* s, const struct NamcoSpritesView* v) {
	static const uint8_t sizes[4] = { 16, 8, 32, 4 };
	bool const turned = namcoSpritesTurned(s);
	int const moveX = s->ram[LEFT + 1] + 256 * (s->ram[LEFT] & 1), moveY = s->ram[UP];
	for (int at = NAMCO_SPRITES_RAM - 2 * ENTRY; at >= 0; at -= ENTRY) {  // the last is before all others
		const uint8_t* const e = &s->ram[at + 10];
		int const wide = sizes[e[0] >> 6], high = sizes[e[4] >> 1 & 3];
		int const partX = e[0] & 0x18 & ~(wide - 1), partY = e[4] & 0x18 & ~(high - 1);
		bool const flipX = (e[0] >> 5 & 1) != turned, flipY = (e[4] & 1) != turned;
		int x = e[3] + 256 * (e[2] & 1) + moveX, y = -e[5] - high - moveY;
		x = turned ? -x - wide : x, y = turned ? -y - high : y;
		x = (x & 0x1FF) - v->column, y = ((y + 17) & 0xFF) - 16 - v->line;
		unsigned const color = e[2] >> 1, hides = 0xFFu << ((e[4] >> 5) + 1) & 0xFF;
		const uint8_t* const from = &v->tiles.dots[(size_t) (v->tile(e[1], e[0] & 7) % v->tiles.count) * SIDE * SIDE];
		for (int row = y < to->top ? to->top - y : 0; row < high && y + row < to->bottom; row++) {
			const uint8_t* const line = &from[(partY + (flipY ? high - 1 - row : row)) * SIDE + partX];
			for (int column = x < to->left ? to->left - x : 0; column < wide && x + column < to->right; column++) {
				unsigned const dot = line[flipX ? wide - 1 - column : column];
				size_t const place = (size_t) (y + row) * (size_t) to->width + (size_t) (x + column);
				if (dot == COLORS - 1) {
					continue;
				}
				unsigned const layer = layers[place] & TAKEN;
				bool const free = layer != TAKEN && !(hides >> layer & 1);
				if (v->shadow && color == SHADOW) {     // (what comes later is before a shadow all the same)
					if (free && !(layers[place] & DARKENED)) {
						to->dots[place] = (uint16_t) (to->dots[place] + (to->dots[place] & v->shadow));
						layers[place] |= DARKENED;
					}
					continue;
				}
				if (free) {
					to->dots[place] = (uint16_t) (v->base + color * COLORS + dot);
				}
				layers[place] = TAKEN;
			}
		}
	}
}
