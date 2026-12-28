/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The picture of Sega's System 24, 496 x 384: two layers of tiles that each have a second one behind a window, sprites made of
// tiles that grow and shrink and clip one another, and a chip that says what is before what.

#ifndef ARQCADE_S24VIDEO_H
#define ARQCADE_S24VIDEO_H

#include <stdint.h>

enum { S24_WIDTH = 496, S24_HEIGHT = 384, S24_COLORS = 0x2000 };

struct S24Video {
	uint16_t tile[0x8000];      // four maps of 64 x 64, the lines' places, the scroll registers, and the windows
	uint16_t dots[0x10000];     // 4,096 tiles, 4 bits a dot
	uint16_t sprite[0x20000];   // the list, the colors and the dots of the sprites
	uint16_t color[S24_COLORS];
	uint16_t mixer[16];
};

// The sprites in their order, of which s24Lines draws those that are there: whenever their memory has changed
void s24List(const struct S24Video* v);

// Lines from..to-1 as color numbers, S24_COLORS more for one in a shadow, 0xFFFF for black. out is the whole picture.
void s24Lines(const struct S24Video* v, unsigned from, unsigned to, uint16_t* out);
void s24Show(const struct S24Video* v, const uint16_t* picture);  // arcPicture from that

#endif
