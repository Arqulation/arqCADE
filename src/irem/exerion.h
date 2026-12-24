/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQCADE_EXERION_H
#define ARQCADE_EXERION_H

#include "../tiles.h"

extern const struct ArcBoard exerionBoard;
// What fcombat's board has as well: its ROMs' order of address lines, the tiles in them (letters of 8 by 8 dots, or 16 by 16), and the colors
void exerionOrder(const struct ArcMemory* m, bool bodies);
bool exerionTiles(struct ArcTiles* t, const struct ArcMemory* from, bool bodies);
void exerionColors(const uint8_t* prom, uint32_t all[32]);

#endif
