/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The boards that speak: scorpion's and harem's with a Digitalker, ad2083's with a TMS5110A that a PROM gives its orders, sbhoei's with an 8039 and an
// SP0250; and mshuttle's, whose player takes sounds of four bits a sample out of a ROM.

#ifndef ARQCADE_GALAXIANSPEECH_H
#define ARQCADE_GALAXIANSPEECH_H

#include "galaxiansets.h"
#include "../cpu8048.h"
#include "../digitalker.h"
#include "../sp0250.h"
#include "../tms5110.h"

enum GalaxianSpeechWrites {
	SPEECH_DATA, SPEECH_LINES,                       // the Digitalker's word and its pins
	SPEECH_WORD,                                     // the TMS5110A's, and what the 8039 is told
	PLAYER_FROM, PLAYER_AGAIN,                       // where a sound begins, and where it goes on from when it is over
	PLAYER_RATE, PLAYER_VOLUME, PLAYER_RUNS,
};
struct GalaxianSpeech {                              // part of the board's state
	struct ArcClock clock, promClock;
	int64_t made;                                    // the SP0250's samples since the frame's start
	struct Digitalker talker;
	struct Tms5110 speech;
	struct TmsProm prom;
	struct Arc8048 cpu;
	struct Sp0250 filters;
	struct {
		int64_t at, next;                            // in its clocks, from the frame's start; next: when it takes the next sample
		int32_t sum;                                 // of the sample that is being made
		uint32_t place;                              // in fours of bits
		uint8_t from, again, rate, volume, runs, level;
		uint8_t filled;                              // how much of that sample there is
		uint8_t spare;
	} player;
	uint8_t command, pins;                           // the 8039's: what it is told, and its port 2
	uint8_t spare[6];
};

bool galaxianSpeaks(enum GalaxianSounds board);
bool galaxianSpeechLoad(struct GalaxianSpeech* state, enum GalaxianSounds board, uint32_t ticks);  // ticks: the board's, a second. False if a ROM is missing
void galaxianSpeechPower(void);
void galaxianSpeechWrite(uint64_t ticks, enum GalaxianSpeechWrites what, uint8_t data);
uint8_t galaxianSpeechAnswer(uint64_t ticks);        // whether the Digitalker has said its word; the 8039's port 1
void galaxianSpeechFrame(uint64_t ticks, int32_t* sums, unsigned n);  // the rest of the frame, into the mix
void galaxianSpeechLoaded(void);

#endif
