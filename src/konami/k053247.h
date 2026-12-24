/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053246_k053247_k055673.cpp and .h (BSD-3-Clause). */

// Konami's 053246 and 053247: 256 sprites of 1 x 1 to 8 x 8 blocks of 16 x 16 dots, each drawn around its center at a size of its own in both
// directions, with halves that may mirror each other, and a depth of 8 bits.

#ifndef ARQCADE_K053247_H
#define ARQCADE_K053247_H

#include "k053245.h"

enum { K053247_SPRITES = 256, K053247_WORDS = 8 };

struct K053247 {                                  // part of a board's state
	uint16_t ram[K053247_SPRITES * K053247_WORDS];
	uint16_t options[8];                          // the 053247's own registers, where a board can write them
	uint8_t registers[8];                         // the 053246's
	uint8_t romRead;                              // its pin OBJCHA: the processor reads the ROMs
	uint8_t spare[7];
};
struct K053247Cell {
	struct K05324Cell is;
	uint8_t shadow;                               // 0 for none, 1 to 3 for the board's shadows and lights: the highest dots are one
	bool all;                                     // every dot is a shadow
};
struct K053247Wiring {
	struct ArcTiles tiles;
	const uint8_t* rom;
	uint32_t size;
	int right, up;                                // how far the board's timing moves the sprites:
	bool early;                                   // before they go around at the plane's edges, or after
	int ignored;                                  // a depth whose sprites aren't seen, or -1
	bool lights;                                  // the shadows 2 and 3 differ from the first
	bool three;                                   // or all three do: KONAMI_SHADES
	uint16_t lineWidth;                           // of the whole picture with its blanking, for boards that draw it at twice the width
	const uint16_t* list;                         // the sprites to draw, if they aren't those in its RAM
	void (*cell)(struct K053247Cell* c);
};

bool k053247Load(struct K053247Wiring* w, const char* tag);
void k053247Free(struct K053247Wiring* w);
void k053247Power(struct K053247* k);
uint8_t k053246Read(const struct K053247* k, const struct K053247Wiring* w, unsigned n);  // the ROMs
static inline void k053246Write(struct K053247* k, unsigned n, uint8_t data) {
	k->registers[n & 7] = data;
}
static inline bool k053246Takes(const struct K053247* k) {  // it copies the board's list at the blank
	return k->registers[5] & 0x10;
}
void k053247Draw(const struct K053247* k, const struct K053247Wiring* w, struct KonamiPicture* p);

// The blocks of a sprite, whose words in the list are `s` and whose tiles are `code`'s: how many, row by row
struct K053247Block {
	const uint8_t* dots;                          // 16 x 16
	int x, y, width, height;                      // in the picture
	bool turnX, turnY;
};
unsigned k053247Blocks(const struct K053247* k, const struct K053247Wiring* w, const uint16_t* s, uint32_t code, struct K053247Block blocks[64]);

#endif
