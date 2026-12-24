/* Copyright (c) Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/toki.cpp (BSD-3-Clause). */

// The sound of the copies tokib and jujub: a Z80 with 2 KiB of RAM, a YM3812, and an MSM5205 whose clock asks the Z80 for a byte every second time.
// Times are the board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_DATSU_H
#define ARQCADE_IREM_DATSU_H

#include "../board.h"

bool datsuLoad(uint32_t base);  // base: the board's ticks in a second; false if its program is missing
void datsuPower(void);
void datsuTo(uint64_t ticks);
void datsuSend(uint64_t ticks, uint8_t data);
void datsuFrame(uint32_t length);  // to the frame's end; its sound goes out

#endif
