/* Copyright (c) R. Belmont, Acho A. Tang, Phil Stroffolino, Olivier Galibert, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/konamigx_v.cpp, k053246_k053247_k055673.cpp and k054338.cpp (BSD-3-Clause). */

// How Konami's boards with a 055673 for the sprites put their picture together. The 055555 gives each source of dots a number, of which the
// lowest is in front, and each sprite has one of its own, and another for its shadow. Dots may let what lies behind them shine through, by
// shares that the 054338 keeps, and a map may be darker as a whole. All of it is drawn from the back to the front, and what sprites do among
// themselves is told by their depths.

#ifndef ARQCADE_KONAMI_GXMIX_H
#define ARQCADE_KONAMI_GXMIX_H

#include "k053247.h"
#include "k054338.h"
#include "k055555.h"
#include "k056832.h"

struct GxMix {                                // part of a board's state: what MAME keeps from one picture to the next
	int16_t shadows[9];                       // what the shadows added in the one before, by which it tells whether they are on
	uint8_t bright;                           // how bright the last map was, which stays for all that follows
	uint8_t kind;                             // the mix that a tile asked for last, which all others with one get
	uint8_t spare[4];
};
struct GxSprite {
	uint32_t code;
	uint16_t word;                            // in: the seventh of its words in the list
	uint32_t color;                           // out: its colors' number, counted in sprites' colors
	uint8_t number;                           // where it lies among the other sources
	uint8_t mix;                              // which of the 054338's three mixes it is drawn with, 0 for none
	bool shadow;                              // it is nothing but a shadow
	bool bare;                                // it has none, whatever its word says
};
struct GxChips {
	const struct K056832* maps;
	const struct K056832Wiring* mapsWiring;   // whose cells' kinds are the mixes that tiles ask for
	const struct K053247* sprites;
	const struct K053247Wiring* spritesWiring;
	const struct K055555* chooser;
	const struct K054338* mixer;
	void (*sprite)(struct GxSprite* s);
	unsigned colors;                          // how many there are: a power of two
	uint8_t bits;                             // of a sprite's dots
	uint8_t forced;                           // maps, a bit each, for which MAME takes the first mix whatever the registers say
	bool flat;                                // all sprites are equally deep
	bool first;                               // the source SUB1 is there: its dots are in the picture, where that is marked
	bool second;                              // or the source SUB2 is, in the same way
	bool either;                              // SUB1 is there when SUB1 or SUB2 is switched on
	bool firstMixes;                          // MAME knows how to mix it
	bool runs;                                // the color behind it all comes from the 055555: one, or one for each line or column
	uint16_t runsLeft, runsTop;               // the picture's first column and line, as it counts them
	bool thirdBySecond;                       // map C lies 20 behind map B, whatever its own number (MAME, for le2)
	bool shadowsAbove;                        // no sprite's shadow lies lower than a map that the registers let none fall on
	bool fewer;                               // MAME leaves out sprites that it can't draw right: those with a word of 0800 or 1000 and more
	bool always;                              // MAME mixes whatever the 054338 says, has SUB1 on, and every shadow equally dark (its rushingheroes_hack)
	bool shareIsFront;                        // MAME's way around with the 054338's shares
};

void gxPower(struct GxMix* m);
void gxMix(struct GxMix* m, const struct GxChips* c, const struct KonamiPicture* p, const uint32_t* colors);  // the picture's lines, into arcPicture

#endif
