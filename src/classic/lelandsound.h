/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound boards with an 80186 that Leland's games have from redlin2p on: converters of 8 bits, each with a volume and a clock of its own, which
// the program feeds from its ROM, two of them by DMA; on the later ones a converter of 10 bits, and on the last a YM2151 and a converter that reads
// its ROM by itself.

#ifndef ARQCADE_LELANDSOUND_H
#define ARQCADE_LELANDSOUND_H

#include "../board.h"

enum LelandSound { LELAND_NONE, LELAND_REDLINE, LELAND_THIRD, LELAND_ATAXX, LELAND_WSF };
enum { LELAND_PROGRAM = 0x100000 };

// program: its memory of 1 MiB; ext: the ROM of the converter that reads by itself, NULL for none. Times are in ticks of `base` a second.
void lelandSoundLoad(enum LelandSound kind, const uint8_t* program, const uint8_t* ext, size_t extSize, uint64_t base);
void lelandSoundPower(double mixRate);
void lelandSoundTo(uint64_t ticks);
// After it was brought there:
void lelandSoundControl(uint8_t data);  // its lines: bit 7 /RESET, 5 INT0, 4 /TEST, 3 INT1
void lelandSoundCommand(bool high, uint8_t data);
uint8_t lelandSoundAnswer(void);
void lelandSoundFrame(uint64_t ticks, int32_t* sums, unsigned samples);
extern uint8_t* const lelandSoundRam;
enum { LELAND_SOUND_RAM = 0x4000 };

#endif
