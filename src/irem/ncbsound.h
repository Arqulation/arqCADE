/* Copyright (c) Carlos A. Lozano
 * Copyright (c) Luca Elia, Olivier Galibert
 * Copyright (c) David Haywood, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/terracre.cpp, galivan.cpp and armedf.cpp (BSD-3-Clause). */

// The sound of Nichibutsu's boards from 1985 on: a Z80, a YM3526, a YM3812 or a YM2203, and two DACs of eight resistors, to which the Z80 gives its samples
// itself, as a timer interrupts it 7,812.5 times a second. Each of them has an amplifier with a low-pass around it. What the main processor says is
// doubled, with a 1 below it, and waits in a latch until the Z80 empties that.

#ifndef ARQCADE_IREM_NCBSOUND_H
#define ARQCADE_IREM_NCBSOUND_H

#include "../board.h"

enum { NCB_SOUND_RATE = 62500 };
enum NcbFm { NCB_YM3526, NCB_YM2203, NCB_YM3812 };
struct NcbSoundWires {
	enum NcbFm chip;
	bool small;                // the DACs' low-passes have 10 kilohms, not 22
	double fm, dac[2];         // how loud each is
	uint16_t ram, ramEnd;      // the Z80's RAM
};
bool ncbSoundLoad(const struct NcbSoundWires* wires, uint32_t base);  // base: the board's ticks in a second
void ncbSoundPower(void);
void ncbSoundSend(uint64_t ticks, uint8_t data);
void ncbSoundFrame(uint32_t ticks);  // runs it to the frame's end, and fills arcSound

#endif
