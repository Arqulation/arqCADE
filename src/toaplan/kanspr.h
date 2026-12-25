/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_spr.cpp (BSD-3-Clause). */

// Kaneko's sprite chips for 16-bit boards, the VU-002 and the KC-002: up to 1,024 sprites of 16 x 16 dots, each of which may go on from the one
// before it: its place is counted from that one's, its tile is the next, its color and turns are the same. They are drawn into one of two pictures
// while the other is shown, and a picture need not be cleared before.

#ifndef ARQCADE_KANSPR_H
#define ARQCADE_KANSPR_H

#include "../tiles.h"

enum { KANSPR_WIDTH = 320, KANSPR_HEIGHT = 240, KANSPR_REGISTERS = 16 };
struct KanSprites {                                    // part of a board's state
	uint16_t registers[KANSPR_REGISTERS];
	uint16_t dots[2][KANSPR_HEIGHT][KANSPR_WIDTH];     // each a color, 0 for none, and in the upper two bits its priority
	uint8_t shown;                                     // which of the two
	uint8_t spare[7];
};
struct KanSpritesWiring {
	struct ArcTiles tiles;
	bool second;                // the KC-002, whose tiles have 256 colors, rather than the VU-002 with 16
	bool own;                   // a sprite that goes on from another has turns of its own
	int16_t right, down;        // in 1/64 dots
	uint16_t left;              // the first dot of a line that is seen
	uint16_t width, height;     // what is seen
	uint16_t across;            // of the picture that is turned: 256 or 512
	uint16_t colors;            // its first
	uint8_t over[4];            // the priority of tiles that sprites with each of theirs are behind of
};

bool kanSpritesLoad(struct KanSpritesWiring* w, const char* tag);
void kanSpritesPower(struct KanSprites* s);
void kanSpritesLoaded(struct KanSprites* s);
// Draws a list into the picture that isn't shown, and shows that one from then on
void kanSpritesDraw(struct KanSprites* s, const struct KanSpritesWiring* w, const uint16_t* list, unsigned words);
// Puts a line of it over what is there; `front` has each dot's depth, and `level` which priority that is to a sprite
void kanSpritesLine(const struct KanSprites* s, const struct KanSpritesWiring* w, int y, uint16_t* dots, const uint8_t* front, const uint8_t* level);

#endif
