/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Orca's video board OVG-40C: two maps of tiles, whose columns have their colors and one of whose have their scroll in a list, eight sprites, and
// eight bullets, which are a dot each. It goes with several boards that have the processors.

#ifndef ARQCADE_ORCA_OVG40C_H
#define ARQCADE_ORCA_OVG40C_H

#include "../konami/picture.h"

enum { OVG40C_LISTS = 0x80, OVG40C_MAP = 0x400 };
struct Ovg40c {                      // the memories, which are the board's
	const uint8_t* lists;            // two bytes a column, then the sprites and the bullets
	const uint8_t* front;            // the maps' numbers: the front one's have two bits a dot, the other's one
	const uint8_t* back;
	bool turnsSprites;               // it turns sprites and bullets from top to bottom with the picture, or it doesn't
};
bool ovg40cLoad(void);               // its ROMs, and the colors
void ovg40cFree(void);
void ovg40cShow(struct KonamiPicture* p, const struct Ovg40c* o);  // smallHw.turnX and turnY say whether the picture is turned

#endif
