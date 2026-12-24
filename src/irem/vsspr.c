/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/vsystem_spr2.cpp and vsystem_spr.cpp (BSD-3-Clause). */

#include "vsspr.h"

enum { SIDE = 16, WORDS = 512, BEGINS = 0x1FE, FULL = 32, CLEAR = 15 };

void vsCellDraw(struct ArcCanvas* c, uint8_t* there, const struct VsCell* cell, int x, int y, bool behind) {
	int const wide = (cell->scaleX + 1) >> 1, high = (cell->scaleY + 1) >> 1;
	if (x >= c->right || y >= c->bottom || x + wide <= c->left || y + high <= c->top) {
		return;
	}
	uint32_t const stepX = (SIDE << 16) / (uint32_t) wide, stepY = (SIDE << 16) / (uint32_t) high;
	for (int j = 0; j < high; j++) {
		int const line = y + j;
		if (line < c->top || line >= c->bottom) {
			continue;
		}
		const uint8_t* const row = cell->dots + ((uint32_t) (cell->flipY ? high - 1 - j : j) * stepY >> 16) * SIDE;
		for (int i = 0; i < wide; i++) {
			int const column = x + i;
			uint8_t const dot = row[(uint32_t) (cell->flipX ? wide - 1 - i : i) * stepX >> 16];
			if (dot == CLEAR || column < c->left || column >= c->right) {
				continue;
			}
			size_t const at = (size_t) line * (size_t) c->width + (size_t) column;
			if (!there) {
				c->dots[at] = cell->pens[dot];
				continue;
			}
			if (!(there[at] & VS_TAKEN) && !(behind && there[at] & VS_FRONT)) {
				c->dots[at] = cell->pens[dot];
			}
			there[at] |= VS_TAKEN;          // (a sprite that isn't seen still hides those behind it)
		}
	}
}

void vsSpritesDraw(struct ArcCanvas* c, uint8_t* there, const struct VsSprites* s, enum VsWhich which, bool behind, bool turned) {
	int const from = s->whole ? 0 : (s->words[BEGINS] * 4 & 0x1FF), last = s->whole ? WORDS - 4 : WORDS - 8;
	for (int n = from; n <= last; n += 4) {
		const uint16_t* const w = s->words + (there ? from + last - n : n);
		unsigned const look = w[2];
		if (!(look & 0x80) || (which != VS_ALL && (look >> 4 & 1) != (unsigned) which)) {
			continue;
		}
		int const columns = (int) (look >> 8 & 7), rows = (int) (look >> 12 & 7);
		int const x = turned ? 308 - (w[1] & 0x1FF) - s->x : (w[1] & 0x1FF) + s->x;
		int const y = turned ? 208 - (w[0] & 0x1FF) - s->y : (w[0] & 0x1FF) + s->y;
		bool const flipX = look & 0x800, flipY = look & 0x8000;
		struct VsCell cell = { .pens = s->pens + (look & 15) * 16, .flipX = flipX != turned, .flipY = flipY != turned,
			.scaleX = FULL - (w[1] >> 12), .scaleY = FULL - (w[0] >> 12) };
		int const pitch = columns < 2 ? columns + 1 : columns < 4 ? 4 : 8;
		for (int row = 0; row <= rows; row++) {
			int const down = flipY ? rows - row : row;
			int const top = ((y + cell.scaleY * (turned ? -down : down) / 2 + SIDE) & 0x1FF) - SIDE;
			for (int column = 0; column <= columns; column++) {
				int const across = flipX ? columns - column : column;
				int const left = ((x + cell.scaleX * (turned ? -across : across) / 2 + SIDE) & 0x1FF) - SIDE;
				uint32_t const number = (uint32_t) (w[3] + row * pitch + column);
				cell.dots = s->tiles->dots + (size_t) ((s->tile ? s->tile(number) : number) % s->tiles->count) * SIDE * SIDE;
				vsCellDraw(c, there, &cell, left, top, behind);
			}
		}
	}
}

void vsSprites2Draw(struct ArcCanvas* c, uint8_t* there, const struct VsSprites2* s) {
	uint32_t end = 0;
	while (end < s->count && !(s->words[end] & 0x4000)) {
		end++;
	}
	for (uint32_t n = 0; n < end; n++) {
		unsigned const which = s->words[there ? end - 1 - n : n];
		if (which & 0x8000) {
			continue;
		}
		const uint16_t* const w = s->words + (which & 0x3FF) * 4;
		unsigned const color = w[2] >> 8 & 63;
		int const columns = w[1] >> 9 & 7, rows = w[0] >> 9 & 7;
		bool const flipX = w[2] & 0x4000, flipY = w[2] & 0x8000, behind = (color & s->frontMask) != s->frontBits;
		struct VsCell cell = { .pens = s->pens + (color & s->colors) * 16, .flipX = flipX, .flipY = flipY,
			.scaleX = FULL - (w[1] >> 12), .scaleY = FULL - (w[0] >> 12) };
		uint32_t number = (uint32_t) (w[2] & 1) << 16 | w[3];
		for (int row = 0; row <= rows; row++) {
			int const y = (w[0] & 0x1FF) + s->y + (flipY ? rows - row : row) * cell.scaleY / 2;
			for (int column = 0; column <= columns; column++) {
				int const x = (w[1] & 0x1FF) + s->x + (flipX ? columns - column : column) * cell.scaleX / 2;
				uint32_t const tile = s->tile(number++);
				uint8_t dots[SIDE * SIDE];
				if (s->unpack) {
					s->unpack(tile, dots);
				}
				cell.dots = s->unpack ? dots : s->tiles->dots + (size_t) (tile % s->tiles->count) * SIDE * SIDE;
				for (unsigned again = 0; again < 4; again++) {
					vsCellDraw(c, there, &cell, x - (again & 1 ? 0x200 : 0), y - (again & 2 ? 0x200 : 0), behind);
				}
			}
		}
	}
}
