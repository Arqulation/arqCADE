/* Copyright (c) Nicola Salmoria, Robert Hildinger
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/galaga_v.cpp, bosco.cpp, xevious.cpp, digdug.cpp and starfield_05xx.cpp (BSD-3-Clause). */

// The pictures of galaga's, bosco's, xevious' and digdug's boards (see galagavideo.c)

#ifndef ARQCADE_GALAGAVIDEO_H
#define ARQCADE_GALAGAVIDEO_H

#include "../tiles.h"

enum GalagaKind { KIND_GALAGA, KIND_BOSCO, KIND_XEVIOUS, KIND_DIGDUG };
enum { GALAGA_WIDTH = 288, GALAGA_HEIGHT = 224, GALAGA_LINE = 384, GALAGA_LINES = 264, GALAGA_BLANK = 40, GALAGA_FROM = 0x7800, GALAGA_RAM = 0x5800 };
struct GalagaVideo {                 // part of a board's state
	uint8_t ram[GALAGA_RAM];         // from 7800 on: the boards have theirs at different places of it
	uint16_t star;                   // where the star generator is in its cycle of 65,535
	int16_t skips;                   // the steps it makes before the picture's first line, and after its last
	uint16_t after;
	uint16_t scroll[4];              // xevious: the background's and the characters' across, then down; bosco: the radar's in the first and the third
	uint8_t stars, setA, setB;       // whether they are on, and which are
	uint8_t latch;                   // eight switches
	uint8_t flipped, bank, control, cleared;  // cleared: bosco's stars wait to be let go
	uint8_t radar[16];
	uint8_t spare[2];
};

bool galagaVideoLoad(enum GalagaKind kind, struct GalagaVideo* state, char* problem, size_t size);
void galagaVideoFree(void);
void galagaVideoColors(void);        // from the PROMs, once arcMameLike is known
void galagaVideoReset(void);
void galagaVideoBlankEnds(void);     // the star generator hears of its speed
void galagaVideoShow(void);          // the whole picture, at the blank
void galagaVideoLoaded(void);

#endif
