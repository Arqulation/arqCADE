/* Copyright (c) Hiromitsu Shioya, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/segapcm.cpp (BSD-3-Clause). */

// Sega's sample player: 16 voices in one chip (the 315-5218), or 8 on a board of plain logic before it

#ifndef ARQCADE_SEGAPCM_H
#define ARQCADE_SEGAPCM_H

#include <stdint.h>

struct SegaPcm {          // part of a board's state
	uint8_t ram[256];     // its registers, places included
	uint8_t low[16];      // and the 256ths of a sample that the program doesn't see
};
struct SegaPcmRom {
	const uint8_t* data;
	uint32_t mask;        // the size less one
	uint8_t voices;       // 16 or 8
	uint8_t bankShift, bankMask;
};
// Clocks to a sample
static inline unsigned segaPcmDivider(const struct SegaPcmRom* rom) {
	return rom->voices * 8u;
}
void segaPcmPower(struct SegaPcm* p);
void segaPcmClock(struct SegaPcm* p, const struct SegaPcmRom* rom, int32_t out[2]);  // a sample, left and right

#endif
