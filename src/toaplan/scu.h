/* Copyright (c) Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/toaplan_scu.cpp (BSD-3-Clause). */

// The sprites of Toaplan's boards of 1987 and 1988: 512 of 16 x 16 dots, four words each

#ifndef ARQCADE_SCU_H
#define ARQCADE_SCU_H

#include "../board.h"
#include "../tiles.h"

enum { SCU_WORDS = 512 * 4, SCU_WIDTH = 320, SCU_HEIGHT = 240 };
struct ScuBoard {
	uint8_t left, back;  // they are drawn so far to the left of where they say, and so much further if they are turned
	uint8_t levels[4];   // what their priorities are worth among the board's layers, up to 15
};

bool scuLoad(struct ArcTiles* dots);  // from "scu"
// The picture's dots, each a pen with its level above it: the last sprite of the list is in front. Those of priority 0 aren't drawn.
void scuDraw(uint16_t to[SCU_HEIGHT][SCU_WIDTH], const uint16_t list[SCU_WORDS], const struct ArcTiles* dots, const struct ScuBoard* b);

#endif
