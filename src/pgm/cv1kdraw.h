/* Copyright (c) David Haywood, Luca Elia, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cave/cv1k_v.cpp, cv1k_v_in.ipp and cv1k_v_pixel.ipp (BSD-3-Clause). */

// The drawing chip of Cave's SH-3 boards, a program in an FPGA. It works through a list in the processor's memory: rectangles of dots that go from there to
// its own memory of 8,192 by 4,096 dots, and rectangles inside that memory that are drawn over others, mirrored, tinted or blended. The screen shows a part of
// the same memory. A dot is a word: five bits each of red, green and blue, and one that says whether it is drawn where a rectangle has holes.

#ifndef ARQCADE_CV1KDRAW_H
#define ARQCADE_CV1KDRAW_H

#include "board.h"

enum { CV1K_WIDE = 0x2000, CV1K_HIGH = 0x1000 };
struct Cv1kDraw {                 // part of a board's state
	uint32_t list;                // where its list is
	uint32_t scrollX, scrollY, clipX, clipY;
	uint32_t idle;                // how many bytes of the list, one after the other, had nothing to draw
};
struct Cv1kMemory {
	uint16_t* dots;               // CV1K_WIDE by CV1K_HIGH
	const uint32_t* ram;          // the processor's, as longwords in the host's order
	uint32_t ramSize;
};

// Works through the list. Returns the nanoseconds that this takes the chip.
int64_t cv1kDrawList(struct Cv1kDraw* d, const struct Cv1kMemory* m);

#endif
