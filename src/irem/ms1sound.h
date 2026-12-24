/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/megasys1.cpp (BSD-3-Clause). */

// The sound of Jaleco's Mega System 1: a 68000 with a YM2151 and two MSM6295s, on some copies with a YM2203 and other chips for the samples; a Z80 with a
// YM2203 on the first board, and one MSM6295 that the main processor has on the last. Times are the board's own ticks from the frame's start. (As one
// 68000 can't run from inside another's bus, the main one stops first, and the board calls these functions between its instructions.)

#ifndef ARQCADE_IREM_MS1SOUND_H
#define ARQCADE_IREM_MS1SOUND_H

#include "../board.h"

enum Ms1Voices {
	MS1_FULL,      // the 68000 with a YM2151 and two MSM6295s
	MS1_CROSSED,   // the same, and its two latches are at both of their addresses (Systems B and C)
	MS1_SLOW,      // the same with half of the MSM6295s' clock
	MS1_ONE,       // a copy's: a YM2203, one MSM6295
	MS1_NIBBLES,   // a copy's: a YM2203, and a Z80 that hands two MSM5205s their samples nibble by nibble
	MS1_Z80,       // a Z80 with a YM2203
	MS1_ALONE,     // an MSM6295 on the main processor's bus
	MS1_NONE,
};
// base: the board's ticks in a second. silent: what the programs read of the MSM6295s' voices is always that none plays
bool ms1SoundLoad(enum Ms1Voices which, uint32_t base, bool silent);
void ms1SoundPower(void);
void ms1SoundTo(uint64_t ticks);
void ms1SoundSend(uint16_t data, int level);   // the main processor's word, and the interrupt that it brings
void ms1SoundHold(bool held);                  // the reset of all of them
uint16_t ms1SoundAnswer(void);
uint8_t ms1SoundVoices(uint64_t ticks);        // MS1_ALONE: its status, a command, and the bank of its upper samples
void ms1SoundCommand(uint64_t ticks, uint8_t data);
void ms1SoundBank(uint64_t ticks, unsigned bank);
void ms1SoundFrame(uint32_t length);           // to the frame's end; its sound goes out

#endif
