/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarirle.cpp (BSD-3-Clause). */

// Atari's objects of 1990 on: each is a picture of any size, packed as runs of dots of one color, that the board shrinks and enlarges. It draws all of them
// into one of two pictures when the program tells it to, while the other one is seen.

#ifndef ARQCADE_ATARIRLE_H
#define ARQCADE_ATARIRLE_H

#include "atarigen.h"

enum { ATARI_RLE_WORDS = 8, ATARI_RLE_OBJECTS = 256, ATARI_RLE_WIDTH = 336, ATARI_RLE_HEIGHT = 240, ATARI_RLE_DOTS = ATARI_RLE_WIDTH * ATARI_RLE_HEIGHT };
enum AtariRleCommand { ATARI_RLE_NOTHING, ATARI_RLE_DRAW, ATARI_RLE_SUM };

struct AtariRleWiring {
	int16_t left, right;                     // the first and the last column of the screen that they are seen in
	uint16_t colors;                         // the first color
	// The bits of an object's eight words: which picture, its colors, its place, its size (1000 is its own), whether it is turned round, and when it is
	// drawn: 1 first, FF last, 0 not at all
	uint16_t picture[ATARI_RLE_WORDS], color[ATARI_RLE_WORDS], x[ATARI_RLE_WORDS], y[ATARI_RLE_WORDS], size[ATARI_RLE_WORDS], flipX[ATARI_RLE_WORDS];
	uint16_t order[ATARI_RLE_WORDS], priority[ATARI_RLE_WORDS];  // (the priority goes above the color's 12 bits)
	uint16_t effect[ATARI_RLE_WORDS];        // it is drawn into another picture, in `effects`
	uint16_t (*effects)[ATARI_RLE_DOTS];     // two of them, part of the machine's state; or NULL
};

struct AtariRle {                            // part of a machine's state
	uint16_t dots[2][ATARI_RLE_DOTS];        // 0: nothing there
	int32_t erased;                          // up to which line the picture that is seen has been cleared, without it
	uint8_t control, command, spare[2];
};

bool atariRleLoad(struct AtariRle* r, const struct AtariRleWiring* w, const char* tag, uint16_t* list);  // list: the objects' words
void atariRleUnload(void);
void atariRlePower(void);
void atariRleLoaded(void);
void atariRleCommand(enum AtariRleCommand command);
void atariRleControl(uint8_t data);
void atariRleBlank(void);                    // the picture ends
const uint16_t* atariRleDots(void);          // the picture that is seen
const uint16_t* atariRleEffects(void);

#endif
