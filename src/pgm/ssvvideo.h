/* Copyright (c) Luca Elia, Roberto Zandona, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/ssv_v.cpp (BSD-3-Clause). */

// The picture of the SSV's ST-0006. It has nothing but sprites: a list in RAM names groups of up to 32, and each of those is a rectangle of tiles of 16x8
// dots, or a strip of 64 lines of one of eight maps, whose tiles lie in the same RAM. Map 0 is behind everything.

#ifndef ARQCADE_SSVVIDEO_H
#define ARQCADE_SSVVIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { SSV_WIDTH = 352, SSV_HEIGHT = 240, SSV_SPRITES = 0x20000, SSV_REGS = 0x40, SSV_COLORS = 0x8000, SSV_TILE = 128 };
struct SsvTiles {
	const uint8_t* dots;          // a byte each. Rows 2n and 2n + 1 of tile t are the 32 bytes at t * pitch + n * part
	uint32_t count, pitch, part;
	bool straight;                // the upper four bits of a tile's number lie as they should, and not the other way round
};
struct SsvPicture {
	const uint16_t *sprites, *regs;
	const struct SsvTiles* tiles;
	int width, height;
	uint16_t (*lines)[SSV_WIDTH];  // colors of 15 bits
};
void ssvTilesLoad(struct SsvTiles* t, uint8_t* data, size_t size);  // the ROMs' planes become dots in their place
void ssvDraw(const struct SsvPicture* p, int from, int to);

#endif
