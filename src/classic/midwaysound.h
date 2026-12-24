/* Copyright (c) Aaron Giles, Mike Harris, Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/midway_sound.cpp, bally/csd.cpp and shared/ballysound.cpp (BSD-3-Clause). */

// The boards that Midway's games of 1981 to 1990 have for their sound, one or two of them:
//   Super Sound I/O     a Z80 and two AY-3-8910s, each heard on one side, with a circuit behind that makes each voice softer by letting it
//                       through for a part of the time only. The game's switches come in on this board too, which is the game's board's affair here
//   Turbo Cheap Squeak  a 6809 and a DAC of ten bits
//   Sounds Good         a 68000 with the same DAC
//   Cheap Squeak Deluxe the same without the filters
//   Squawk & Talk       a 6802, a DAC and a TMS5200 that speaks
// Their processors take their turns together with the game's (turns.h), in units of which each second has the same number.

#ifndef ARQCADE_MIDWAYSOUND_H
#define ARQCADE_MIDWAYSOUND_H

#include "turns.h"

#include <stddef.h>

enum MidwayBoard { MIDWAY_SSIO, MIDWAY_SQUEAK, MIDWAY_GOOD, MIDWAY_DELUXE, MIDWAY_TALK, MIDWAY_BOARDS };
struct MidwayWiring {
	uint8_t boards;               // a bit for each that there is
	uint8_t still;                // and for those whose processor does nothing
	int64_t units;                // to a second: a whole number for each cycle of every processor
	int64_t frame;                // and to a frame
	double gain[MIDWAY_BOARDS];
};

bool midwayLoad(const struct MidwayWiring* w, char* problem, size_t size);  // its state is a part of its own
void midwayPower(void);
void midwayReset(void);
unsigned midwayCpus(struct TurnsCpu* cpus);  // puts its processors there: how many. Before each frame, for their early change
int64_t midwayNext(void);
void midwayHappen(int64_t now);
extern int64_t midwayFineUntil;              // up to when the turns have to be as short as they get

// From the game's processor, whose run has to end after this instruction (at: the time)
void midwayWrite(enum MidwayBoard board, unsigned offset, uint8_t data, int64_t at);
void midwayHold(enum MidwayBoard board, bool held, int64_t at);
void midwayAsk(enum MidwayBoard board, bool asks, int64_t at);  // the last two boards take a number and a line by themselves
uint8_t midwayStatus(enum MidwayBoard board);

void midwayMix(int32_t* sums, unsigned n);   // at the frame's end: adds all that is heard,
void midwayFrame(void);                      // and starts the next one

#endif
