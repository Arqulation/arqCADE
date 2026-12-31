/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp (BSD-3-Clause). */

// The sound side of the boards in seta.c: the X1-010 on the 68000's bus, or on a Z80's with a YM3438 beside it (utoukond), an MSM6295 on one or the
// other (triplfun, wiggie), a Z80 with a YM2151 (thunderlbl, blockcarb), or with a YM3812 (crazyfgt). Times are the board's ticks from the frame's start.

#ifndef ARQCADE_SETASOUND_H
#define ARQCADE_SETASOUND_H

#include "setamachines.h"

#include <stdbool.h>
#include <stdint.h>

enum { SETA_LINES_ALL = 256, SETA_TICKS_LINE = 10000, SETA_TICKS = SETA_LINES_ALL * SETA_TICKS_LINE };  // of a picture

bool setaSoundLoad(const struct SetaMachine* m, uint64_t base);  // base: ticks a second. False if a ROM is missing
void setaSoundPower(void);
void setaSoundReset(void);
void setaSoundRun(uint64_t ticks);                               // the Z80, on a board with one
// The X1-010 on a bus of 16 bits, by the word, and its bank of samples
uint16_t setaSoundRead(unsigned word, uint64_t ticks);
void setaSoundWrite(unsigned word, uint16_t data, uint16_t mask, uint64_t ticks);
void setaSoundBank(uint8_t bank, uint64_t ticks);
uint8_t setaOkiRead(uint64_t ticks);
void setaOkiWrite(uint8_t data, uint64_t ticks);
void setaVoicesBank(unsigned bank, uint64_t ticks);              // of the MSM6295's upper half
void setaOplWrite(unsigned port, uint8_t data, uint64_t ticks);
bool setaOplIrq(uint64_t ticks);
uint64_t setaOplNext(void);                                      // when its line may change next, or UINT64_MAX
void setaLatchWrite(uint8_t data, uint64_t ticks);               // for the Z80, after setaSoundRun
void setaSoundFrame(void);                                       // the frame is over: its sound goes out

#endif
