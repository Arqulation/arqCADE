/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What several of Taito's boards of 1986 and 1987 make their whole picture of: tiles of eight dots by eight with four bits each, half of
// them in the first half of the ROMs and half in the second; and colors in three PROMs, of four bits each.

#ifndef ARQCADE_TAITO_CELLS_H
#define ARQCADE_TAITO_CELLS_H

#include "../board.h"

enum { CELLS_WIDTH = 256, CELLS_LINES = 256, CELLS_TOP = 16, CELLS_HEIGHT = 224, CELLS_CLEAR = 15 };

bool cellsReady(struct ArcMemory* m);  // puts the ROMs' dots in order: eight words of 32 bits to a tile. False if there is no memory for that
void cellsColors(uint32_t* colors, const uint8_t* proms, unsigned count);  // reds, then greens, then blues
void cellsStart(uint16_t color);       // a new picture, all of this color
void cellsDraw(const struct ArcMemory* m, unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y);  // color: of its dot 0
void cellsShow(const uint32_t* colors);

#endif
