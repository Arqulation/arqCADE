/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/itech32_v.cpp (BSD-3-Clause). */

// IT42, Incredible Technologies' picture generator: it copies pictures out of its own ROMs into one or two planes of 512 x 1024 dots, plain or packed,
// turned, scaled, slanted and cut off, and shows a part of them. Its registers also hold the picture's shape and two interrupts.

#ifndef ARQCADE_ITECH_IT42_H
#define ARQCADE_ITECH_IT42_H

#include <stdbool.h>
#include <stdint.h>

enum { IT42_WIDTH = 512, IT42_ROWS = 1024, IT42_REGISTERS = 64 };
enum It42Register {
	IT42_STATUS, IT42_ACKNOWLEDGE, IT42_DATA, IT42_FLAGS, IT42_COMMAND, IT42_ENABLE, IT42_HEIGHT, IT42_ACROSS, IT42_FROM, IT42_X, IT42_Y,
	IT42_FROM_DOWN, IT42_FROM_ACROSS, IT42_TO_ACROSS, IT42_TO_DOWN, IT42_SLOPE, IT42_SLANT,
	IT42_LEFT = 0x12, IT42_RIGHT, IT42_TOP, IT42_BOTTOM, IT42_LINE, IT42_FROM_HIGH,
	IT42_LINES = 0x19, IT42_BLANK = 0x1B, IT42_BLANK_END, IT42_DOTS, IT42_ACROSS_BLANK = 0x1F, IT42_ACROSS_BLANK_END,
	IT42_SHOW_Y = 0x22, IT42_SHOW_Y_2, IT42_SCROLL_Y_2, IT42_SHOW_X = 0x26, IT42_SHOW_X_2, IT42_SCROLL_X_2
};
enum { IT42_ASKS_LINE = 0x04, IT42_ASKS_DONE = 0x40 };       // interrupts
struct It42 {                                                // part of a board's state
	uint16_t registers[IT42_REGISTERS];
	uint32_t bank;                                           // what lies above the 24 bits of the ROMs' address
	uint16_t color[2];                                       // the upper byte of what is written into each plane,
	uint8_t enabled[2];                                      // and whether it is
	uint8_t spare[2];
	uint16_t left, rows, x, y;                               // the program writes a picture itself: what is left of it, and where it is
	uint16_t plane[2][IT42_WIDTH * (IT42_ROWS + 1)];         // the last row is what lies behind the memory
};
struct It42Wiring {
	const uint8_t* pictures;
	uint32_t size;
	uint8_t planes;
	uint16_t rows;                                           // 512 or 1024
};

void it42Power(struct It42* v, const struct It42Wiring* w);
uint16_t it42Read(const struct It42* v, unsigned at);
void it42Write(struct It42* v, const struct It42Wiring* w, unsigned at, uint16_t data, uint16_t mask);
static inline uint8_t it42Asks(const struct It42* v) {
	return (uint8_t) (v->registers[IT42_ACKNOWLEDGE] & v->registers[IT42_ENABLE] & (IT42_ASKS_LINE | IT42_ASKS_DONE));
}
bool it42Shaped(const struct It42* v);                       // the picture's shape makes sense
void it42Line(const struct It42* v, const struct It42Wiring* w, unsigned line, uint16_t* dots, unsigned width);
void it42Loaded(struct It42* v);

#endif
