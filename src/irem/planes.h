/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the pictures of Irem's 16-bit boards have in common

#ifndef ARQCADE_IREM_PLANES_H
#define ARQCADE_IREM_PLANES_H

#include "../tiles.h"

// The graphics ROMs: a quarter of them for each bit of a dot's number, the highest bit in the last
enum IremPlanes {
	IREM_TILES,           // 8 by 8 dots, eight to a byte
	IREM_BODIES,          // 16 by 16: the left half's sixteen lines, then the right half's
	IREM_BODIES_LINES,    // line by line, from ROMs of 16 bits
	IREM_BODIES_SWAPPED,  // the same with the bytes the other way round
};
bool iremPlanes(struct ArcTiles* to, const char* tag, enum IremPlanes how);

// To turn the picture round, a board takes 511 less its counts of dots and lines, for the maps and for the line that interrupts. So the lines
// (128 to 383, or less at both ends) and the dots of the picture stay the same ones, but the line that interrupts is met from the other side,
// and what a map comes too late by one way round, and what it does the other way, are 7 together. rtype2's, hharry's, majtitle's, poundfor's
// and gunforce's programs have both numbers for each map, and one more for the line that interrupts.
// The dot of a map that isn't scrolled, at the left edge of the picture (as it is when it's held the right way round)
static inline unsigned iremDot(bool turned, int left, int width, int late) {
	return (unsigned) (turned ? 512 - left - width - (7 - late) : left - late);
}

#endif
