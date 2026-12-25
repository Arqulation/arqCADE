/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tecmo_mix.cpp (BSD-3-Clause). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

// The mixer of Tecmo's 16-bit boards: which of a dot's four layers is seen, or which two of them, with their light added. What is blended has its colors
// from other parts of the palette.
struct TecmoMix {
	uint8_t priorityAt, blendAt, colorAt;                   // where a sprite's dot has its two bits of priority, the one of blending, its four of color
	bool lowest;                                            // the priority 0 is above everything, not below
	uint16_t rear, front, text, sprites;                    // the colors of what is seen alone
	uint16_t rearLit, frontLit, textLit, spritesLit;        // of what is seen through something
	uint16_t spritesThin, frontThin;                        // and of that
	uint16_t floor, floorLit;                               // where there is neither
};
// The dots: four bits of color over four that are 0 where nothing is; bit 8 of the front map's blends it.
uint32_t tecmoMixDot(const struct TecmoMix* m, const uint32_t* hues, uint16_t rear, uint16_t front, uint16_t text, uint16_t sprite);
