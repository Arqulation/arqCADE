/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's psikyo/psikyo4.cpp, psikyo4_v.cpp and psikyo4.h (BSD-3-Clause). */

#include "ps6807.h"

#include <stdbool.h>
#include <string.h>

enum {
	WIDTH = PS6807_WIDTH, TILE = 256,
	LIST = 0x2C04 / 2, LIST_END = 0x3800 / 2,         // (what the two halfwords before the list are for isn't known)
	SKIPPED = 0x8000, LAST = 0x4000, SECOND_SCREEN = 0x2000,
	TURNED = 4, BRIGHTNESS = 9, BEHIND = 10,          // registers, in halfwords from 3FE0; those of the second screen follow four after the first's
	DARKEST = 0x7F,
};

static uint32_t pens[PS6807_COLORS];

static inline uint32_t dimmed(uint32_t color, float light) {
	return (uint32_t) (uint8_t) ((float) (color >> 16 & 0xFF) * light) << 16 | (uint32_t) (uint8_t) ((float) (color >> 8 & 0xFF) * light) << 8 |
		(uint8_t) ((float) (color & 0xFF) * light);
}

static void sprite(const struct Ps6807Rom* rom, uint32_t place, uint32_t look, bool turned, uint32_t* to, unsigned wide, int lines) {
	int const high = (int) (place >> 28) + 1, across = (int) (place >> 12 & 15) + 1;
	int y = (int) ((place >> 16 & 0x3FF) ^ 0x200) - 0x200, x = (int) ((place & 0x3FF) ^ 0x200) - 0x200;
	bool flipX = look & 0x40000000, flipY = look & 0x80000000;
	if (turned) {
		y = lines - y - high * 16, x = WIDTH - x - across * 16;
		flipX = !flipX, flipY = !flipY;
	}
	unsigned const color = (look >> 24 & 0x3F) * 32;
	uint32_t const all = rom->size / TILE;
	for (int row = y < 0 ? -y : 0; row < high * 16 && y + row < lines; row++) {
		int const line = flipY ? high * 16 - 1 - row : row;
		for (int column = 0; column < across; column++) {
			int const left = x + column * 16;
			uint32_t const tile = (look & 0x7FFFF) + (uint32_t) ((line >> 4) * across + (flipX ? across - 1 - column : column));
			const uint8_t* const from = rom->data + (size_t) (tile < all ? tile : tile % all) * TILE + (line & 15) * 16;
			for (int i = left < 0 ? -left : 0; i < 16 && left + i < WIDTH; i++) {
				uint8_t const pen = from[flipX ? 15 - i : i];
				if (pen) {
					to[(size_t) (y + row) * wide + (size_t) (left + i)] = pens[(color + pen) % PS6807_COLORS];
				}
			}
		}
	}
}

void ps6807Draw(const struct Ps6807* v, const struct Ps6807Rom* rom, unsigned screen, uint32_t* to, unsigned wide, unsigned lines) {
	unsigned const dark = v->regs[BRIGHTNESS + 4 * screen] & 0xFF;
	float const light = (float) ((dark > DARKEST ? 0 : DARKEST - dark) / 127.0);
	uint32_t const behind = (uint32_t) v->regs[BEHIND + 4 * screen] << 8 | v->regs[BEHIND + 1 + 4 * screen] >> 8;
	for (unsigned i = 0; i < PS6807_COLORS; i++) {
		pens[i] = dimmed((uint32_t) v->color[2 * i] << 8 | v->color[2 * i + 1] >> 8, light);
	}
	for (unsigned y = 0; y < lines; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			to[y * wide + x] = behind;
		}
	}
	bool const turned = v->regs[TURNED] & (screen ? 0x80 : 0x8000);
	for (unsigned i = LIST; i < LIST_END; i++) {
		uint16_t const entry = v->sprite[i];
		if (!(entry & SKIPPED) && (entry & SECOND_SCREEN) == (screen ? SECOND_SCREEN : 0)) {
			const uint16_t* const words = &v->sprite[(entry & 0x3FF) * 4];
			sprite(rom, (uint32_t) words[0] << 16 | words[1], (uint32_t) words[2] << 16 | words[3], turned, to, wide, (int) lines);
		}
		if (entry & LAST) {
			break;
		}
	}
}
