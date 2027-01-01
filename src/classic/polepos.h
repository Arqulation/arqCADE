/* Copyright (c) Ernesto Corvi, Juergen Buchmueller, Alex Pasadyn, Aaron Giles, Nicola Salmoria, Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/polepos.cpp, polepos_v.cpp, polepos_a.cpp and sound/namco.cpp (BSD-3-Clause). */

// The parts of polepos' board: its picture (poleposvideo.c), and what it plays besides its custom chips (polepossound.c)

#ifndef ARQCADE_POLEPOS_H
#define ARQCADE_POLEPOS_H

#include "../discrete/discrete.h"
#include "../tiles.h"

enum { POLEPOS_WIDTH = 256, POLEPOS_HEIGHT = 224, POLEPOS_LINE = 384, POLEPOS_LINES = 264, POLEPOS_TOP = 16 };
enum { POLEPOS_RAM = 0x1800, POLEPOS_SPRITES = 0, POLEPOS_ROAD = 0x800, POLEPOS_TEXT = 0xC00, POLEPOS_VIEW = 0x1000 };  // in words
struct PoleposVideo {                // part of a board's state
	uint16_t ram[POLEPOS_RAM];
	uint16_t across, down;           // where the land and the road are
	uint8_t whole, spare[3];         // the letters have all of their bits, not only those that the Z80 can write
};
bool poleposVideoLoad(struct PoleposVideo* state, char* problem, size_t size);
void poleposVideoFree(void);
void poleposVideoShow(void);

enum { POLEPOS_VOICES = 8, POLEPOS_STEP = 32, POLEPOS_STEPS = 4, POLEPOS_BEAT = 256 };  // dots to a step of the voices, steps to a sample, dots to one of the engine's
struct PoleposSound {                // part of a board's state
	int64_t at, engineAt;            // how far they have run, in steps and in samples from the frame's start
	uint32_t phase[POLEPOS_VOICES];  // of 22 bits: the upper five are the place in the wave
	int32_t left, right;             // of the sample that they are in
	uint32_t place;                  // in the engine's recordings
	uint8_t registers[0x40];
	uint8_t on, have;
	uint8_t low, high;               // the engine's speed, whose upper bits choose its recording and how loud it is
	uint8_t runs, level;             // whether the engine is heard; what the copies' converter has
	uint8_t spare[6];
	struct PoleposFilter {
		double x[2], y[2];
	} filters[3];
};
void poleposSoundPower(struct PoleposSound* s, double rate, bool copy);
void poleposSoundTo(struct PoleposSound* s, const uint8_t* waves, const uint8_t* engine, int64_t dots);  // before anything of it changes
void poleposSoundWrite(struct PoleposSound* s, unsigned at, uint8_t data);
void poleposSoundOn(struct PoleposSound* s, bool on);
void poleposSoundMix(int32_t* sums, unsigned n);
void poleposSoundFrame(struct PoleposSound* s, int64_t dots);
void poleposSoundLoad(void);
void poleposSoundLoaded(struct PoleposSound* s);
extern const struct ArcNodeEntry* const poleposCircuit;  // the 54XX's three noises and the 52XX's speech, each an output of its own

#endif
