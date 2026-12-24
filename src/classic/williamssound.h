/* Copyright (c) Aaron Giles, Barry Rodewald, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/williamssound.cpp and shared/s11c_bg.cpp (BSD-3-Clause). */

// The boards that Williams' and Midway's games of 1987 to 1994 have for their sound, all with 6809s and a YM2151:
//   CVSD    a 6821 takes the game's commands; a DAC, and an HC-55516 whose clock the program makes by itself
//   NARC    two 6809s: the first has the music and a DAC, the second a DAC and the HC-55516
//   ADPCM   a DAC and an MSM6295 with banks
//   MUSIC   the one before CVSD, which pinball tables have too: with filters behind the HC-55516, and three sets of resistors that mix it all
// Their processors take their turns together with the game's (turns.h), in units of which each second has the same number.

#ifndef ARQCADE_WILLIAMSSOUND_H
#define ARQCADE_WILLIAMSSOUND_H

#include "turns.h"

#include <stddef.h>

enum WilliamsBoard { WILLIAMS_CVSD, WILLIAMS_NARC, WILLIAMS_ADPCM, WILLIAMS_MUSIC, WILLIAMS_MUSIC_B, WILLIAMS_MUSIC_C };
struct WilliamsWiring {
	enum WilliamsBoard kind;
	const char* tag;              // of its ROMs
	int64_t units;                // to a second: a whole number for each cycle of the processors
	double gain;
	uint16_t first, last;         // a chip beside the first processor's ROM answers with RAM there
	bool isWritten;               // or else (CVSD only) its bytes are in the ROM's first bank alone, and hold what the ROM does until they are written
};

bool williamsLoad(const struct WilliamsWiring* w, char* problem, size_t size);  // its state is a part of its own
void williamsUnload(void);
void williamsPower(void);
void williamsReset(void);
unsigned williamsCpus(struct TurnsCpu* cpus);  // puts its processors there: how many. Before each frame, for their early change
int64_t williamsNext(void);
void williamsHappen(int64_t now);
extern int64_t williamsFineUntil;              // up to when the turns have to be as short as they get

// From the game's processor, whose run has to end after this instruction (at: the time)
void williamsWrite(uint16_t data, int64_t at);  // eight bits, and two lines above them; MUSIC: and its reset line, active low
void williamsHold(bool held, int64_t at);
uint16_t williamsRead(void);                    // NARC: what its programs answer, and above it whether they have just told so
bool williamsBusy(void);                        // ADPCM: the last command isn't taken yet

void williamsMix(int64_t frame, int32_t* sums, unsigned n);  // at the end of a frame of so many units: adds all that is heard,
void williamsFrame(int64_t frame);                           // and starts the next one

#endif
