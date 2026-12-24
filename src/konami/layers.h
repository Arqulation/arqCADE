/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Maps of tiles, and sprites, for the boards on small.h whose picture isn't made by a chip that has a file of its own. All places are those that the
// board counts, where the picture's left and top are whatever its machine says.

#ifndef ARQCADE_KONAMI_LAYERS_H
#define ARQCADE_KONAMI_LAYERS_H

#include "picture.h"

struct SmallLayer {
	const struct ArcTiles* tiles;
	uint16_t columns, rows;      // how many tiles it has
	struct ArcCell (*cell)(unsigned column, unsigned row);
};
// clip: NULL for all of it; x and y: which of the layer's dots is at the place (0, 0). Only the lines that p says are drawn.
void smallLayer(struct KonamiPicture* p, const struct KonamiClip* clip, const struct SmallLayer* l, int x, int y);
void smallLayerRows(struct KonamiPicture* p, const struct KonamiClip* clip, const struct SmallLayer* l, const int16_t* x, int y);  // an x to each of its rows
void smallLayerColumns(struct KonamiPicture* p, const struct KonamiClip* clip, const struct SmallLayer* l, int x, const int16_t* y);  // a y to each column
void smallSprite(struct KonamiPicture* p, const struct ArcTiles* t, uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y);

// Tiles of 8 x 8 dots, four bits each, the left one in a byte's upper half; and those of 16 x 16, which are four such.
bool smallTiles8(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size);  // a part of a region; size 0: all from there on
bool smallTiles16(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size);
bool smallTiles16Rows(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size);  // the same, but a row's sixteen dots follow each other
// Those of the boards before them, of 8 or 16 dots a side: four dots to a byte, two bits of each, and eight such one below the other before the next
// four. halves: another two bits, the higher ones, are at the same place in the second half.
bool smallTilesFours(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size, unsigned side, bool halves);

// Colors out of PROMs, whose bits go through resistors to the three wires, each of which has one more to ground (`down`, or 0). They become the board's first.
void smallColors332(const uint8_t* prom, unsigned count, uint32_t down);  // a byte a color: 1 k, 470 and 220 ohms for red, the same for green, 470 and 220 for blue
// The same by the round numbers that some boards' levels were measured as. (upperTwo: blue has the weights of the upper two of three)
void smallColorsRound(const uint8_t* prom, unsigned count, bool upperTwo);
void smallTable332(uint32_t colors[256], uint32_t down, unsigned brightest);  // what each such byte is, for boards that have them in RAM
void smallColors444(const uint8_t* proms, const uint32_t ohms[4], uint32_t down);  // 256 of them from three PROMs, for red, green and blue

// What color each number of a dot has in each set of colors, out of a PROM of 4 bits; `first` is or'ed to them. And which are clear: none of them,
// those for which the PROM has a 0, or a dot whose own number is 0.
enum SmallClear { SMALL_CLEAR_NONE, SMALL_CLEAR_COLOR, SMALL_CLEAR_DOT };
void smallPens(uint16_t (*pens)[16], const uint8_t* prom, unsigned sets, unsigned dots, unsigned first, enum SmallClear clear);
extern const uint16_t smallNothing[16];  // for a tile that isn't drawn

#endif
