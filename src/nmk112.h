/* Copyright (c) Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/nmk112.cpp (BSD-3-Clause). */

// NMK's NMK112, for two MSM6295s whose sample ROMs are larger than the 256 KB that the chip reaches: each quarter of what it reaches shows
// 64 KB of its ROM. On most boards the chip's table of samples goes with them: each quarter of its first 1 KB comes from the part that the
// quarter of the same number shows, so that its four voices can play from four parts at once.

#ifndef ARQCADE_NMK112_H
#define ARQCADE_NMK112_H

#include <stdbool.h>
#include <stdint.h>

struct Nmk112 {             // part of a board's state
	uint8_t part[2][4];     // for each chip, its quarters'
};
static inline void nmk112Write(struct Nmk112* n, unsigned at, uint8_t data) {
	n->part[at >> 2 & 1][at & 3] = data;
}
// Where in its ROM of `size` bytes a chip reads at one of its addresses. table: its table goes with the parts
static inline uint32_t nmk112Place(const struct Nmk112* n, unsigned chip, bool table, uint32_t size, uint32_t at) {
	bool const inTable = table && at < 0x400;
	uint32_t part = n->part[chip][inTable ? at >> 8 : at >> 16 & 3];
	for (uint32_t line = 0x80; part >= size >> 16 && line; line >>= 1) {
		part &= ~line;  // (the ROM hasn't got that line)
	}
	return part << 16 | (at & (inTable ? 0x3FF : 0xFFFF));
}

#endif
