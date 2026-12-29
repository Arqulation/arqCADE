/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How the tiles lie in the memories: after MAME's dataeast/cninja.cpp, dataeast/cbuster.cpp, dataeast/rohga.cpp, dataeast/captaven.cpp and
 * dataeast/fghthist.cpp (BSD-3-Clause). */

// What the boards around a DECO16IC have in common to put a picture's lines together: up to four playfields and two lists of sprites, whose
// dots are numbers of colors until the board says what is over what.

#ifndef ARQCADE_DECOLINES_H
#define ARQCADE_DECOLINES_H

#include "deco16.h"
#include "deco52.h"
#include "../simd.h"

enum { DECO_HUES = 0x1000, DECO_TOP = 8, DECO_BOTTOM = 248 };  // the picture's lines
struct DecoLines {
	const struct Deco16* chips;            // of the board's state: the one with the first two playfields, and after it the others'
	struct Deco16Look look[4];
	struct Deco52Look looks[2];
	uint16_t width;
	bool turned;                           // the picture is
	uint16_t dots[4][DECO52_WIDE];         // a line of each playfield
	uint16_t sprites[2][DECO52_LINES * DECO52_WIDE];  // the sprites, as deco52Draw has them
	uint8_t level[DECO52_WIDE];            // which playfields a line has where, for sprites that are behind some of them
	uint32_t hues[DECO_HUES];
};
extern struct DecoLines deco;

void decoFill(uint32_t* out, unsigned color);        // begins a line
bool decoField(unsigned n, int y);                   // a line of a playfield into deco.dots[n]; false if it is switched off
bool decoBoth(unsigned chip, int y, Dots (*mix)(Dots one, Dots two));  // or of a chip's two as one, into the first's
void decoPut(const uint16_t* from, uint32_t* out, uint8_t as);     // over what is there. as: its bit in deco.level
void decoPutAll(const uint16_t* from, uint32_t* out, uint8_t as);  // the transparent ones too
void decoOver(unsigned n, int y, uint32_t* out, uint8_t as);       // a playfield, by the one or the other
void decoUnder(unsigned n, int y, uint32_t* out, uint8_t as);

// The bits of a sprite's dot that the boards use: its color's from DECO_COLOR on, and those that say what it is over
enum { DECO_COLOR = 8, DECO_HIGHER = 0x2000, DECO_HIGHEST = 0x4000, DECO_FIRST_BIT = 0x8000 };
static inline unsigned decoHue(uint16_t dot, unsigned colors, unsigned bits, unsigned planes) {
	return (colors + ((dot >> DECO_COLOR & bits) << planes) + (dot & 0xFF)) & (DECO_HUES - 1);
}
static inline const uint16_t* decoSpriteLine(unsigned chip, int y) {
	return deco.sprites[chip] + y * deco.width;
}
// Those sprites whose bits under a mask are such ones, over what is there. seen: how much of them is seen, of 256
void decoSprites(unsigned chip, int y, uint32_t* out, uint16_t mask, uint16_t is, unsigned colors, unsigned bits, unsigned seen);
// All of them, each behind the playfields that two of its bits say
void decoSpritesAmong(unsigned chip, int y, uint32_t* out, const uint8_t behind[4], unsigned shift, unsigned colors, unsigned bits, unsigned planes);

// The tiles in a memory: 8 or 16 dots wide and high, with two planes in the two bytes of a word, and the others in another part of the memory; or
// with those parts the other way round (BACK); or all planes in the bytes of one or two words (BYTES); or a dot's four bits side by side, as
// pktgaldxb's copy has them (NIBBLES)
enum DecoKind {
	DECO_NO_TILES, DECO_SMALL, DECO_LARGE, DECO_SMALL_BACK, DECO_LARGE_BACK, DECO_SMALL_BYTES, DECO_LARGE_BYTES, DECO_LARGE_5, DECO_LARGE_6, DECO_LARGE_8,
	DECO_LARGE_5_BYTES, DECO_LARGE_NIBBLES,
};
struct DecoSet {
	const char* tag;
	uint8_t kind;
};
bool decoSetLoad(struct ArcTiles* tiles, const struct DecoSet* set);  // true too if there is no such memory: no tiles then

#endif
