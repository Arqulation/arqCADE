/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound of several of Jaleco's boards from 1985 to 1988: a Z80 with 2 KiB of RAM and one or two YM2203s, that hears from the main processor through a
// latch. Only where the parts are differs. Times are the board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_OPNSOUND_H
#define ARQCADE_IREM_OPNSOUND_H

#include "../board.h"

enum { OPNSOUND_NONE = 0xFFFF };   // a part that isn't there
struct OpnSoundWires {
	bool memory;                   // the chips are in the Z80's memory, not at its ports
	uint16_t chip[2];              // the first of each one's two addresses
	uint16_t latch;                // where the main processor's byte is in memory; if nowhere, the second chip's port A has it
	uint16_t ram, rom;             // where the RAM begins, and the program's end
	bool asks;                     // the first one's timers bring the Z80's INT
	uint32_t hertz, chipHertz;
	double fm, psg;                // how loud they are
	uint8_t divider;               // what the chips divide their clock by from the start (struct Ym2203's), where the program expects it so
	bool once;                     // the latch's highest bit says that a byte is new: it goes down when that is read
	void (*more)(int32_t* sums, unsigned count);  // what else the board sounds with, at arcOutput.soundRate; may be NULL
};

bool opnSoundLoad(const struct OpnSoundWires* wires, const struct ArcMemory* program, uint32_t base);  // base: the board's ticks in a second
void opnSoundPower(void);
void opnSoundTo(uint64_t ticks);
void opnSoundSend(uint64_t ticks, uint8_t data);
void opnSoundAsk(uint64_t ticks);      // the Z80's INT, until it is taken
void opnSoundFrame(uint32_t length);   // to the frame's end; its sound goes out

#endif
