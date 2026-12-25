/* Copyright (c) Aaron Giles, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic16.cpp, sega16sp.cpp and segas16b_v.cpp (BSD-3-Clause). */

// The picture of Sega's System 16B: two scrolling layers of 16 pages of tiles, a text layer, and sprites that shrink.
// And of System 16A, which has 8 pages and sprites of one size; and of System 18, whose tiles are in smaller banks, with a
// picture of the Mega Drive's chip among the layers.

#ifndef ARQCADE_S16VIDEO_H
#define ARQCADE_S16VIDEO_H

#include "../simd.h"
#include <stdbool.h>
#include <stdint.h>

enum {
	S16_WIDTH = 320, S16_HEIGHT = 224,
	S16_TILE_WORDS = 0x8000, S16_TEXT_WORDS = 0x800, S16_SPRITE_WORDS = 0x800, S16_COLORS = 0x800,
};

// What the drawing reads that doesn't change under a frame
struct S16Rom {
	bool shortCodes;  // the text's codes have 8 bits and the colors stand a bit lower
	bool deep;        // the tiles have 4 planes and their colors 16 dots, and the sprites' colors come after twice as many
	bool fourPages;   // of the 8 that System 16A's layers choose from there are 4
	uint8_t* tiles;           // 8 rows of 8 dots for each tile, a byte a dot
	uint32_t tileCount;
	const uint16_t* sprites;  // in the host's order
	uint32_t spriteBanks;     // of 64K words, or of 32K on System 16A
	uint32_t spriteWords;     // of sprite RAM: 0x400, or 0x800 on some copied boards
	int spriteLeft, spriteTop;  // where a sprite at 0, 0 is
	unsigned bankShift;         // a tile bank has 1 << this many
	uint16_t colors;            // where the layers' and the text's begin (System 16B's boards)
};

struct S16Video {
	uint16_t tile[S16_TILE_WORDS], text[S16_TEXT_WORDS], sprite[S16_SPRITE_WORDS], color[S16_COLORS];
	uint16_t pages[4], down[4], across[4];  // the scroll registers, as they were in line 261: front, back, and the two's others
	uint8_t tileBank[8];      // 2 of them, or 8 on System 18
	uint8_t spriteBank[16];
	uint8_t shown, flip;
	uint8_t rows, columns;    // System 16A: each 8 lines, or 16 dots, of the layers have their own place
};

bool s16Tiles(struct S16Rom* rom, const uint8_t* planes, uint32_t size);  // makes rom->tiles (malloc)
void s16VideoPower(struct S16Video* v);
// The other chip's picture on System 18: a line of it, which of the four places from the back it has among the layers,
// and what sprites it is before (bits as in the layers' own)
struct S16Overlay {
	void (*line)(unsigned y, uint8_t* out);  // 320 dots: a color of 64, and 0x40 for one that is there
	uint8_t place, over;
};
enum { S16_OVERLAY = 0x1000 };  // its colors' numbers
void s16VideoLatch(struct S16Video* v);
void s16VideoLoaded(struct S16Video* v);
// Lines from..to-1 of the picture as color numbers, 0x800 more for one in a shadow, 0xFFFF for black. s16Sprites comes first in
// each picture: it draws them all, and does what the chip does to its RAM.
void s16Sprites(struct S16Video* v, const struct S16Rom* rom);
void s16Lines(const struct S16Video* v, const struct S16Rom* rom, const struct S16Overlay* other, unsigned from, unsigned to, uint16_t* out);
void s16aSprites(struct S16Video* v, const struct S16Rom* rom);
void s16CopySprites(struct S16Video* v, const struct S16Rom* rom, const uint8_t* order);  // System 16A's on copied boards; order: where each of an object's eight words is
void s16aLines(const struct S16Video* v, const struct S16Rom* rom, unsigned from, unsigned to, uint16_t* out);
// The colors of count words, and after them each one in a shadow, or lit where its highest bit is set
void s16Colors(const uint16_t* color, unsigned count, uint32_t* rgb);
// The parts of a line, for boards that mix them otherwise: a layer (0 in front, 1 behind; solid has its empty dots drawn in their
// tile's first color), the text (low: the mark of a tile without priority), and the dots s16Sprites made. over: which are there.
void s16Layer(const struct S16Video* v, const struct S16Rom* rom, unsigned which, unsigned y, bool solid, uint16_t* out, uint8_t* over);
void s16Text(const struct S16Video* v, const struct S16Rom* rom, unsigned y, uint8_t low, uint16_t* out, uint8_t* over);
void s16aLayer(const struct S16Video* v, const struct S16Rom* rom, unsigned which, unsigned y, bool solid, uint16_t* out, uint8_t* over);  // System 16A's
void s16aText(const struct S16Video* v, const struct S16Rom* rom, unsigned y, uint8_t low, uint16_t* out, uint8_t* over);
const uint16_t* s16Dots(unsigned y);  // bits 0-3 the dot, 4-9 the palette, 10-11 the priority (and 12-15 the Y Board's); 0xFFFF for none
// arcPicture from color numbers: from count on in a shadow, 0xFFFF for black
void s16Show(const uint16_t* picture, const uint16_t* color, unsigned count);

// Sprites' dots over a line's layers, each where its priority (two bits from `shift` on) is above what is in `over`: as own | (dot & mask), or, where
// (dot & darkMask) is darkIs, the color that is there `dark` further on. 0xFFFF is no dot.
static inline void s16Over(const uint16_t* dots, const uint8_t* over, uint16_t shift, uint16_t darkMask, uint16_t darkIs, uint16_t dark, uint16_t own, uint16_t mask,
	uint16_t* o) {
	typedef int16_t Signed __attribute__((vector_size(16)));
	for (unsigned x = 0; x < S16_WIDTH; x += 8) {
		uint64_t look[2];
		memcpy(look, dots + x, sizeof(look));
		if ((look[0] & look[1]) == UINT64_MAX) {
			continue;
		}
		Dots const dot = dotsLoad(dots + x), below = dotsLoad(o + x), level = (1 + (dot >> shift & 1)) * (1 + 3 * (dot >> shift >> 1 & 1));
		Dots const where = (Dots) (dot != 0xFFFF) & (Dots) ((Signed) level > (Signed) dotsWide(over + x));
		dotsStore(o + x, dotsPick(where, dotsPick((Dots) ((dot & darkMask) == darkIs), below + dark, (dot & mask) | own), below));
	}
}

#endif
