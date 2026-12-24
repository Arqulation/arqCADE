/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Hitachi's SH-2 (the SH7604) as a board's processor, with its cache, DMA and timers inside: Arqulators' core and recompiler (cpu/sh2). A board
// has one, which lives in that core while the board runs; its state in a struct ArcSh2 is as it was at the last frame's end.
//
// Times are in its cycles from the frame's start. Memory is in halfwords of the host's order (arcWordsToHost on loading), mapped by 64 KiB.
// The rest of the 27 bits of address goes through the functions, as 32 bits at a multiple of 4 of which those in the mask are meant.
//
// In load(): arcSh2Load, then arcSh2Map for each memory, then arcSh2Start. In the board's own functions: arcSh2Mode in mode(), arcSh2Power in
// power(), arcSh2Frame at a frame's end after arcSh2Run, and arcSh2Loaded when a state was loaded.

#ifndef ARQCADE_CPUSH2_H
#define ARQCADE_CPUSH2_H

#include "board.h"

struct ArcSh2Bus {
	uint32_t (*read)(uint32_t at, uint32_t mask);
	void (*write)(uint32_t at, uint32_t data, uint32_t mask);
	void (*event)(int64_t now);  // at the time `event`; it sets the next
	bool wide;                   // the area below 02000000 is on 32 bits of the bus, not 16
};
struct ArcSh2 {                  // part of a board's state
	int64_t event;               // the next time that it has to stop for the board (INT64_MAX: none). Changed while it runs: by arcSh2Event
	int32_t dma;                 // the next time that its own DMA goes on
	int32_t busTime;
	uint32_t busLock, busData;
	uint32_t size;               // of the state below
	uint8_t spare[4];
	uint8_t cpu[0x4000];
};
enum ArcSh2Memory {
	ARC_SH2_ROM,
	ARC_SH2_RAM,                 // one piece of up to 1 MiB, a power of 2, which may have programs in it, too
	ARC_SH2_DATA,                // other RAM: a program there would be interpreted
};

void arcSh2Load(const struct ArcSh2Bus* bus);
void arcSh2Map(uint32_t start, void* words, uint32_t size, enum ArcSh2Memory kind);
void arcSh2Start(void);
void arcSh2Mode(void);
void arcSh2Power(struct ArcSh2* p);
void arcSh2Run(struct ArcSh2* p, int64_t until);
int64_t arcSh2Now(void);         // during an access, or an event
void arcSh2Event(int64_t at);    // the next event, also during an access
void arcSh2Irq(unsigned level);  // what its four pins ask for: 0 for nothing, up to 15
void arcSh2Frame(struct ArcSh2* p, int64_t cycles);
void arcSh2Loaded(struct ArcSh2* p);

#endif
