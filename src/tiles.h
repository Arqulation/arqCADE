/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// For the boards whose picture is made of tiles in ROMs of their own, with the dots in an order that is each board's own too: the tiles
// with a byte to a dot, and a picture of color numbers to put them in.

#ifndef ARQCADE_TILES_H
#define ARQCADE_TILES_H

#include "board.h"

enum { ARC_CLEAR = 0xFFFF };     // the pen of dots that aren't drawn

struct ArcLayout {               // where a tile's dots are: in bits from the tile's start, a byte's highest first
	uint8_t width, height, planes;
	uint32_t count, step;        // tiles, and the bits from one to the next
	uint32_t plane[8];           // the highest bit of a dot's number first
	uint32_t x[32], y[32];
};
struct ArcTiles {
	uint8_t* dots;
	uint32_t count;
	uint8_t width, height;
	uint8_t planes;              // a dot's bits as they were loaded; 0 where they aren't known
};
bool arcTilesLoad(struct ArcTiles* t, const struct ArcMemory* from, const struct ArcLayout* l);  // false if there is no memory for it
void arcTilesFree(struct ArcTiles* t);

// Some bits of a color, each of which goes through a resistor to the wire of a red, a green or a blue
struct ArcWire {
	uint8_t count;
	uint32_t ohms[8];            // the lowest bit's first
	uint32_t down, up;           // the resistors from there to ground and to the supply, or 0
};
// How bright every number of those bits is on each of them, so that the brightest of all is 255
void arcWires(const struct ArcWire* wires, unsigned count, uint8_t levels[][256]);

struct ArcCanvas {
	uint16_t* dots;
	int width, height;
	int left, top, right, bottom;  // where tiles are drawn: from left and top on, up to right and bottom but without them
};
void arcCanvasStart(struct ArcCanvas* c, uint16_t color);  // all of this color, and drawn in everywhere
// pens: the color number of each of the tile's dots' numbers, or ARC_CLEAR
void arcDraw(struct ArcCanvas* c, const struct ArcTiles* t, uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y);
struct ArcCell {                   // what is at one place of a map
	uint32_t tile;
	const uint16_t* pens;
	bool flipX, flipY;
};
// A map of so many columns and rows of tiles, that repeats, seen from its dot (x, y) on; or the whole of what is seen the other way round
void arcMap(struct ArcCanvas* c, const struct ArcTiles* t, unsigned columns, unsigned rows, unsigned x, unsigned y, bool turnX, bool turnY,
	struct ArcCell (*cell)(unsigned column, unsigned row));
void arcCanvasShow(const struct ArcCanvas* c, int left, int top, const uint32_t* colors);  // from there on, into arcPicture

#endif
