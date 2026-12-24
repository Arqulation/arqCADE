/* Copyright (c) Nicola Salmoria, Tomasz Slanina, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/flstory.cpp, taito/nycaptor.cpp and sound/ta7630.cpp (BSD-3-Clause). */

// The sound of Taito's boards of 1984 to 1986: a Z80 with OKI's MSM5232 for the music, one or two PSGs, a DAC on most, and TA7630s that
// set how loud each is. The main program gives it its commands through a latch, and can be answered through another. All of it is on one
// crystal of 8 MHz.

#ifndef ARQCADE_TAITO_TONES_H
#define ARQCADE_TAITO_TONES_H

#include "../msm5232.h"
#include "../psg.h"

enum { TONES_RAM = 0x800, TONES_RATE = 50000 };
struct Tones {                            // part of a board's state
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct Msm5232 oki;
	struct Psg psg[2];
	uint8_t ram[TONES_RAM];
	int64_t at;                           // where the sample that isn't whole yet starts, in its cycles
	int64_t dacAt, dacSum, dacRest;       // how far the DAC has come, that sample's sum so far, and the level the capacitor after it is at
	int64_t ask;                          // when its next interrupt is asked for
	uint8_t loud[2], psgLoud[2];          // the volumes: the MSM5232's two groups, and each PSG
	uint8_t toIt, fromIt, toFull, fromFull;  // the latches, and whether each is still to be read
	uint8_t nmiOn, nmiWas, dac, on;
	uint8_t spare[4];
};
enum TonesKind { TONES_NONE, TONES_PSG, TONES_OKI, TONES_LATCH, TONES_NMI_ON, TONES_NMI_OFF, TONES_DAC, TONES_FIRST, TONES_SECOND, TONES_BOTH, TONES_ALL, TONES_ON };
struct TonesWiring {
	struct { uint16_t first; uint8_t length, kind, n; } places[12];
	uint16_t programEnd, ram;             // the program's last byte, and where the RAM is
	uint8_t psgs;
	bool yamaha;                          // they are YM2149s
	bool portLoud;                        // the port A of each sets how loud it is
	bool blanks;                          // it is interrupted at the picture's blanks, by tonesAsk
	double psgLoud, dacLoud, okiLoud;     // MAME's authors' balance (the last: 0 for the whole)
	uint16_t every, everyMame;            // or else how often it is, in its cycles; and as MAME's authors guess it, where they do
};

void tonesWire(struct Tones* state, const struct TonesWiring* how, const uint8_t* program, uint64_t base);  // at load; the first two have to stay where they are. base: the board's ticks a second
void tonesPower(void);
void tonesTo(uint64_t ticks);             // before the four below
void tonesWrite(uint8_t data);
uint8_t tonesRead(void);
void tonesHold(bool held);
void tonesAsk(void);
unsigned tonesFrame(uint64_t ticks, int32_t* sums);  // the frame ends: gives how many samples it has, in pairs, for arcSoundFinish
void tonesLoaded(void);

#endif
