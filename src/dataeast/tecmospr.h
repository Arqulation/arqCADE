/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/tecmo_spr.cpp (BSD-3-Clause). */
#pragma once

#include "../tiles.h"

struct TecmoSprite {
	uint32_t tile;          // the upper left one
	uint8_t across, down;   // tiles of 8 x 8 dots: 1, 2, 4 or 8 each way
	bool flipX, flipY;
	int x, y;
	const uint16_t* pens;
};
// Tecmo's sprites are chains of tiles, whose numbers go through a square in zigzags of four.
void tecmoSpriteDraw(struct ArcCanvas* c, const struct ArcTiles* tiles, const struct TecmoSprite* s);
