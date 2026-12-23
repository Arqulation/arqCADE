/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas32_v.cpp (BSD-3-Clause). */

// The picture of Sega's System 32 and Multi 32, 416 or 320 x 224: two layers of tiles that grow and shrink, two that move line
// by line, one of text and one of plain dots, sprites drawn into two frame buffers that take turns, and a mixer that blends
// them. Multi 32 has a second mixer, with colors and sprites of its own, for a second screen of the same layers.

#ifndef ARQCADE_S32VIDEO_H
#define ARQCADE_S32VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { S32_WIDTH = 416, S32_NARROW = 320, S32_HEIGHT = 224, S32_COLORS = 0x4000, S32_SCREENS = 2 };

struct S32Video {                        // part of a board's state
	uint16_t ram[0x10000];               // the layers' maps, the text's dots and the registers
	uint16_t sprites[0x10000];
	uint16_t colors[S32_SCREENS][S32_COLORS];
	uint16_t mixer[S32_SCREENS][0x40];
	uint8_t control[8], latched[8];      // the sprite chip's registers, and as they were when the buffers last changed places
	uint8_t wait;                        // pictures until the sprites are drawn again
	uint8_t front;                       // the frame buffer that is shown
	uint8_t shown[S32_SCREENS];
	uint8_t bank;                        // of the tiles, from the I/O chip
	uint8_t spare[3];
	uint16_t dots[S32_SCREENS][2][S32_HEIGHT][S32_WIDTH];  // the frame buffers; the second screen's last, as few boards have it
};
static inline size_t s32VideoSize(unsigned screens) {  // of what a board with so many has to keep
	return offsetof(struct S32Video, dots) + screens * sizeof(((struct S32Video*) 0)->dots[0]);
}

struct S32Graphics {
	uint8_t* tiles;                      // a byte a dot, 256 to a tile
	uint32_t tileCount;
	const uint8_t* sprites;
	uint32_t spriteBanks;                // of 4 MiB
	bool multi;
};
bool s32Tiles(struct S32Graphics* g, const uint8_t* data, uint32_t size);  // false when there is no memory for them

void s32VideoPower(struct S32Video* v, unsigned screens);
void s32VideoLoaded(struct S32Video* v);
uint8_t s32ControlRead(const struct S32Video* v, unsigned n);
static inline void s32ControlWrite(struct S32Video* v, unsigned n, uint8_t data) {
	v->control[n & 7] = data;
}
// Shortly after the blank's end: the frame buffers change places and the next one is drawn, if it is time
void s32Sprites(struct S32Video* v, const struct S32Graphics* g);
static inline unsigned s32Width(const struct S32Video* v) {
	return v->ram[0x1FF00 / 2] & 0x8000 ? S32_WIDTH : S32_NARROW;
}
// The picture as XRGB8888, a screen from first to end-1 after the other to the right, with so many dots to a line of out
void s32Draw(const struct S32Video* v, const struct S32Graphics* g, unsigned first, unsigned end, uint32_t* out, unsigned pitch);

#endif
