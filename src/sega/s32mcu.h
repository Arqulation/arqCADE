/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas32.cpp and segas32_m.cpp (BSD-3-Clause). */

// The protection board of some System 32 sets: a V25 whose program is encrypted, and RAM that it shares with the V60

#ifndef ARQCADE_S32MCU_H
#define ARQCADE_S32MCU_H

#include <stdbool.h>
#include <stdint.h>

enum { S32_MCU_HERTZ = 10000000, S32_MCU_SHARED = 0x800 };
enum S32McuKey { S32_MCU_NONE, S32_MCU_GA2, S32_MCU_ARF };  // which processor it is, by the first set it's in

extern uint8_t s32McuShared[S32_MCU_SHARED];

bool s32McuLoad(uint8_t* rom, uint32_t size, enum S32McuKey);  // (it puts the program's bytes in order) and it adds its state's parts
void s32McuPower(void);
void s32McuRun(int64_t clock);
void s32McuFrame(int64_t clocks);  // that many are past

#endif
