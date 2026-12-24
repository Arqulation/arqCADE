/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The graphics ROMs of Irem's 16-bit boards: a quarter of them for each bit of a dot's number, the highest bit in the last

#ifndef ARQCADE_IREM_PLANES_H
#define ARQCADE_IREM_PLANES_H

#include "../tiles.h"

enum IremPlanes {
	IREM_TILES,           // 8 by 8 dots, eight to a byte
	IREM_BODIES,          // 16 by 16: the left half's sixteen lines, then the right half's
	IREM_BODIES_LINES,    // line by line, from ROMs of 16 bits
	IREM_BODIES_SWAPPED,  // the same with the bytes the other way round
};
bool iremPlanes(struct ArcTiles* to, const char* tag, enum IremPlanes how);

#endif
