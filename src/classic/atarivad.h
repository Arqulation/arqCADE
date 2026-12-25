/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarivad.cpp (BSD-3-Clause). */

// The video controller of Atari's 68000 boards of 1990 to 1992 (VAD). It keeps the scrolls of two maps and of the motion objects, which it takes from
// the board's video memory where the picture begins and, if the program wants it, at every line; it asks for an interrupt at a line; and it stores the
// second half of a map's cell (its color) by itself when the program writes the first one.

#ifndef ARQCADE_ATARIVAD_H
#define ARQCADE_ATARIVAD_H

#include "atarigen.h"

enum { VAD_REGISTERS = 0x20, VAD_ENDS = 0x1C };
struct AtariVadWiring {
	const uint16_t* ends;                     // the VAD_ENDS words that go into its registers where the picture begins, but for zeros
	const uint16_t* letters;                  // the map of letters, whose columns 48 to 63 have two words for every line; or NULL
	uint8_t first, second;                    // how much further to the left the maps stand than their scrolls say
};
struct AtariVad {                             // part of a board's state
	int64_t asking;                           // when it asks for an interrupt
	uint16_t registers[VAD_REGISTERS];
	uint16_t x[2], y[2], objectsX, objectsY;  // the scrolls as they are given: of the first map, of the second and of the objects
	int16_t row;                              // the line whose words it looks at next
	uint16_t spare;
};

void atariVadPower(struct AtariVad* v);
void atariVadLoaded(struct AtariVad* v);
uint16_t atariVadRead(const struct AtariVad* v, uint32_t at);
void atariVadWrite(struct AtariVad* v, uint32_t at, uint16_t data, uint16_t mask);
void atariVadLine(struct AtariVad* v, const struct AtariVadWiring* w, int line);  // each line begins
void atariVadAsked(struct AtariVad* v);        // that time has come
void atariVadFrame(struct AtariVad* v, int64_t frame);
// How far a map stands to the left: 0 the first one, 1 the second
int atariVadLeft(const struct AtariVad* v, const struct AtariVadWiring* w, unsigned map);
// A map's cell is written; the color that goes with it: the first map's in the low byte, the second one's (and that of boards with one map) in the high one
void atariVadCell(const struct AtariVad* v, uint16_t* cell, uint16_t* color, bool isHigh, uint16_t data, uint16_t mask);

#endif
