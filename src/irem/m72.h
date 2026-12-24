/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQCADE_IREM_M72_H
#define ARQCADE_IREM_M72_H

#include "../board.h"

extern const struct ArcBoard m72Board;

// What a dot of a map's color number says besides: it isn't there; it goes above the other map's; and above sprites
enum { M72_CLEAR = 0x8000, M72_ABOVE = 0x4000, M72_HIDES = 0x2000, M72_NUMBER = 0x1FF };
// Those numbers by a map (the front one first), a tile's group and color, and a dot of it; and a sprite's by its color and dot
void m72Pens(uint16_t maps[2][4][16][16], uint16_t bodies[16][16], bool m82);

#endif
