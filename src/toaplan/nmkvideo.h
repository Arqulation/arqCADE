/* Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, David Haywood, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp, nmk16_v.cpp and nmk16spr.cpp (BSD-3-Clause). */

// The picture of NMK's 16-bit boards and their copies: up to two maps of 16 by 16 dot tiles, sprites that are blocks of up to 16 by 16 such tiles, and a
// map of 8 by 8 dot characters in front. What the sprites' chip shows is a copy of its list, made in the blank, of the blank before.

#ifndef ARQCADE_NMKVIDEO_H
#define ARQCADE_NMKVIDEO_H

#include "../board.h"

enum { NMK_LINES = 240, NMK_WIDEST = 384 };  // at most
enum { NMK_LIST = 0x800, NMK_BACK = 0x8000, NMK_SECOND = 0x2000, NMK_TEXT = 0x800, NMK_COLORS = 0x800, NMK_ROWS = 0x800 };  // words
enum NmkFlips { NMK_NEVER, NMK_BOTH, NMK_ACROSS };         // which way sprites can be turned
enum NmkBack { NMK_TILES, NMK_CHARACTERS, NMK_BYTES };     // what the first map is of: 16 by 16 dots; 8 by 8 dots; 16 by 16 dots of eight bits
struct NmkCells {
	const uint8_t* data;             // 8 by 8 dots of four bits in 32 bytes each
	uint32_t count;
};
struct NmkWiring {                   // the board fills in the first part, nmkPictureLoad the second
	uint16_t width;                  // 256, 320 or 384 dots
	uint8_t lines, top;              // how many are seen, and the number of the first of them
	uint8_t shift;                   // dots that the maps and sprites are off to the right, behind what is at the other end of them
	enum NmkBack back;
	enum NmkFlips flips;
	bool second;                     // the second map is there: on top of the first
	bool fixed;                      // the first map is in a ROM
	bool rows;                       // every line of the first map has its own place across and down
	bool text;
	bool wide;                       // positions of sprites have ten bits
	bool once;                       // the list shown is the last copy
	uint8_t bankBits;                // the bits of a tile's number that aren't in the map: from this one on
	uint8_t spriteColors;            // the mask of their color's number
	uint16_t backBase, secondBase, spriteBase, textBase;  // colors
	uint8_t textColumns;             // 32 or 64
	uint32_t clocks;                 // that the sprites' chip has for a list

	struct NmkCells characters, tiles, others, sprites;
	const uint16_t* map;             // that ROM
	uint32_t mapSize;                // in words
};
struct NmkPicture {                  // part of a board's state
	uint16_t back[NMK_BACK], second[NMK_SECOND], text[NMK_TEXT], color[NMK_COLORS], rows[NMK_ROWS];
	uint16_t list[2][NMK_LIST];      // the sprites' as they were at the last blank and at the one before
	uint16_t across[2], down[2];     // where each map is seen from
	uint16_t textAcross, textDown;
	uint8_t bank, part, fixedBank;   // of the tiles; of the first map's memory; of its ROM
	uint8_t turnX, turnY;            // the picture is turned
	uint8_t spare[3];
};

bool nmkPictureLoad(struct NmkWiring* w);
void nmkCopy(struct NmkPicture* p, const uint16_t* list);          // the sprites' list, in the blank
void nmkSprites(const struct NmkPicture* p, const struct NmkWiring* w);  // drawn for the next picture
void nmkLine(const struct NmkPicture* p, const struct NmkWiring* w, unsigned y);  // one of the picture's lines, from 0 on
void nmkColor(const struct NmkPicture* p, unsigned n);             // a color has changed
void nmkColors(const struct NmkPicture* p);                        // all of them

#endif
