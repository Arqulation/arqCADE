/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/inder_vid.cpp (BSD-3-Clause). */

// The picture board that Inder, Dinamic and TCH had: a TMS34010 with half a megabyte of video memory and as much of its own, behind a RAMDAC.
// A 68000 has it for its picture, sees it through the host's port and is asked for an interrupt through it. There is one at a time.

#ifndef ARQCADE_INDERVID_H
#define ARQCADE_INDERVID_H

#include "../cpu34010.h"

enum { INDER_VRAM = 0x40000, INDER_RAM = 0x40000, INDER_HERTZ = 40000000, INDER_WIDTH = 338, INDER_HEIGHT = 246 };  // words of memory; its crystal; the usual picture
struct InderVideo {            // part of a board's state
	struct Arc34010 cpu;
	struct Arc34010Screen screen;
	struct ArcClock clock;
	uint16_t vram[INDER_VRAM], ram[INDER_RAM];
	uint8_t shades[4][256];    // red, green, blue
	uint8_t index[2], part[2]; // the RAMDAC's places for writing and for reading
	uint8_t full;              // the shift registers hold a row that has not been written yet
	uint8_t spare[3];
};

void inderVideoWire(struct InderVideo* state, unsigned base, unsigned percent, unsigned bits, void (*ask)(bool high));  // the board's ticks a second, a
                                                                                                                       // multiple of 10,000,000; the
                                                                                                                       // chip's speed; bits a dot
void inderVideoPower(void);
void inderVideoTo(int64_t ticks);
uint16_t inderVideoRead(int64_t ticks, unsigned n);                                   // the host's port, a word: 0 to 3
void inderVideoWrite(int64_t ticks, unsigned n, uint16_t data, uint16_t mask);
int64_t inderVideoFrame(void (*runTo)(int64_t ticks));                                // a picture from blank to blank: gives its length, by which
                                                                                      // everything's time has then to be taken back
void inderVideoLoaded(void);

#endif
