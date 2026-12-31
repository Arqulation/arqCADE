/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp and seta/downtown.cpp (BSD-3-Clause). */

// The picture of Seta's boards with the X1-001: its sprites and columns, and up to two of the X1-012's layers. Its dots are places in the palette.

#ifndef ARQCADE_SETAVIDEO_H
#define ARQCADE_SETAVIDEO_H

#include "../board.h"
#include "../x1001.h"
#include "../x1012.h"

enum { SETA_COLORS = 0xC00, SETA_BEHIND = 0x1F0 };          // the longest palette; and its color where nothing is, on boards without a layer
enum SetaSprites { SETA_PLAIN, SETA_WIGGIE, SETA_SUPERBAR };  // how the sprites' ROMs are laid out
enum SetaTiles { SETA_4, SETA_6, SETA_6_APART, SETA_8 };      // and the layers': bits to a dot, together or in ROMs of their own
enum SetaOrder { SETA_FIRST_OVER = 1, SETA_SPRITES_UNDER = 2, SETA_SHADES = 4 };  // of a board's register for it

struct SetaVideo {                    // part of a board's state
	struct X1001 sprites;
	struct X1012 layer[2];
	uint8_t order;                    // enum SetaOrder
	uint8_t spare[7];
};
struct SetaWiring {
	struct X1001Rom sprites;
	struct X1012Wiring layer[2];
	unsigned layers;
	bool layersTurned;                // they are turned over when the sprites aren't
	uint16_t left, top, width, height;  // what is seen of 512 x 256 dots
	uint64_t* spriteTiles;            // what setaVideoLoad made
	uint8_t* layerTiles[2];
};

// Tiles from the regions; false if one is missing or there is no memory for them. Everything else in the wiring is the board's to set before.
bool setaVideoLoad(struct SetaWiring* w, const struct ArcMemory* sprites, enum SetaSprites kind, const struct ArcMemory* const layers[2], const enum SetaTiles tiles[2]);
void setaVideoFree(struct SetaWiring* w);
// The picture's lines from `from` up to `to`, without it: the first call of a frame begins with line 0
void setaVideoDraw(const struct SetaVideo* v, const struct SetaWiring* w, int from, int to);
void setaVideoShow(const struct SetaWiring* w, const uint32_t* colors);  // into arcPicture
// Colors of five bits each, red the highest
void setaColors(uint32_t* to, const uint16_t* words, unsigned n);

#endif
