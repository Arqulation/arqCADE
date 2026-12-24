/* Copyright (c) Hiromitsu Shioya, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/segapcm.cpp (BSD-3-Clause). */

#include "segapcm.h"

#include <string.h>

// A voice's registers, from 8 times its number (and 0x40 more on the board of 8)
enum { VOLUME_LEFT = 2, VOLUME_RIGHT = 3, LOOP_LOW = 4, LOOP_HIGH = 5, END = 6, STEP = 7, PLACE_LOW = 0x84, PLACE_HIGH = 0x85, CONTROL = 0x86 };
enum { OFF = 1, ONCE = 2 };  // bits of CONTROL

void segaPcmPower(struct SegaPcm* p) {
	memset(p->ram, 0xFF, sizeof(p->ram));
	memset(p->low, 0, sizeof(p->low));
}

void segaPcmClock(struct SegaPcm* p, const struct SegaPcmRom* rom, int32_t out[2]) {
	int32_t left = 0, right = 0;
	for (unsigned n = 0; n < rom->voices; n++) {
		uint8_t* const v = p->ram + 8 * n + (rom->voices == 8 ? 0x40 : 0);
		if (v[CONTROL] & OFF) {
			p->low[n] = 0;
			continue;
		}
		uint32_t at = (uint32_t) v[PLACE_HIGH] << 16 | (uint32_t) v[PLACE_LOW] << 8 | p->low[n];
		if (at >> 16 == (uint8_t) (v[END] + 1)) {  // (the last page is played too: the games' samples fade out in it, and loops lie in it)
			if (v[CONTROL] & ONCE) {
				v[CONTROL] |= OFF;
				continue;
			}
			at = (uint32_t) v[LOOP_HIGH] << 16 | (uint32_t) v[LOOP_LOW] << 8;
		}
		uint32_t const bank = (uint32_t) (v[CONTROL] & rom->bankMask) << rom->bankShift;
		int32_t const sample = (int32_t) rom->data[(bank + (at >> 8)) & rom->mask] - 0x80;
		left += sample * (v[VOLUME_LEFT] & 0x7F);
		right += sample * (v[VOLUME_RIGHT] & 0x7F);
		at += v[STEP];
		p->low[n] = (uint8_t) at, v[PLACE_LOW] = (uint8_t) (at >> 8), v[PLACE_HIGH] = (uint8_t) (at >> 16);
	}
	out[0] = left, out[1] = right;
}
