/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs023_video.cpp (BSD-3-Clause). */

// IGS's 023 draws the PGM's picture of 448 by 224 dots: a background of tiles of 32 by 32 dots whose lines can each be moved, 256 sprites that can be
// made smaller and larger, and a layer of text in front. At each blank it takes the list of the sprites from the 68000's RAM.
//
// A sprite is in two ROMs. One has a bit for each of its dots, in words of 16: a zero is a dot with a color, and the colors come in that order from the
// other ROM, three of five bits to a word. So a sprite can only be read from its first dot on.

#ifndef ARQCADE_IGS023_H
#define ARQCADE_IGS023_H

#include <stdbool.h>
#include <stdint.h>

enum { IGS023_WIDE = 448, IGS023_HIGH = 224, IGS023_LIST = 256, IGS023_COLORS = 0x1000 };
struct Igs023 {                       // part of a board's state
	uint16_t back[0x800];             // the background's map, 64 by 16 tiles of two words
	uint16_t text[0x1000];            // the text's, 64 by 32
	uint16_t rows[0x800];             // how far each line of the background is moved
	uint16_t sprites[0x800];          // the list as it was last taken, eight words to a sprite
	uint16_t zoom[0x20];              // for each of 16 sizes, which of 32 dots are left out or doubled
	uint16_t colors[IGS023_COLORS];   // (the RAM beside the chip; it uses the first A00)
	uint16_t backY, backX, scale, textY, textX;
	uint16_t control;
	uint16_t drawn[IGS023_LIST * 5];  // the sprites of the next picture, and their sizes as they were then
	uint16_t drawnZoom[0x20];
	uint16_t drawnCount;
	uint16_t spare[3];
};
struct Igs023Of {                     // the ROMs, words with the lower byte first
	const uint8_t *tiles, *colors, *masks;
	uint32_t tilesSize, colorsSize, masksSize;
};
enum { IGS023_SPRITES = 1, IGS023_LINES = 4, IGS023_BLANK = 8, IGS023_NO_TEXT = 0x800, IGS023_NO_BACK = 0x1000, IGS023_NO_FRONT = 0x2000 };  // the control register

// A register at one of the chip's addresses from 1000 on (B00000 on the PGM). line: the one that is drawn now
uint16_t igs023Read(const struct Igs023* v, unsigned address, unsigned line);
void igs023Write(struct Igs023* v, unsigned address, uint16_t data, uint16_t mask);
void igs023Blank(struct Igs023* v, const uint16_t* ram);  // takes the list, five words to a sprite, if it is told to
void igs023Draw(const struct Igs023* v, const struct Igs023Of* of, uint32_t* picture);
void igs023Loaded(struct Igs023* v);

#endif
