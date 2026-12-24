/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k052109.cpp (BSD-3-Clause). */

// Konami's 052109 and 051962: three maps of 64 x 32 tiles of 8 x 8 dots, the first of which stands still while the other two scroll, as a whole,
// by rows or by columns. A tile has a code of 8 bits and a byte with its color, two bits of which choose one of four banks; which of these reach
// the ROMs and which the colors is each board's own. It makes the interrupts that belong to the beam's place too.

#ifndef ARQCADE_K052109_H
#define ARQCADE_K052109_H

#include "picture.h"

enum { K052109_RAM = 0x6000, K052109_WINDOW = 0x4000, K052109_LINES = 264, K052109_BLANK = 240, K052109_SEEN = 16 };
enum K052109Line { K052109_NMI = 1, K052109_FIRQ = 2, K052109_IRQ = 4 };

struct K052109 {                // part of a board's state
	uint8_t ram[K052109_RAM];   // the registers' last values among it
	uint8_t shownX[2][0x200], shownY[2][0x40];  // how the two maps lie, as it was when the picture began
	uint8_t bank[4], testBank[4];
	uint8_t shownScroll;
	uint8_t testColor;          // for reading the tiles' ROMs
	uint8_t romRead;            // its pin RMRD: the processor reads the ROMs, not the RAM
	uint8_t more;               // the board has the RAM for codes of 16 bits
	uint16_t nmiLine;
	uint8_t spare[2];
};
struct K052109Cell {
	uint32_t code;              // in: the 8 or 16 bits; out: the tile
	uint32_t color;             // in: its byte; out: the color, 16 dots' worth
	bool turnX;                 // left and right swapped, if the chip is told to allow it
	uint8_t kind;               // for boards that draw some of a map's tiles apart
};
struct K052109Wiring {
	struct ArcTiles tiles;
	const uint8_t* rom;
	uint32_t size;
	void (*cell)(unsigned layer, unsigned bank, struct K052109Cell* c);
	void (*line)(enum K052109Line which, bool on);  // an interrupt is asked for, or no more
};

bool k052109Load(struct K052109Wiring* w, const char* tag);  // the region of its ROMs. (A board without has other tiles for the wiring.)
void k052109Free(struct K052109Wiring* w);
void k052109Power(struct K052109* k);
uint8_t k052109Read(const struct K052109* k, const struct K052109Wiring* w, unsigned address);
void k052109Write(struct K052109* k, const struct K052109Wiring* w, unsigned address, uint8_t data);
void k052109Beam(struct K052109* k, const struct K052109Wiring* w, unsigned line);  // a line begins (none is missed)
void k052109Begins(struct K052109* k);  // the picture begins: how the maps lie now is how they are shown. (Beam does it by itself.)
enum { K052109_ALL = -1 };
void k052109Draw(const struct K052109* k, const struct K052109Wiring* w, struct KonamiPicture* p, unsigned layer, int kind, bool opaque, uint8_t mark);
void k052109Loaded(struct K052109* k);

#endif
