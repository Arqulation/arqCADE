/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The PROM that chooses between the chips' pictures on most of Konami's boards of 1987 to 1989, dot by dot. Its address says which of the maps and the sprites have a dot
// there that isn't 0, what some bits of the sprite's color byte are, and whether a shadow lies there. Two bits of its answer say whose color is seen, and a third is 0
// where it is darkened. How each board wires its address follows from what the PROMs hold: only one way makes an order of the pictures out of each of them.

#ifndef ARQCADE_KONAMI_MIXPROM_H
#define ARQCADE_KONAMI_MIXPROM_H

#include "picture.h"

enum { MIX_PARTS = 4, MIX_BITS = 3, MIX_COLORS = 0x800 };     // a part's dot has a color's number, and above it three bits that the PROM may look at
enum { MIX_FIXED, MIX_A, MIX_B, MIX_SPRITES, MIX_TURNED };    // the 052109's three maps, the 051960's sprites, the 051316's map

struct KonamiMixWiring {
	uint8_t from[MIX_PARTS];             // whose picture each of the four answers stands for
	uint8_t dots[MIX_PARTS];             // the bits of a color's number that are 0 where the picture is see-through
	uint16_t solid[MIX_PARTS];           // the address line that says that it isn't
	uint16_t bits[MIX_PARTS][MIX_BITS];  // the lines of the three bits; 0 for none
	uint8_t first;                       // the lowest of the three among those of a sprite's color byte
	uint16_t shadow;                     // the line of a shadow
	uint16_t turned;                     // lines that are the other way up
	uint16_t at;                         // where the PROM is in the region of them
};

struct KonamiMixer {
	const uint8_t* rom;                  // NULL without one
	uint16_t turned;
	struct KonamiPicture part[MIX_PARTS];
	uint16_t lines[MIX_PARTS][64];       // those that each picture holds, by the upper five bits of a dot and whether it is see-through
	uint8_t dots[MIX_PARTS];
};

// Whether the set has the PROM and there was memory for the pictures. (Their shape is that of p.)
bool konamiMixerLoad(struct KonamiMixer* m, const struct KonamiMixWiring* w, const struct KonamiPicture* p);
void konamiMixerFree(struct KonamiMixer* m);
// Out of the four pictures; `lines` are those of the address that the board itself holds
void konamiMix(struct KonamiPicture* p, const struct KonamiMixer* m, unsigned lines);

#endif
