/* Copyright (c) Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/toaplan_scu.cpp (BSD-3-Clause). */

#include "scu.h"

#include <string.h>

bool scuLoad(struct ArcTiles* dots) {
	const struct ArcMemory* const from = arcMemory("scu");
	if (!from || from->size < 128) {
		return false;
	}
	struct ArcLayout layout = { .width = 16, .height = 16, .planes = 4, .count = (uint32_t) (from->size / 128), .step = 256 };
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = i, layout.y[i] = 16 * i;
		if (i < 4) {
			layout.plane[i] = (uint32_t) (from->size / 4 * i * 8);
		}
	}
	return arcTilesLoad(dots, from, &layout);
}

void scuDraw(uint16_t to[SCU_HEIGHT][SCU_WIDTH], const uint16_t list[SCU_WORDS], const struct ArcTiles* from, const struct ScuBoard* b) {
	memset(to, 0, SCU_HEIGHT * sizeof(to[0]));
	for (const uint16_t* s = list; s < list + SCU_WORDS; s += 4) {
		unsigned const priority = s[1] >> 10 & 3;
		int const y = (s[3] >> 7) - 16;
		if (!priority || y == 0x100 - 16) {
			continue;
		}
		bool const flipX = s[1] & 0x100, flipY = s[1] & 0x200;
		int const x = (s[2] >> 7) - b->left - (flipX ? b->back : 0);
		const uint8_t* const dots = from->dots + (size_t) ((s[0] & 0x7FFu) % from->count) * 256;
		uint16_t const pens = (uint16_t) (b->levels[priority] << 12 | (s[1] & 0x3F) << 4);
		for (int i = 0; i < 16; i++) {
			if (y + i < 0 || y + i >= SCU_HEIGHT) {
				continue;
			}
			for (int k = 0; k < 16; k++) {
				uint8_t const dot = dots[(flipY ? 15 - i : i) * 16 + (flipX ? 15 - k : k)];
				if (dot && x + k >= 0 && x + k < SCU_WIDTH) {
					to[y + i][x + k] = pens | dot;
				}
			}
		}
	}
}
