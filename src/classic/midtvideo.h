/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midtunit_v.cpp (BSD-3-Clause). */

// The picture of Midway's T, W and X units: the chip that draws takes dots of 1 to 8 bits out of its ROM, packed without gaps, can make an object smaller
// or larger, and knows rows whose first byte says how many dots at both their ends are left out. It keeps to a window on the screen. The processor sees
// the video RAM's dots by two, either their colors or their palettes.

#ifndef ARQCADE_MIDTVIDEO_H
#define ARQCADE_MIDTVIDEO_H

#include "midunit.h"

enum { MID_T_COMMAND = 1 };              // the register that starts it
struct MidTVideo {                       // a state part of its own
	uint8_t upper;                       // the half of a dot's word that is seen: its palette
	uint8_t bank;                        // of the ROM, of 8 MiB
	uint16_t control;                    // the word that chose them, on the W unit
	uint8_t spare[4];
};
extern struct MidTVideo midTVideo;

bool midTVideoLoad(bool isLarge, char* problem, size_t size);  // isLarge: the ROM is more than 4 MiB; sets midBus's rowRead and rowWrite too
void midTVideoPower(void);
uint16_t midTHalfRead(uint32_t at, bool upper);
void midTHalfWrite(uint32_t at, uint16_t data, bool upper);
uint16_t midTVideoRead(uint32_t at);   // the half that midTVideo.upper says
void midTVideoWrite(uint32_t at, uint16_t data);
uint16_t midTRomRead(uint32_t byte);     // from a byte on, whatever the bank
void midTBlitWrite(unsigned n, uint16_t data);
uint16_t midTBlitRead(unsigned n);
void midTLineDraw(const struct Arc34010Line* line, uint16_t* colors);

#endif
