/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0150rod.cpp (BSD-3-Clause). */

// Taito's TC0150ROD: two roads, each a line of its ROM for every line of the picture, with edges and a body that have colors and
// priorities of their own.

#ifndef ARQCADE_TC0150ROD_H
#define ARQCADE_TC0150ROD_H

#include <stdbool.h>
#include <stdint.h>

enum { TC0150_RAM = 0x2000, TC0150_WIDTH = 320 };
struct Tc0150Rom {
	const uint8_t* dots;
	uint32_t size;       // a power of two
	uint16_t colors;     // where its colors start, in 16s
	int8_t y;
	bool early;          // its four colors start at 1, not 4, and its clear one is the last of them
	bool always;         // the second road is there whatever its register says
	bool clear;          // a body's dots that are 0 show what is behind both roads
};
// Draws a line of both over `line`, and sets bit 1 in `over`, or bit 2 on the lines below the one its register names.
void tc0150Line(const uint16_t* ram, const struct Tc0150Rom* rom, int y, uint16_t* line, uint8_t* over);

#endif
