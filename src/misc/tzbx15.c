/* Copyright (c) Bryan McPhail, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/tzbx15_sprites.cpp (BSD-3-Clause). */

#include "tzbx15.h"

#include <stddef.h>

enum { LIST = 0x800, WORDS = 6, OBJECTS = 0x4000, TILE = 32, SHADOW = 0xFF, NONE = 0xFFFF };
enum Word { OBJECT, LOOK, ACROSS, DOWN, SCALE };

struct Tile {
	const uint8_t* rows;         // four bytes each
	const uint8_t* set[2];       // the colors of its dots 0 to 7, and 8 to 15
	bool turnX, turnY;
	int32_t size;                // of its side, in 65536ths
};

static unsigned dot(const uint8_t* row, unsigned x) {
	return row[x >> 1 ^ 1] >> (x & 1 ? 0 : 4) & 15;
}

static void tileDraw(const struct Tzbx15Screen* s, const struct Tile* t, uint32_t x, uint32_t y, const uint32_t* colors) {
	int const width = (int) ((x & 0xFFFF) + (uint32_t) t->size) >> 16, height = (int) ((y & 0xFFFF) + (uint32_t) t->size) >> 16;
	if (width <= 0 || height <= 0) {
		return;
	}
	int const left = (int32_t) x >> 16, top = (int32_t) y >> 16, stepX = (8 << 16) / width, stepY = (8 << 16) / height;
	for (int down = top < 0 ? -top : 0; down < height && top + down < s->height; down++) {
		const uint8_t* const row = t->rows + 4 * ((t->turnY ? height - 1 - down : down) * stepY >> 16);
		int const line = (top + down) * s->width;
		for (int across = left < 0 ? -left : 0; across < width && left + across < s->width; across++) {
			unsigned const c = dot(row, (unsigned) ((t->turnX ? width - 1 - across : across) * stepX) >> 16);
			if (!c) {
				continue;
			}
			unsigned const color = t->set[c >> 2 & 1][(c & 8) / 2 + ((c & 3) ^ 1)];
			if (!colors) {
				s->shadow[line + left + across] = color == SHADOW;
			} else if (color != SHADOW) {
				s->picture[line + left + across] = colors[color];
			}
		}
	}
}

void tzbx15Draw(const struct Tzbx15* t, const struct Tzbx15Screen* s, const uint16_t* list, const uint32_t* colors) {
	uint32_t const tiles = t->size / TILE;
	for (unsigned at = 0; at < LIST; at += WORDS) {
		const uint16_t* const o = list + at;
		if (o[OBJECT] == NONE || o[SCALE] == NONE) {
			return;
		} else if (o[OBJECT] >= OBJECTS) {
			continue;
		}
		const uint8_t* row[2] = { t->rom[0] + o[OBJECT] * 4u + 4, t->rom[1] + o[OBJECT] * 4u };
		const uint8_t* const head = t->rom[0] + o[OBJECT] * 4u;  // from which line to which
		uint32_t const scale = (o[SCALE] & 0x1FFu) << 9, first = head[0] & 0xF8u;
		uint32_t const set = (o[LOOK] >> 3 & 0x1FFu) % (t->sets / 8) * 8;
		struct Tile tile = { .turnX = o[LOOK] & 0x8000, .turnY = o[LOOK] & 0x4000, .size = (int32_t) (8 * scale) };
		uint32_t const x = (uint32_t) o[ACROSS] << 16;
		uint32_t y = ((uint32_t) o[DOWN] << 16) + (tile.turnY ? 0u - first * scale : first * scale);
		tile.set[0] = t->rom[0] + t->size - t->sets + set, tile.set[1] = t->rom[1] + t->size - t->sets + set;
		unsigned odd = 1;
		for (int lines = (int) head[2] - (int) first; scale && lines > 0; lines -= 8) {
			odd ^= 1;
			const uint8_t* const r = row[!odd];          // (the first row is in the second ROM)
			uint32_t place = (r[2] | (uint32_t) r[3] << 8) * 2, step = scale * 8;
			uint32_t at8 = x + (tile.turnX ? 0u - r[1] * step - step : r[1] * step);
			row[!odd] += 4;
			for (unsigned i = 0; i <= r[0]; i++, place++) {
				tile.rows = t->rom[place & 1] + (place >> 1) % tiles * TILE;
				tileDraw(s, &tile, at8, y, colors);
				at8 += tile.turnX ? 0u - step : step;
			}
			y += tile.turnY ? 0u - step : step;
		}
	}
}

void tzbx15Shade(const struct Tzbx15Screen* s, bool other) {
	for (int y = 0; y < s->height - 1; y++) {
		for (int x = 0; x < s->width - 1; x++) {
			uint32_t* const to = &s->picture[y * s->width + x];
			*to = (s->shadow[y * s->width + x] != 0) != other ? *to >> 1 & 0x7F7F7F : *to;
		}
	}
}
