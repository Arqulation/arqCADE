/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/ssv.cpp (BSD-3-Clause). */

// The second processor of jsk's board, a V810 that thinks out the moves: 384 KB of RAM, half a megabyte of ROM and a few latches to the V60

#ifndef ARQCADE_SSVSUB_H
#define ARQCADE_SSVSUB_H

#include <stddef.h>
#include <stdint.h>

enum { SSV_SUB_HERTZ = 25000000, SSV_SUB_ROM = 0x80000 };
void ssvSubLoad(const uint8_t* rom);  // SSV_SUB_ROM bytes. Registers its state
void ssvSubUnload(void);
void ssvSubPower(void);
void ssvSubReset(void);
void ssvSubTo(int64_t clock);
void ssvSubFrame(int64_t clocks);
uint16_t ssvSubRead(unsigned latch);  // for the V60, after ssvSubTo
void ssvSubWrite(unsigned latch, uint16_t data);

#endif
