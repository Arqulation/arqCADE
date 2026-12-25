/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/nb1414m4.cpp (LGPL-2.1-or-later). */

// Nichibutsu's 1414M4, which writes a board's texts by itself: into the map of letters, out of a ROM of its own, as the first 18 bytes of that map say:
// which text, the credits, the scores and the switches for the test's screens, and where the board's front map is. What is inside nobody has seen.

#ifndef ARQCADE_IREM_NB1414_H
#define ARQCADE_IREM_NB1414_H

#include "../board.h"

enum { NB1414_ASKS = 0x12, NB1414_LETTERS = 0x400 };  // the bytes for the chip; the letters, whose looks come after them
struct Nb1414 {                  // part of a board's state
	uint32_t when;               // the frame in which the screen was last changed
	uint16_t last;               // by which command
	uint8_t playing;             // a game runs: nothing about coins
	uint8_t spare;
	uint16_t x, y;               // the front map's place, as last read
};

void nb1414Power(struct Nb1414* c);
// Does what the map's first two bytes say. frame: the pictures shown so far. map: the letters and their looks, of so many bytes. rom: 16 KiB
void nb1414Run(struct Nb1414* c, uint8_t* map, unsigned size, const uint8_t* rom, uint32_t frame);
void nb1414Loaded(struct Nb1414* c);

#endif
