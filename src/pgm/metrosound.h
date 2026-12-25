/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's metro/metro.cpp (BSD-3-Clause). */

// The sound of Metro's boards. Times are the board's, from the frame's start.

#ifndef ARQCADE_METROSOUND_H
#define ARQCADE_METROSOUND_H

#include "../board.h"

enum MetroSound {
	METRO_OPLL,      // a uPD78C10 with a YM2413 and an MSM6295
	METRO_OPM,       // one with a YM2151 and an MSM6295
	METRO_OPL4,      // a YMF278B on the 68000's bus
	METRO_OPLL_BUS,  // a YM2413 and an MSM6295 on the 68000's bus
	METRO_OPM_BUS,   // a YM2151 and an MSM6295 on it
	METRO_MSM,       // an MSM6295 and an ES8712 on the 68000's bus
	METRO_OPNB,      // a Z80 with a YM2610
};
struct MetroSoundBoard {
	enum MetroSound kind;
	uint32_t okiHertz;
	bool okiSlow;                // its pin 7 is low
	uint32_t okiFixed;           // its ROM's bank begins at this address
	bool one;                    // the YM2610 has one speaker
	double fm, oki;              // MAME's loudness of each (for the YM2610: of its FM and samples, and of its PSG)
};

bool metroSoundLoad(const struct MetroSoundBoard* b, uint64_t base, unsigned rate);  // false if a ROM is missing
void metroSoundUnload(void);
void metroSoundPower(void);
void metroSoundLoaded(void);
void metroSoundTo(uint64_t ticks);
void metroSoundFrame(uint64_t ticks);             // the frame ends there
void metroSoundMix(int32_t* sums, unsigned n);

// For boards with a processor of its own for the sound
void metroSoundSay(uint8_t data, uint64_t ticks);
bool metroSoundBusy(uint64_t ticks);              // it hasn't taken the last byte yet

// For the others: the ports of the YMF278B, the YM2413 or the YM2151, and those of the MSM6295 and the ES8712
enum { METRO_FM = 0, METRO_VOICE = 8, METRO_STREAM = 16, METRO_STREAM_RESET = 24 };
uint8_t metroSoundRead(unsigned port, uint64_t ticks);
void metroSoundWrite(unsigned port, uint8_t data, uint64_t ticks);
void metroSoundBank(unsigned voice, unsigned stream, uint64_t ticks);  // the parts of their ROMs
bool metroSoundIrq(uint64_t ticks);               // the line of the YMF278B, the YM2151 or the ES8712
uint64_t metroSoundNext(void);                    // when that may change by itself, UINT64_MAX for never

#endif
