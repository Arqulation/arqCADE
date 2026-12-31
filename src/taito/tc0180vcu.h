/* Copyright (c) Nicola Salmoria, Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0180vcu.cpp (BSD-3-Clause). */

// Taito's TC0180VCU, all of a B board's picture but its colors: two layers of 16x16 tiles that scroll in bands, one of 8x8 text, and
// sprites, which it draws into one of two pages of memory while the other shows. The 68000 can draw there as well.

#ifndef ARQCADE_TC0180VCU_H
#define ARQCADE_TC0180VCU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TC0180_WIDTH = 320, TC0180_HEIGHT = 224, TC0180_TOP = 16 };  // what shows of its 512x256
struct Tc0180Rom {
	const uint32_t* rows;    // 8 for each 8x8 tile, a dot every 4 bits from the lowest; four of those are a 16x16 one
	uint32_t small, large;   // how many there are of each
	uint8_t sprites, back, front, text;  // the first of the 64 palettes (text: 16) each takes, of 16 colors
};
struct Tc0180 {              // part of the board's state
	uint16_t ram[0x8000];
	uint16_t second[0x2000]; // the sprites, and from 0x1C00 on the scrolling
	uint16_t control[16];
	uint16_t frame[2][256][512];
	uint8_t page;            // the one that shows
	uint8_t spare[7];
};
// One game's board has a layer of dots on top, between the front tiles and the sprites before them
struct Tc0180Dots {
	uint16_t ram[0x40000];   // 512 lines of 512 dots, each two wide, in the lower bytes
	uint16_t scroll[4];
};

bool tc0180RomSet(struct Tc0180Rom* rom, uint8_t* data, size_t size);  // rearranges the data where it is; false without memory for it
void tc0180Power(struct Tc0180* v);
void tc0180Loaded(struct Tc0180* v);
void tc0180Write(struct Tc0180* v, unsigned n, uint16_t data, uint16_t mask);
uint16_t tc0180FrameRead(const struct Tc0180* v, unsigned n);
void tc0180FrameWrite(struct Tc0180* v, unsigned n, uint16_t data, uint16_t mask);
void tc0180Blank(struct Tc0180* v, const struct Tc0180Rom* rom);       // the blank starts: the other page, and its sprites
void tc0180Draw(const struct Tc0180* v, const struct Tc0180Rom* rom, const struct Tc0180Dots* dots, uint16_t to[TC0180_HEIGHT][TC0180_WIDTH]);
// What goes before something of the board's own: the text, and with sprites those before the front tiles. 0 where there is none
void tc0180Front(const struct Tc0180* v, const struct Tc0180Rom* rom, bool sprites, uint16_t to[TC0180_HEIGHT][TC0180_WIDTH]);

#endif
