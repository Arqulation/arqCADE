/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k054156_k054157_k056832.cpp and .h (BSD-3-Clause). */

// Konami's 054156 with a 054157 or a 056832 beside it: four maps of tiles of 8 x 8 dots, put together out of 16 pages of 64 x 32 tiles that lie
// in four rows of four. Each map has a first page and is up to four pages wide and high. It scrolls as a whole, or by a number of its own for
// each line or for each eight of them. A map can also be of lines of 512 dots in the place of tiles.

#ifndef ARQCADE_K056832_H
#define ARQCADE_K056832_H

#include "picture.h"

enum { K056832_PAGES = 16, K056832_PAGE = 0x1000, K056832_LAYERS = 4, K056832_REGISTERS = 32, K056832_MORE = 4 };

struct K056832 {                                  // part of a board's state
	uint16_t ram[(K056832_PAGES + 1) * K056832_PAGE];  // two words a tile; behind the pages another one, for lines' scrolls only
	uint16_t registers[K056832_REGISTERS], more[K056832_MORE];
	uint8_t bank;                                 // that a board puts before the tiles' numbers
	uint8_t spare[7];
};
struct K056832Cell {
	uint32_t code;
	uint32_t color;                               // in: the 6 bits that the chip finds; out: the color, 16 dots' worth
	uint16_t word;                                // the tile's first word
	uint8_t turns;                                // 1: turned left to right, 2: upside down
	uint8_t kind;                                 // out: what the board says of the tile beside, 0 to 7
};
struct K056832Wiring {
	struct ArcTiles tiles;
	const uint8_t* rom;
	uint32_t size;
	bool fives;                                   // of 5 bits a dot (k056832LoadFives)
	int right[K056832_LAYERS], down[K056832_LAYERS];  // how far the board's timing moves the maps
	bool banks;                                   // the board has a bank of its own before the ROMs' address
	bool firstKeeps;                              // a page that two maps have is the first one's, not the last one's
	bool shares;                                  // or that of both
	bool lines;                                   // maps of lines are seen
	bool scrollsApart;                            // the lines' scrolls are in the page behind the others
	bool mirrored;                                // and lie another way for a turned picture
	void (*cell)(unsigned layer, struct K056832Cell* c);
};

extern const struct ArcLayout k056832Fours;       // the tiles of 4 bits a dot, without their count
bool k056832Load(struct K056832Wiring* w, const char* tag, const struct ArcLayout* layout);
bool k056832LoadFives(struct K056832Wiring* w, const char* tag);  // those of 5 bits, whose fifth is in a ROM of its own
void k056832Free(struct K056832Wiring* w);
void k056832Power(struct K056832* k);
void k056832Write(struct K056832* k, unsigned n, uint16_t data, uint16_t mask);      // a register,
void k056832WriteMore(struct K056832* k, unsigned n, uint16_t data, uint16_t mask);  // and one of the second chip's
uint16_t* k056832Word(struct K056832* k, unsigned n);  // a word of the page that the processor sees now
uint32_t k056832RomBank(const struct K056832* k, const struct K056832Wiring* w);     // the ROMs' part of 8 KB, or of 10, that it can read
uint16_t k056832Rom(const struct K056832* k, const struct K056832Wiring* w, unsigned n);  // a word there
unsigned k056832Bank(const struct K056832* k, const struct K056832Wiring* w, unsigned bits);  // what the chip puts in the place of two bits of a tile's number
static inline bool k056832Asks(const struct K056832* k, unsigned n) {  // whether an interrupt is wanted
	return k->registers[3] >> n & 1;
}

// A map, line by line
struct K056832Reader {
	const struct K056832* chip;
	const struct K056832Wiring* wiring;
	unsigned layer, columns, rows, scrolls;       // the map's size in pages, and how it scrolls
	int left, width, top, height;                 // what is seen
	int right, down;                              // the place in the map of what is at 0, but for the scroll to the right
	bool turnX, turnY, isLines, solid, has[K056832_PAGES];  // (solid: its dots of 0 are seen too)
	struct K056832Row {
		int32_t key;                              // the row of tiles that is in here, or -1
		uint64_t known;
		struct K056832Known {
			const uint8_t* dots;
			uint16_t color;
			uint8_t kind, turnX, turnY;
			bool blank;                           // all its dots are clear
		} cells[64];
	} row[2];
};
void k056832Begin(struct K056832Reader* r, const struct K056832* k, const struct K056832Wiring* w, const struct KonamiPicture* p, unsigned layer);
// The colors' numbers of what is seen of a line, ARC_CLEAR where nothing is; and each dot's kind, if anybody wants it.
// False: nothing is, and the dots aren't written
bool k056832Line(struct K056832Reader* r, int y, uint16_t* dots, uint8_t* kinds);

// All of a map, or its tiles of some kinds (a bit each), and their dots of 0 as well if K056832_SOLID is with them. Mixed: what is beneath shines
// through (KONAMI_MIXED).
enum { K056832_ALL = 0xFF, K056832_SOLID = 0x100 };
void k056832Draw(const struct K056832* k, const struct K056832Wiring* w, struct KonamiPicture* p, unsigned layer, unsigned kinds, uint8_t mark);
void k056832DrawMixed(const struct K056832* k, const struct K056832Wiring* w, struct KonamiPicture* p, unsigned layer, unsigned kinds, uint8_t mark);

#endif
