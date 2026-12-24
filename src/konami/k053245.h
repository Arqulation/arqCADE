/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053244_k053245.cpp (BSD-3-Clause). */

// Konami's 053244 and 053245: 128 sprites of 1 x 1 to 8 x 8 blocks of 16 x 16 dots, each drawn around its center at a size of its own in both
// directions, larger or smaller, and with one half as the other's mirror image if it likes. Each has a place in the order from back to front.

#ifndef ARQCADE_K053245_H
#define ARQCADE_K053245_H

#include "picture.h"

enum { K053245_RAM = 0x800, K053244_REGISTERS = 16 };

struct K053245 {                                 // part of a board's state
	uint8_t ram[K053245_RAM], shown[K053245_RAM];  // big-endian words
	uint8_t registers[K053244_REGISTERS];
};
struct K05324Cell {
	uint32_t code;
	uint32_t color;                              // in: the sprite's word for it; out: the color, 16 dots' worth
	uint32_t under;                              // the layers that hide it
};
struct K053245Wiring {
	struct ArcTiles tiles;
	const uint8_t* rom;
	uint32_t size;
	uint8_t last;                                // the highest number of a dot, which may be a shadow
	uint32_t bank;                               // of 512 KB, for reading the ROMs
	int right, up;                               // how far the board's timing moves the sprites
	int ignored;                                 // a place in the order whose sprites aren't seen, or -1
	bool far;                                    // shadows fall on the sprites behind too
	void (*cell)(struct K05324Cell* c);
};

bool k053245Load(struct K053245Wiring* w, const char* tag, const struct ArcLayout* layout);  // NULL for the usual order of the dots
void k053245Free(struct K053245Wiring* w);
void k053245Power(struct K053245* k);
uint8_t k053244Read(struct K053245* k, const struct K053245Wiring* w, unsigned n);  // the registers
void k053244Write(struct K053245* k, unsigned n, uint8_t data);
void k053245Draw(const struct K053245* k, const struct K053245Wiring* w, struct KonamiPicture* p);
void k053245Words(const struct K053245* k, uint16_t words[K053245_RAM / 2]);  // its memory in the host's words, as a comparison with MAME wants them

// The drawing that the 053247 shares: where a block's edges are, 65,536 being its full size
static inline int k05324Edge(int32_t zoom, int n) {
	return (zoom * n + (1 << 11)) >> 12;
}

#endif
