/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Orca's video board OVG-46C: three maps of tiles, the columns of two of which scroll, and sixteen sprites

#ifndef ARQCADE_ORCA_OVG46C_H
#define ARQCADE_ORCA_OVG46C_H

#include "../konami/picture.h"

enum { OVG46C_MAP = 0x1000, OVG46C_FRONT = 0xC00, OVG46C_SHOWN = 0x400 };
struct Ovg46c {                      // where the board's memories have what: it goes by how the address lines of the two boards are wired
	uint16_t mapCode, mapHow, mapColor;     // of the two maps behind
	uint16_t code, how, color;              // and in the third memory: of the front map,
	uint16_t spriteDown, spriteHow, spriteCode;  // the sprites (place down and color; more of the number and the size; number and place across),
	uint16_t scroll[2];                     // and the maps' scrolls
	bool otherFlips;                        // which of two bits turns a sprite from left to right, and which from top to bottom
};
bool ovg46cLoad(void);               // its ROMs, and the colors
void ovg46cFree(void);
// memories: the two maps' and the front one's; order: what the program has written to say what is in front of what
void ovg46cShow(struct KonamiPicture* p, const struct Ovg46c* o, const uint8_t* const memories[3], uint8_t order);

#endif
