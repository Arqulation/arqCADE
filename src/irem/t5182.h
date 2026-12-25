/* Copyright (c) Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/t5182.cpp (BSD-3-Clause). */

// The sound of Seibu's boards from 1986 on that have Toshiba's T5182: a Z80 in one case with its program, 2 KiB of RAM, and what decodes its addresses.
// Beside it are a ROM with the music, a YM2151, the coins, and 256 bytes of RAM that it shares with the main processor. Times are the board's own ticks
// from the frame's start.

#ifndef ARQCADE_IREM_T5182_H
#define ARQCADE_IREM_T5182_H

#include "../board.h"

bool t5182Load(uint32_t hertz, uint32_t base, double level);  // base: the board's ticks in a second; false where its program or the music is missing
void t5182Power(void);
void t5182To(uint64_t ticks);
void t5182Ask(uint64_t ticks);              // the main processor asks for its attention
void t5182Hold(uint64_t ticks, bool held);  // and says that it is at the shared RAM
bool t5182Busy(uint64_t ticks);             // the T5182 is there
uint8_t t5182Read(uint64_t ticks, unsigned at);
void t5182Write(uint64_t ticks, unsigned at, uint8_t data);
void t5182Frame(uint32_t length);           // to the frame's end; its sound goes out

#endif
