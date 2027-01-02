/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/cage.cpp and devices/sound/dmadac.cpp (BSD-3-Clause). */

// Atari's sound board of 1994 on: a TMS320C31 that computes four channels and has its DMA send them to the converters, and a word each way to the game.

#ifndef ARQCADE_CAGE_H
#define ARQCADE_CAGE_H

#include "board.h"
#include "cpu320c31.h"

enum { CAGE_HERTZ = 16934400, CAGE_CHANNELS = 4, CAGE_QUEUE = 4096, CAGE_PORTS = 0x60, CAGE_MEMORY = 0x10000 };
enum { CAGE_EMPTY = 1, CAGE_READY = 2 };                   // why the game is interrupted

struct Cage {
	struct Cpu320c31 cpu;
	int64_t timerAt[2], dmaAt, soundAt;                    // in its instructions; 0: not running
	uint32_t memory[CAGE_MEMORY];
	uint32_t ports[CAGE_PORTS];
	uint32_t dmaEvery, dmaEnd, wordTime;                   // wordTime: how long the serial port takes for a word
	uint32_t in, out;                                      // the queue's
	int16_t queue[CAGE_QUEUE][CAGE_CHANNELS];
	uint16_t toCage, toGame, control;
	uint8_t toCageWaits, toGameWaits, isDma, isHeard, timerOn[2];
};
struct CageWiring {
	uint32_t waits;                                        // the address whose write says that the program waits
	void (*asks)(unsigned why);
};

// The processor's own program is in tms320c31.zip, beside the game's. The state's part is the board's to make.
bool cageLoad(struct Cage* c, const struct CageWiring* w);
extern const char* const cageChip;                         // the file with its processor's own program, which it can't do without
void cageUnload(void);
void cagePower(struct Cage* c);
void cageRun(struct Cage* c, int64_t until);               // in its instructions
void cageHold(struct Cage* c, bool held);                  // the line that resets it
void cageControl(struct Cage* c, uint16_t data);
void cageWrite(struct Cage* c, uint16_t data);             // once it has come to this time
uint16_t cageRead(struct Cage* c);
uint16_t cageStatus(const struct Cage* c);
void cageMix(struct Cage* c, const uint8_t sides[CAGE_CHANNELS], int32_t* sums, unsigned n);  // sides: 1 left, 2 right
void cageFrame(struct Cage* c, int64_t cycles);
void cageLoaded(struct Cage* c);

#endif
