/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's fuuki/fuukitmap.cpp and fuuki/fuukispr.cpp (BSD-3-Clause). */

// Fuuki's picture chips FI-002K and FI-003K: two maps of 16 x 16 dots a tile and one of 8 x 8, which has two pictures to choose from, in an order that the
// program sets, and sprites made of up to 16 x 16 tiles, shrunk down to half their size and each behind as many of the maps as it says. The chips ask for
// an interrupt when the blank starts, once within it, and at the end of any line that the program names.

#ifndef ARQCADE_FUUKIVIDEO_H
#define ARQCADE_FUUKIVIDEO_H

#include "../board.h"

enum {
	FUUKI_WIDTH = 320, FUUKI_HEIGHT = 240, FUUKI_LINES = 256, FUUKI_FRAMES = 60, FUUKI_BLANK = FUUKI_LINES - FUUKI_HEIGHT,
	FUUKI_MAP = 0x1000, FUUKI_SPRITES = 0x1000, FUUKI_COLORS = 0x2000,                       // in words
	FUUKI_TICKS_LINE = 4096, FUUKI_TICKS = FUUKI_LINES * FUUKI_TICKS_LINE, FUUKI_BASE = FUUKI_TICKS * FUUKI_FRAMES,  // ticks to a line, a frame, a second
	FUUKI_BLANK_LEVEL = 3, FUUKI_WITHIN_LEVEL = 1, FUUKI_LINE_LEVEL = 5,                      // the interrupts
	FUUKI_WITHIN = 8 * FUUKI_TICKS_LINE,                                                      // when the one within the blank comes
};
struct FuukiVideo {                      // part of a board's state
	uint16_t map[4][FUUKI_MAP];      // two for the maps of large tiles, two for the third
	uint16_t sprites[FUUKI_SPRITES], colors[FUUKI_COLORS];
	uint16_t regs[16], turn[2], order;
	uint16_t spare;
	int32_t line;                    // when the line's interrupt comes next, in ticks from the frame's start
	uint8_t asked;                   // the interrupts that wait, a bit for each level
	uint8_t also[3];
};
struct FuukiWiring {
	const uint8_t *tiles[3], *sprites;
	uint32_t count[3], spriteCount;
	uint16_t turnedRight, textRight; // how far the large maps lie across when the picture is turned over, and the third at all times
	bool deep;                       // the first map has 256 colors to a tile too, and both take them in steps of 256
	bool narrow;                     // in MAME a line has nothing but its dots
};

// Decodes the tiles of 256 colors where they are. False if one of the memories is missing
bool fuukiLoad(struct FuukiWiring* w);
void fuukiPower(struct FuukiVideo* v, const struct FuukiWiring* w);
unsigned fuukiLevel(const struct FuukiVideo* v);  // of the highest interrupt that waits, or 0
// The registers at 8C0000 to 8EFFFF. now: ticks from the frame's start. A write may move the line's interrupt: true then, and the board has to look anew
// at how far its processor may run.
uint16_t fuukiRead(const struct FuukiVideo* v, uint32_t at);
bool fuukiWrite(struct FuukiVideo* v, const struct FuukiWiring* w, uint32_t at, uint16_t data, uint16_t mask, uint64_t now);
void fuukiLine(struct FuukiVideo* v, const struct FuukiWiring* w);  // the line's interrupt
// The rest of the picture, with these sprites: at the frame's end. banks: which 4,000h tiles each quarter of the sprites' numbers means, 4 bits each
void fuukiShow(struct FuukiVideo* v, const struct FuukiWiring* w, const uint16_t* sprites, uint16_t banks);
void fuukiLoaded(struct FuukiVideo* v);

#endif
