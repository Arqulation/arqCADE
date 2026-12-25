/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What Orca's boards have in common: the order of the dots in their ROMs, and colors out of pairs of PROMs.

#ifndef ARQCADE_ORCA_ORCA_H
#define ARQCADE_ORCA_ORCA_H

#include "../tiles.h"

// The numbers of dots in a line and of lines in a picture, blank included, which the counters of their video boards give
enum { ORCA_DOTS = 396, ORCA_LINES = 256 };
enum { ORCA_HERTZ_12 = 6000000, ORCA_HERTZ_18 = 6144000 };  // dots a second, on boards with a crystal of 12 MHz, and with one of 18.432 MHz

// Tiles of two bits a dot. apart: how many bytes lie between those with a dot's higher bit and those with its lower one, or 0 where both are in one
// byte, four dots to each. turned: it is the lower bit that comes first. count 0: all that there are from there on.
bool orcaTiles(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t count, unsigned width, unsigned height, uint32_t apart, bool turned);
// 256 colors out of two PROMs of four bits: the first has red's three and the lowest of green, the second green's others and the two of blue. They
// become the board's first.
bool orcaColors(void);
// 256 colors out of three PROMs of four bits that follow each other, for red, green and blue, whose lines go through resistors of 2.2 k, 1 k, 470 and 220
// ohms (MAME's levels for them)
void orcaColors444(const uint8_t* proms);

// Which colors the dots of a tile have, by the number of its set of four; and of a sprite, whose dots of number 0 aren't drawn
enum { ORCA_SETS = 64 };
extern uint16_t orcaPens[ORCA_SETS][4], orcaSpritePens[ORCA_SETS][4];
void orcaPensSet(void);

#endif
