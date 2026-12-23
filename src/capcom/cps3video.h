/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CPS3's picture: sprites of 16 by 16 blocks that zoom, four tile layers drawn among them as sprites are, everything
// through a frame buffer that zooms as a whole, and a layer of 8 by 8 characters over it.

#ifndef ARQCADE_CPS3VIDEO_H
#define ARQCADE_CPS3VIDEO_H

#include <stdint.h>

enum {
	CPS3_CHARACTERS = 0x800000,  // bytes of character RAM, one a dot
	CPS3_OBJECT_RAM = 0x80000,
	CPS3_COLORS = 0x20000,
	CPS3_TEXT_RAM = 0x8000,
	CPS3_WIDTH_MAX = 512, CPS3_HEIGHT = 224,
};

struct Cps3Picture {
	const uint8_t* characters;
	const uint32_t* objects;     // the sprites' RAM as it is now, in words: the tile layers and their line scroll
	const uint32_t* list;        // the sprite lists as they were copied
	const uint32_t* scroll;      // the lists' 8 scroll registers, copied with them
	const uint32_t* layers;      // 4 registers for each of the 4 layers
	const uint32_t* screen;      // the 8 registers of the screen's size and zoom
	const uint32_t* colors;      // XRGB8888
	const uint8_t* text;
	unsigned textColors, textScroll;
};

unsigned cps3Width(const uint32_t* screen);  // the dots in a line that the registers ask for, 0 for none that makes sense
void cps3Draw(const struct Cps3Picture* p, unsigned width, uint32_t* out);

#endif
