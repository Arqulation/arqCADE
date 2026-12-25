/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Namco's CUS39 with CUS35 or CUS48: 127 sprites of 4 to 32 dots each way, cut out of tiles of 32 by 32 with 16 colors. Each says how far to the front
// it is among the board's maps.

#ifndef ARQCADE_NAMCOSPRITES_H
#define ARQCADE_NAMCOSPRITES_H

#include "../tiles.h"

enum { NAMCO_SPRITES_RAM = 0x800, NAMCO_SPRITES_SPECIAL = 0x7F0 };  // (what the chip takes notice of is written there)
struct NamcoSprites {              // part of a board's state
	uint8_t ram[NAMCO_SPRITES_RAM];
	uint8_t copies, spare[7];
};
struct NamcoSpritesView {          // how a board has them wired
	struct ArcTiles tiles;
	uint32_t (*tile)(uint32_t tile, unsigned bank);
	uint16_t base, shadow;         // the first color's number; and the bit that moves up by one in a dot's where the last color darkens it, which a
	                               // darkened one hasn't got any more (0: that is a color like the others)
	int column, line;              // the first ones that are seen
};

void namcoSpritesWrite(struct NamcoSprites* s, unsigned at, uint8_t data);
void namcoSpritesBlank(struct NamcoSprites* s);  // the blank begins: it takes the new places, if it was told to
bool namcoSpritesTurned(const struct NamcoSprites* s);  // what it is told of the whole picture
// layers: for each dot of the picture the number of the map that it is of, up to 7; what has a higher one than the sprite's own hides it
void namcoSpritesDraw(struct ArcCanvas* to, uint8_t* layers, const struct NamcoSprites* s, const struct NamcoSpritesView* v);

#endif
