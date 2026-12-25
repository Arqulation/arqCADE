/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The picture of Konami's boards while it is put together: the number of a color for each dot, and beside it what has been drawn there, by
// which sprites, drawn from the front to the back, know what they go beneath. Dots are at the places that the board's chips count from.

#ifndef ARQCADE_KONAMI_PICTURE_H
#define ARQCADE_KONAMI_PICTURE_H

#include "../tiles.h"

enum {
	KONAMI_DARK = 0x8000,         // of a dot's color: a shadow lies on it
	KONAMI_BRIGHT = 0x4000,       // or a light
	KONAMI_COLORS = 0x4000,
	KONAMI_SHADES = 14,           // on boards with three kinds of shadows: how far their number, 1 to 3, is up in a dot
	KONAMI_MIXED = 0x2000,        // on boards that mix two dots, whose colors' numbers are smaller: what is in `beneath` shines through this one
	KONAMI_SPRITE = 31,           // what a sprite's dot leaves as the mark, seen or not
	KONAMI_SHADED = 0x80,         // a shadow has been cast here, and no other follows
	KONAMI_SHADED_FAR = 0xC0,     // and it falls on sprites further back too
	KONAMI_MARKS = 31,            // the layers' bits, whose sum is a number: a sprite has a bit for each of the 32 sums that it is hidden by
	KONAMI_ALONE = 0x40,          // with a layer's bit: where it is drawn, those of the layers beneath are gone
};
// The sums that have a layer's bit in them, for the masks of sprites
enum { KONAMI_UNDER_1 = 0xAAAAAAAA, KONAMI_UNDER_2 = 0xCCCCCCCC, KONAMI_UNDER_4 = 0xF0F0F0F0, KONAMI_UNDER_8 = 0xFF00FF00 };

struct KonamiPicture {
	int left, top, width, height;    // what is seen
	int from, to;                    // those of its lines that are drawn now, counted from the top: a program may change something halfway down
	bool turnX, turnY;               // it is shown the other way round
	uint16_t* dots;                  // width to a line
	uint8_t* marks;
	uint16_t* beneath;               // NULL for boards that don't mix
};
bool konamiPictureLoad(struct KonamiPicture* p, int left, int top, int width, int height);
bool konamiPictureMixes(struct KonamiPicture* p);  // it is one of a board that mixes
void konamiPictureFree(struct KonamiPicture* p);
void konamiPictureUnmark(struct KonamiPicture* p);  // begins a picture whose first layer has a dot everywhere
void konamiPictureFill(struct KonamiPicture* p, unsigned color);  // and nothing drawn yet
// Into arcPicture: the colors as they are, under a shadow and under a light (these two may be NULL where nothing casts any)
void konamiPictureShow(const struct KonamiPicture* p, const uint32_t* colors, const uint32_t* dark, const uint32_t* bright);

struct KonamiClip {
	int left, top, right, bottom;    // without the last two
};
struct KonamiClip konamiClip(const struct KonamiPicture* p);  // the lines that are drawn now

enum { KONAMI_OPAQUE, KONAMI_SHADOW = 2, KONAMI_SHADOW_FAR = 3 };
struct KonamiStamp {                 // 16 x 16 dots, a byte each, of which 0 isn't drawn
	const uint8_t* dots;
	uint8_t columns, rows;           // how many dots there are where they aren't 16 x 16, else 0
	uint32_t color;                  // its first
	uint32_t under;                  // the marks that hide it: a bit for each sum of layers
	uint16_t shade;                  // what its shadow is: KONAMI_DARK or KONAMI_BRIGHT
	uint8_t last;                    // the highest number of a dot
	uint8_t kind;                    // what dots with that number are: opaque as the others, or a shadow
	bool all;                        // every dot is a shadow
	bool turnX, turnY;
	bool plain;                      // without marks: over all that is there
};
// Drawn width x height large
void konamiStamp(struct KonamiPicture* p, const struct KonamiClip* c, const struct KonamiStamp* s, int x, int y, int width, int height);

// The colors of boards with 5 bits for each of blue, green and red, as big-endian words
void konamiColors(const uint8_t* words, unsigned count, uint32_t* colors);
// The same from the host's words; or of red, green and blue
void konamiColorsBgr(const uint16_t* words, unsigned count, uint32_t* colors);
void konamiColorsRgb(const uint16_t* words, unsigned count, uint32_t* colors);
// Those of 8 bits for each part, in two words: red, green, blue; or the other way round
void konamiColorsWide(const uint16_t* words, unsigned count, uint32_t* colors);
void konamiColorsWideBgr(const uint16_t* words, unsigned count, uint32_t* colors);
// And what a shadow or a light makes of them: each part times a factor. (MAME has 0.6, and one over that, for boards that nobody has measured.)
void konamiShade(const uint32_t* colors, unsigned count, float factor, uint32_t* shaded);

#endif
