/* Copyright (c) Nicola Salmoria, Frank Palazzolo, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/ladybug.cpp, sraider.cpp, zerohour.cpp and zerohour_stars.cpp (BSD-3-Clause). */

#ifndef ARQCADE_UNIVERSAL_H
#define ARQCADE_UNIVERSAL_H

#include "../konami/layers.h"
#include "../konami/small.h"

// What Universal's boards of 1980 to 1982 have in common: the timing of the picture, the way from a dot's number to a color, and the stars.
enum { UNIVERSAL_HERTZ = 4914000, UNIVERSAL_DOTS = 312, UNIVERSAL_LINES = 262 };  // (half of a crystal of 9.828 MHz)
enum { UNIVERSAL_LEFT = 8, UNIVERSAL_WIDTH = 240, UNIVERSAL_FIRST = 32, UNIVERSAL_SEEN = 192, UNIVERSAL_BLANK = UNIVERSAL_FIRST + UNIVERSAL_SEEN };
enum { UNIVERSAL_RIGHT = 255, UNIVERSAL_BOTTOM = 255 };  // where 0 is once the picture is turned
#define UNIVERSAL_PICTURE .hertz = UNIVERSAL_HERTZ, .dots = UNIVERSAL_DOTS, .lines = UNIVERSAL_LINES, .left = UNIVERSAL_LEFT, .width = UNIVERSAL_WIDTH, \
	.first = UNIVERSAL_FIRST, .seen = UNIVERSAL_SEEN

bool universalBlank(void);               // the beam is in the blank now

// The board's first 32 colors, from a PROM. A part of a color has two bits, and `bits` says which they are: those of red, green and blue, the one
// with the weaker resistor first. low: a bit that is 0 makes it bright. measured: by round numbers for 470 and 220 ohms, and not by the resistors.
enum { UNIVERSAL_COLORS = 32 };
struct UniversalColors {
	uint8_t bits[3][2];
	bool low, measured;
};
bool universalColors(const struct UniversalColors* c);
// Behind them the PROM has the colors of the sprites, of four bits each; those of the characters come from their numbers.
enum { UNIVERSAL_LETTERS = 8, UNIVERSAL_SPRITES = 16 };
extern uint16_t universalPens[UNIVERSAL_LETTERS][4], universalSpritePens[UNIVERSAL_SPRITES][4];  // (without a dot of number 0)

// The stars: a shift register of 17 bits that takes a step with each dot of 256 lines of 256. Two pictures show the two halves of what it makes, and
// then all begins at another place: hence they move, by up to 4 1/2 dots a picture.
enum { UNIVERSAL_STARS = UNIVERSAL_COLORS };  // their first color, of 32
struct UniversalStars {                  // part of a board's state
	uint16_t place;
	uint8_t on, speed;                   // speed: 0 to 7, of which 4 and 5 are the slowest, one each way
	uint8_t second;                      // the second half is shown
	uint8_t spare[3];
};
void universalStarsLoad(void);           // their colors, too
void universalStarsOn(struct UniversalStars* s, bool on);
void universalStarsNext(struct UniversalStars* s);  // at the blank's end
// every: a star can be in each line. None is seen to the right of `right`.
void universalStarsShow(const struct UniversalStars* s, struct KonamiPicture* p, bool every, int right);

#endif
