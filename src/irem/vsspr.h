/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/vsystem_spr2.cpp and vsystem_spr.cpp (BSD-3-Clause). */

// Video System's sprites of 1990 to 1992 (VS8904 and VS8905, a pair to each list): 128 of them, four words each. One is a block of up to eight by eight
// tiles of 16 by 16 dots, drawn smaller if it says so. The numbers of a block's tiles are in a table that starts where the sprite says. The chip after
// them (VS9108) has a list of which sprites there are, in which order, with other places for the same things in the four words.

#ifndef ARQCADE_IREM_VSSPR_H
#define ARQCADE_IREM_VSSPR_H

#include "../tiles.h"

struct VsSprites {                      // a chip and what is around it
	const uint16_t* words;              // its list, 512 words; the last sprite's place says where it begins
	const struct ArcTiles* tiles;
	const uint16_t* pens;               // 16 for each color; dots of number 15 aren't drawn
	uint32_t (*tile)(uint32_t number);  // out of the table; NULL where there is none, and the sprite says the tile itself
	int x, y;                           // added to every place
	bool whole;                         // (a copy's) all 128 are sprites
};
enum { VS_FRONT = 1, VS_TAKEN = 2 };    // of a dot: the front map has something there; a sprite has
enum VsWhich { VS_LOW, VS_HIGH, VS_ALL };  // which of them, by the sprites' own bit
// The last of the list is in front of the others, and what has been drawn before of all of them. behind: they are behind the front map.
// there: NULL if they are simply drawn over what there is (which only matters where a block's own tiles overlap by a dot, when it is made smaller)
void vsSpritesDraw(struct ArcCanvas* c, uint8_t* there, const struct VsSprites* s, enum VsWhich which, bool behind, bool turned);
struct VsSprites2 {
	const uint16_t* words;              // the list, and the sprites it means
	uint32_t count;                     // how long the list can be; it ends with a sign
	const struct ArcTiles* tiles;
	const uint16_t* pens;
	uint8_t colors;                     // a mask for a sprite's color
	uint32_t (*tile)(uint32_t number);
	int x, y;
	uint8_t frontMask, frontBits;       // a sprite is in front of the front map if these bits of its color are so
	void (*unpack)(uint32_t tile, uint8_t dots[256]);  // for a board that keeps its tiles packed, without `tiles`
};
// there: as above; where it is NULL the bits don't matter
void vsSprites2Draw(struct ArcCanvas* c, uint8_t* there, const struct VsSprites2* s);
// One tile, `scale` 32nds as large in each direction
struct VsCell {
	const uint8_t* dots;
	const uint16_t* pens;
	bool flipX, flipY;
	int scaleX, scaleY;
};
void vsCellDraw(struct ArcCanvas* c, uint8_t* there, const struct VsCell* cell, int x, int y, bool behind);

#endif
