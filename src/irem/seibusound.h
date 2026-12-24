/* Copyright (c) Bryan McPhail, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/seibusound.cpp (BSD-3-Clause). */

// The sound of Seibu's boards from 1987 on: a Z80 with 2 KiB of RAM, some with an encrypted program, a chip between it and the main processor that also
// gives the Z80's interrupts their numbers and reads the coins, a YM2151, a YM3812, or one or two YM2203s, and one or two MSM6295s, or before them two
// MSM5205s that each play out of a ROM of their own. Times are the board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_SEIBUSOUND_H
#define ARQCADE_IREM_SEIBUSOUND_H

#include "../board.h"

enum SeibuFm { SEIBU_YM2151, SEIBU_YM2203, SEIBU_YM2203_TWO, SEIBU_YM3812 };
// Nothing, the first 8 KiB, all of it with its banks; or a copy's own way with those 8 KiB, or its opcodes in the 8 KiB after them
enum SeibuLock { SEIBU_OPEN, SEIBU_START, SEIBU_WHOLE, SEIBU_COPY, SEIBU_SPLIT };
struct SeibuWires {
	enum SeibuFm chip;
	uint32_t hertz;                // the Z80's clock, which is the FM chips' too
	uint32_t okiHertz;
	unsigned voices;               // how many MSM6295s there are
	uint16_t bank;                 // where the Z80 chooses its bank
	enum SeibuLock lock;           // what of its program is encrypted, opcodes and data each their own way
	bool banks;                    // the Z80's port 0 chooses 256 KiB of the samples
	bool low;                      // the MSM6295's pin 7: a sample every 165 of its clocks, else every 132
	bool copied;                   // weststry's: INT stays from the main processor's second byte until an answer, and the FM chip has NMI
	uint32_t talkHertz;            // the MSM5205s' clock, where there are two
	double fm, spoken;             // how loud they are; a YM2203's PSG is as loud as its FM
};

bool seibuSoundLoad(const struct SeibuWires* wires, uint32_t base);  // base: the board's ticks in a second
void seibuSoundPower(void);
void seibuSoundTo(uint64_t ticks);
// What the main processor reads and writes, from its place 0 to 7
uint8_t seibuSoundRead(uint64_t ticks, unsigned at);
void seibuSoundWrite(uint64_t ticks, unsigned at, uint8_t data);
void seibuSoundFrame(uint32_t length);   // to the frame's end; its sound goes out

#endif
