/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midyunit.cpp, midyunit_v.cpp, midtunit.cpp and midtunit_v.cpp (BSD-3-Clause). */

// What Williams' and Midway's boards of 1988 to 1997 have in common: a TMS34010 (or 34020) runs the game and times its picture, whose dots are
// words, eight bits to choose a color with and eight of a palette; a chip beside it draws objects out of a ROM of its own and asks for an
// interrupt when it is done. Each kind of board has its own memory map and its own such chip, and one of several boards for its sound.

#ifndef ARQCADE_MIDUNIT_H
#define ARQCADE_MIDUNIT_H

#include "../board.h"
#include "../cpu34010.h"
#include "turns.h"

#define MID_SECOND 1200000000ll        // the units that all times are in
#define MID_NEVER INT64_MAX
enum { MID_ROW = 512, MID_VIDEO = 0x80000, MID_RAM = 0x100000, MID_COLORS = 0x8000 };  // in words

struct MidSound {
	void (*power)(void);
	void (*reset)(void);
	unsigned (*cpus)(struct TurnsCpu* cpus);  // puts its processors there: how many
	int64_t (*next)(void);
	void (*happen)(int64_t now);
	void (*mix)(int64_t frame, int32_t* sums, unsigned n);
	void (*frame)(int64_t frame);
	const int64_t* fineUntil;          // or NULL
};
struct MidMachine {
	const char* name;                  // MAME's machine
	const char* program;               // the tag of its program
	int16_t cycle;                     // units a cycle of its processor
	uint8_t dot;                       // and a dot
	uint8_t clockDots;                 // dots to a clock of its picture
	int16_t dots, left, right, lines, top, bottom;  // right, bottom: one past
	bool mirrored;                     // the cabinet shows it in a mirror
	uint32_t video, ram;               // words
	uint8_t command;                   // which of the drawing chip's registers has the bit that starts it
	const struct MidSound* sound;
	uint16_t (*read)(uint32_t at);     // the first bit's address of a word
	void (*write)(uint32_t at, uint16_t data);
	void (*line)(const struct Arc34010Line* line, uint16_t* colors);  // the colors from its left side on
	bool (*load)(char* problem, size_t size);
	void (*unload)(void);              // these may be NULL
	void (*power)(void);
	void (*reset)(void);
	void (*loaded)(void);
	unsigned (*cpus)(struct TurnsCpu* cpus);  // processors that it has besides
	int64_t (*next)(void);
	void (*happen)(int64_t now);
	void (*frame)(int64_t frame);
};

struct MidState {
	struct Arc34010 main;
	struct Arc34010Screen screen;
	int64_t at;                        // its processor's clock at its nominal pace
	int64_t early;                     // units by which its first cycle comes before the frame
	int64_t blitted;                   // when the chip that draws is done
	int64_t dog;                       // when the watchdog barks
	struct ArcClock soundClock;        // of the samples
	uint32_t chance;                   // MAME's random number
	uint16_t blit[18];                 // the chip's registers
	uint16_t colors[MID_COLORS];
	uint8_t late, spare[3];
};
extern struct MidState mid;
extern uint16_t midVideo[MID_VIDEO], midRam[MID_RAM];
extern struct Arc34010Bus midBus;
extern const struct MidMachine midZunit, midCvsd4Slow, midCvsd4Fast, midCvsd6Slow, midAdpcm6Fast, midAdpcm6Faster, midTerm2, midYawdim, midYawdim2;
extern const struct MidMachine midTunitAdpcm, midMk2, midWunit, midWunitMadeUp, midXunit;

extern const struct ArcBoard midUnitBoard;

int64_t midNow(void);                  // from the processor's bus
void midStop(void);                    // it lets the others come to its time after this instruction
void midBlit(int64_t dots);            // the chip draws so many now: it is done some time later
void midBlitClear(void);               // its interrupt is let go
void midKick(void);                    // the watchdog, three seconds from now
uint16_t midChance(void);

#endif
