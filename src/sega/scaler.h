/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/sega16sp.cpp (BSD-3-Clause). */

// The sprites that grow and shrink, of Sega's driving and flying games before the Y Board: each kind draws its whole list
// into a picture of its own, for a board to mix in.

#ifndef ARQCADE_SCALER_H
#define ARQCADE_SCALER_H

#include <stdint.h>

enum { SCALER_WIDTH = 320, SCALER_HEIGHT = 224, SCALER_NONE = 0xFFFF };
struct ScalerRom {
	const uint8_t* data;
	uint32_t banks;       // of 64 KiB, 128 KiB or 256 KiB for the three kinds below
	const uint8_t* zoom;  // 8 KiB: which rows are left out at each size; the first two kinds only
};
typedef uint16_t ScalerDots[SCALER_HEIGHT][SCALER_WIDTH];

// The first two leave in each entry's last word where its last row ended, as the hardware does. sprite: 8 words to an entry.
void scalerHangon(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, ScalerDots dots);   // dots: a priority of 2 bits, a color of 6, 4 of the dot's
void scalerSharrier(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, ScalerDots dots); // no shadow, a priority of 1 bit, and the same
// The chip of Out Run and the X Board. dots: a shadow, a priority of 2 bits, a color of 8 (7 on Out Run), 4 of the dot's
void scalerChip(uint16_t* sprite, unsigned words, const struct ScalerRom* rom, int xboard, ScalerDots dots);

#endif
