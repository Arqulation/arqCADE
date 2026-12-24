/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k007121.cpp (BSD-3-Clause). */

// Konami's 007121: two maps of 32 x 32 tiles, of which the second is a text at the picture's left on most boards; sprites, which it draws into RAM
// a frame before they are seen; and the interrupts of a 6809. The first map can scroll in parts: each row by itself, or each column.

#ifndef ARQCADE_KONAMI_K007121_H
#define ARQCADE_KONAMI_K007121_H

#include "picture.h"

enum {
	K007121_REGISTERS = 8, K007121_SCROLLS = 0x40, K007121_RAM = 0x2000, K007121_LIST = 0x800,
	K007121_CELLS = 0x400,       // of a map: its colors, and its tiles' numbers behind them
	K007121_TEXT = 0x800,        // where the second map is in the RAM
	K007121_LISTS = 0x1000,      // and the two lists of sprites
	K007121_COLORS = 0x100,      // sets of 16
	K007121_SIDE = 40,           // how wide the text at the side is
};
enum K007121Line { K007121_NMI, K007121_IRQ, K007121_FIRQ };

struct K007121 {                 // part of a board's state
	uint8_t registers[K007121_REGISTERS];
	uint8_t scrolls[K007121_SCROLLS];
	uint8_t ram[K007121_RAM];
	uint8_t list[K007121_LIST];  // the sprites that are seen now
	uint8_t odd;                 // every second frame
	uint8_t spare[7];
};
struct K007121Cell {
	uint32_t tile;
	const uint16_t* pens;        // of its dots
	bool flipX, flipY, front;    // front: drawn after the sprites
};
struct K007121Wiring {
	void (*line)(enum K007121Line which, bool on);
	struct ArcTiles tiles;
	// The colors of the tiles' and the sprites' dots, as the board's PROMs make them: 16 to a set. ARC_CLEAR for what isn't drawn of a sprite.
	uint16_t (*tilePens)[16];
	uint16_t (*spritePens)[16];
	void (*cell)(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c);  // `at`: its place in the RAM
};

bool k007121Load(struct K007121Wiring* w, const char* tag);  // decodes the ROM, and makes room for K007121_COLORS sets of each kind
void k007121Free(struct K007121Wiring* w);
void k007121Reset(struct K007121* k, const struct K007121Wiring* w);
void k007121Write(struct K007121* k, const struct K007121Wiring* w, unsigned n, uint8_t data);
void k007121Beam(struct K007121* k, const struct K007121Wiring* w, unsigned line);  // a line begins

static inline bool k007121Turned(const struct K007121* k) {
	return k->registers[7] >> 3 & 1;
}
static inline bool k007121Sided(const struct K007121* k) {  // the text is at the side
	return k->registers[3] >> 4 & 1;
}
// The number of a tile, whose upper bits come from its colors' byte and the registers. `alone`: without what registers 3 and 4 add.
uint32_t k007121Tile(const struct K007121* k, uint8_t colors, uint8_t number, bool alone);

struct K007121Map {
	unsigned at;                 // where it is in the RAM: 0 or K007121_TEXT
	int x, y;                    // which of its dots is at the picture's left and top, where nothing scrolls by itself
	bool rows, columns;          // each row or each column of tiles does
	uint8_t shift;               // the first column of tiles that has its own number in the scroll RAM
	bool opaque;
	bool front, back;            // which of the tiles are drawn: those before the sprites, and the others
	uint8_t mark[2];             // what those behind and those in front leave for the sprites
};
void k007121MapDraw(const struct K007121* k, const struct K007121Wiring* w, struct KonamiPicture* p, const struct KonamiClip* c, const struct K007121Map* m);
struct K007121Sprites {
	int right;                   // how far the board's timing moves them
	unsigned colors;             // the first of their sets
	uint32_t first;              // and of their tiles
	bool plain;                  // over all that is there, or
	uint32_t under;              // beneath these marks
};
void k007121SpritesDraw(const struct K007121* k, const struct K007121Wiring* w, struct KonamiPicture* p, const struct KonamiClip* c,
	const struct K007121Sprites* how);

#endif
