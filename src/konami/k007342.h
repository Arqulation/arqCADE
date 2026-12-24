/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k007342.cpp and k007420.cpp (BSD-3-Clause). */

// Konami's 007342, which draws two maps of 64 x 32 tiles, the first of which can scroll line by line or column by column, and the 007420 beside it,
// which draws 64 sprites of 1 x 1 to 4 x 4 tiles in any size.

#ifndef ARQCADE_KONAMI_K007342_H
#define ARQCADE_KONAMI_K007342_H

#include "picture.h"

enum {
	K007342_RAM = 0x2000, K007342_SCROLLS = 0x200, K007342_REGISTERS = 8, K007420_RAM = 0x200,
	K007342_CELLS = 0x800,       // of a map: its colors, and its tiles' numbers behind them
};

struct K007342 {                 // part of a board's state, with the sprites' memory
	uint8_t ram[K007342_RAM];
	uint8_t scrolls[K007342_SCROLLS];
	uint8_t registers[K007342_REGISTERS];
	uint8_t sprites[K007420_RAM];
};
struct K007342Cell {             // a tile or a sprite, of which the chips know the lower bits and the board the others
	uint32_t tile;
	const uint16_t* pens;        // the colors of its dots
};
struct K007342Wiring {
	struct ArcTiles tiles, sprites;
	void (*tile)(const struct K007342* k, unsigned map, uint8_t colors, uint8_t number, struct K007342Cell* c);
	void (*sprite)(uint8_t colors, uint8_t number, struct K007342Cell* c);  // the number of its first block of 8 x 8 dots
};

bool k007342Load(struct K007342Wiring* w, const char* tiles, const char* sprites);
void k007342Free(struct K007342Wiring* w);

static inline bool k007342Asks(const struct K007342* k) {    // for an interrupt a frame
	return k->registers[0] >> 1 & 1;
}
static inline bool k007342Turned(const struct K007342* k) {
	return k->registers[0] >> 4 & 1;
}

enum K007342Which { K007342_BACK = 1, K007342_FRONT = 2, K007342_ALL = 3 };  // the tiles that are drawn, by a bit of theirs
void k007342MapDraw(const struct K007342* k, const struct K007342Wiring* w, struct KonamiPicture* p, unsigned map, enum K007342Which which, bool opaque);
void k007420Draw(const struct K007342* k, const struct K007342Wiring* w, struct KonamiPicture* p);  // over all that is there

#endif
