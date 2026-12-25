/* Copyright (c) David Haywood, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kan_pand.cpp (BSD-3-Clause). */

// Kaneko's Pandora (PX79C480FP-3): 512 sprites of 16 x 16 dots, drawn into the one of its two buffers that isn't seen, which is seen from the next
// blank on. A game may have it leave there what was there before.

#ifndef ARQCADE_PANDORA_H
#define ARQCADE_PANDORA_H

#include "../tiles.h"

enum { PANDORA_LIST = 0x1000, PANDORA_SIDE = 256 };
struct Pandora {                  // part of a board's state
	uint8_t list[PANDORA_LIST];   // eight bytes a sprite
	uint8_t seen;                 // which of the buffers
	uint8_t keeps;                // what is in one before it draws there
	uint8_t turned;
	uint8_t spare[5];
	uint8_t dots[2][PANDORA_SIDE * PANDORA_SIDE];  // 0 for none
};
struct PandoraWiring {
	const struct ArcTiles* tiles;
	uint8_t back;                 // what an empty dot is
	int8_t right, down;           // how far the board has the sprites moved
};

// Tiles of 16 x 16 dots in four cells of 8 x 8, as Kaneko's boards have them in their ROMs; a byte's upper half is the dot on the left, or its lower
bool pandoraTiles(struct ArcTiles* tiles, const char* tag, bool lowerFirst);
void pandoraPower(struct Pandora* p);
void pandoraLoaded(struct Pandora* p);
void pandoraBlank(struct Pandora* p, const struct PandoraWiring* w);
// Where a byte of the list is for a Z80, whose lower lines go to it in another order
static inline unsigned pandoraPlace(unsigned at) {
	return (at & 0x800) | (at & 0xFF) << 3 | (at >> 8 & 7);
}
// What is seen of it over what is there, with the first of its 256 colors
void pandoraShow(const struct Pandora* p, struct ArcCanvas* c, int left, int top, uint16_t colors);

#endif
