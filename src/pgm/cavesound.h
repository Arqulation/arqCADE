/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/cave.cpp (BSD-3-Clause). */

// The sound of the boards of cave.c that have no YMZ280B: one or two MSM6295s on the 68000's own bus; or a Z80 with a YM2203 or a YM2151 and
// one or two MSM6295s, which the 68000 gives words of 16 bits and which can give it bytes back.

#ifndef ARQCADE_CAVESOUND_H
#define ARQCADE_CAVESOUND_H

#include "board.h"

enum CaveSound {
	CAVE_YMZ280B,       // (not here)
	CAVE_MSM6295,       // one or two of them, whose ROMs are no larger than what they reach
	CAVE_NMK112,        // two with an NMK112
	CAVE_HOTDOGST, CAVE_MAZINGER, CAVE_METMQSTR, CAVE_PWRINST2, CAVE_SAILORMN,  // with a Z80, each with ports of its own
};
bool caveSoundLoad(enum CaveSound kind, uint32_t okiHertz, uint64_t ticksSecond);  // false when a memory is missing. okiHertz: CAVE_MSM6295's
void caveSoundPower(void);
void caveSoundReset(void);
void caveSoundLoaded(void);
double caveSoundRate(void);
// From the 68000, with the time in the board's ticks from the frame's start
void caveSoundCommand(uint64_t ticks, uint16_t data);
uint8_t caveSoundAnswer(uint64_t ticks);
uint16_t caveSoundFlags(uint64_t ticks);            // bit 0: a word can't be taken yet; bit 1: there is no byte to read
uint8_t caveSoundChipRead(uint64_t ticks, unsigned n);   // the MSM6295s on its own bus
void caveSoundChipWrite(uint64_t ticks, unsigned n, uint8_t data);
void caveSoundPart(uint64_t ticks, unsigned at, uint8_t data);  // and their NMK112
unsigned caveSoundFrame(uint64_t ticks, int32_t* sums);  // the frame ends: its pairs of samples, and how many

#endif
