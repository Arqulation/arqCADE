/* Copyright (c) Aaron Giles, Couriersud, Robbbert, Nicola Salmoria, Norbert Kehrer, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The picture of Namco's space board of 1979 and of all that was made of it: a map of 32 x 32 characters whose columns roll by themselves, eight
// sprites, eight shots, and stars that a shift register makes, of which each is a third of a dot wide or two.

#ifndef ARQCADE_GALAXIANVIDEO_H
#define ARQCADE_GALAXIANVIDEO_H

#include "../board.h"

enum { GALAXIAN_TOP = 16, GALAXIAN_BOTTOM = 240, GALAXIAN_HEIGHT = GALAXIAN_BOTTOM - GALAXIAN_TOP, GALAXIAN_ROCK = 0x800 };

enum GalaxianExtra {           // where a tile's or a sprite's number gets more bits from
	EXTRA_NONE, EXTRA_UPPER, EXTRA_FROGGER, EXTRA_BMXSTUNTS, EXTRA_BAGMANMC, EXTRA_PISCES, EXTRA_MIMONKEY, EXTRA_BATMAN2, EXTRA_MOONCRST, EXTRA_MOONQSR,
	EXTRA_MSHUTTLE, EXTRA_CALIPSO, EXTRA_JUMPBUG, EXTRA_NAMENAYO, EXTRA_SBHOEI, EXTRA_VIDEIGHT, EXTRA_DRIVFRCG, EXTRA_MARINER, EXTRA_RACKNROL, EXTRA_HAREM,
	EXTRA_DAMBUSTR, EXTRA_DKONGJRM, EXTRA_DKONGJRMC, EXTRA_DKINGJRV, EXTRA_AD2083, EXTRA_119, EXTRA_ROCK,
};
enum GalaxianShots { SHOTS_NONE, SHOTS_GALAXIAN, SHOTS_THEEND, SHOTS_SCRAMBLE, SHOTS_SFX, SHOTS_MSHUTTLE, SHOTS_DARKPLNT, SHOTS_RESCUE, SHOTS_DAMBUSTR };
enum GalaxianBack {            // what is behind it all
	BACK_BLACK, BACK_GALAXIAN, BACK_SCRAMBLE, BACK_ANTEATER, BACK_JUMPBUG, BACK_TURTLES, BACK_SFX, BACK_FROGGER, BACK_NAMENAYO, BACK_STRATGYX, BACK_RESCUE,
	BACK_MINEFLD, BACK_MARINER, BACK_AD2083, BACK_DAMBUSTR, BACK_ROCK,
};
enum GalaxianColors { COLORS_GALAXIAN, COLORS_MOONWAR, COLORS_EAGLE, COLORS_SBHOEI, COLORS_DARKPLNT, COLORS_DAMBUSTR };
enum GalaxianDots {            // how the dots of the tiles and the sprites lie in the ROMs
	DOTS_GALAXIAN, DOTS_16_COLORS, DOTS_NAMENAYO, DOTS_GFX2, DOTS_TENSPOT, DOTS_VIDEIGHT, DOTS_4IN1, DOTS_DEVILFSH, DOTS_NEWSIN7, DOTS_MRKOUGAR, DOTS_119,
};
enum {                         // flags
	LOOK_OLD = 1,              // MAME draws it in an older manner
	LOOK_ROWS = 2,             // its map lies on its side: rows roll, not columns
	LOOK_NIBBLES = 4,          // the two halves of a column's place are exchanged, and of a sprite's
	LOOK_SPLIT = 8,            // it has four lists of sprites, each for its part of the picture
	LOOK_OPAQUE = 16,          // the map covers what is behind it
	LOOK_BLACK = 32,           // nothing gives the background its blue
};
struct GalaxianLook {
	uint8_t tiles, sprites;    // enum GalaxianExtra
	uint8_t shots, back, colors, dots, flags;
	uint8_t lists, sprite;     // lists of sprites, and how many each has
	uint8_t list[2], shot;     // where they are in the object memory, in fours of bytes
};

struct GalaxianVideo {         // part of the board's state
	uint8_t codes[0x400], objects[0x400];
	uint8_t rock[GALAXIAN_ROCK];
	uint8_t rows[32], columns[32];  // namenayo's and racknrol's
	int64_t blinkAt;           // when the stars' lights change next, in fifths of a tick
	int32_t origin;            // which of the stars the picture begins with
	int32_t scroll, blinkOld;  // the same in MAME's older manner
	uint16_t rockX, rockY;
	uint8_t bank[5], back[4];  // back: whether it is on, and red, green, blue
	uint8_t flipX, flipY, stars, blink, moves;
	uint8_t shotColor, damColors, damSplit, k119, harem;
	uint8_t spare[4];
};

// The set's memories are read here; wide: how many of the picture's columns a dot is, 1 or as many as MAME shows. False if there is no memory for it
bool galaxianVideoLoad(const struct GalaxianLook* look, struct GalaxianVideo* v, unsigned wide, unsigned left, unsigned right);
void galaxianVideoFree(void);
bool galaxianVideoDots(const struct ArcMemory* tiles, const struct ArcMemory* sprites);  // others, for a board that changes them (and its colors, after that)
void galaxianVideoColors(const uint8_t* prom, unsigned size);
void galaxianVideoPower(void);
void galaxianVideoTo(int line);  // the picture up to this line of the beam's, but without it; before anything that shows changes
void galaxianVideoShow(void);    // the rest of it, at the blank
void galaxianVideoMoves(void);   // the stars, once a frame, as the picture begins
void galaxianVideoStars(uint8_t on, int line, int third);  // the beam is at this line and third of a dot
void galaxianVideoLoaded(void);

#endif
