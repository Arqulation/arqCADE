/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/k051316.cpp (BSD-3-Clause). */

// Konami's 051316: a map of 32 x 32 tiles of 16 x 16 dots that is turned, made larger or smaller, and leaned over: it adds up two steps of each
// of the map's coordinates, one for each dot and one for each line.

#ifndef ARQCADE_K051316_H
#define ARQCADE_K051316_H

#include "picture.h"

enum { K051316_RAM = 0x800, K051316_REGISTERS = 16 };

struct K051316 {                     // part of a board's state
	uint8_t ram[K051316_RAM];        // codes, then colors
	uint8_t registers[K051316_REGISTERS];
	uint8_t endless;                 // what lies beyond the map's edges is the map again
	uint8_t spare[7];
};
struct K051316Cell {
	uint32_t code;
	uint32_t color;                  // in: its byte; out: the color, in as many dots' worth as there are bits
};
struct K051316Wiring {
	struct ArcTiles tiles;
	const uint8_t* rom;
	uint32_t size;
	uint8_t bits;                    // of a dot: 4, 7 or 8
	uint8_t halves;                  // dots with all of these bits belong to the front half, the others to the back one; 0 for no halves
	int right, down;                 // how far the board's timing moves it
	void (*cell)(struct K051316Cell* c);
};

bool k051316Load(struct K051316Wiring* w, const char* tag);  // after bits are set
void k051316Free(struct K051316Wiring* w);
void k051316Power(struct K051316* k);
uint8_t k051316RomRead(const struct K051316* k, const struct K051316Wiring* w, unsigned n);
static inline void k051316Write(struct K051316* k, unsigned n, uint8_t data) {
	k->registers[n & (K051316_REGISTERS - 1)] = data;
}
enum K051316Part { K051316_SEEN, K051316_FRONT, K051316_BACK, K051316_ALL };  // all but dots of 0, the half with the bits, the one without, everything
void k051316Draw(const struct K051316* k, const struct K051316Wiring* w, struct KonamiPicture* p, enum K051316Part part, uint8_t mark);

#endif
