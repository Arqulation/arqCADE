/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/dkong_v.cpp (BSD-3-Clause). */

// The picture of Nintendo's boards of 1980 to 1983: a map of characters whose colors depend on the place, at most 16 sprites a line, and on the two
// oldest a grid of lines with stars between them behind it all, whose blue fades with the voltage of a few capacitors.

#ifndef ARQCADE_DKONGVIDEO_H
#define ARQCADE_DKONGVIDEO_H

#include <stdbool.h>
#include <stdint.h>

enum { DKONG_MAP = 0x400, DKONG_SPRITES = 0x400, DKONG_LINES = 264, DKONG_BLANK = 40, DKONG_WIDTH = 256, DKONG_HEIGHT = 224 };
enum DkongColors { DKONG_TWO_PROMS, DKONG_THREE_PROMS, DKONG_RADAR, DKONG_RADAR_FIRST };
enum DkongSprites { DKONG_16_A_LINE, DKONG_16_WITH_BANKS, DKONG_ALL };
enum DkongBack { DKONG_NO_BACK, DKONG_GRID, DKONG_GRID_FIRST };  // the first one has a PROM more, which says where it is seen

struct DkongVideo {       // part of a board's state
	int32_t line;         // the next to be shown, from the blank's start
	int32_t pixels;       // the stars' oscillator
	int32_t one, two, between, inverted, other, blueCap, fadeCap, gridCap;  // volts, of 2^24
	uint32_t seed;        // for the noise that turns the grid over
	uint16_t place;       // in the ROM of the grid's lines
	uint8_t map[DKONG_MAP], sprites[DKONG_SPRITES];
	uint8_t bank, palette, spriteBank, turned;
	uint8_t gridOn, gridColor, gridWire;  // gridWire: from the sound processor
	uint8_t swings;       // from the sound latch: the grid may turn over
	uint8_t half, noise, over, grid, stars, blue;
};

bool dkongVideoLoad(struct DkongVideo* v, enum DkongColors colors, enum DkongSprites sprites, enum DkongBack back);
void dkongVideoFree(void);
void dkongVideoPower(void);
void dkongVideoTo(int line);  // shows the lines up to this one, which the beam is on, from the blank's start
void dkongVideoFrame(void);   // the last ones of the frame
void dkongVideoLoaded(void);

#endif
