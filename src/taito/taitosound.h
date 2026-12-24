/* Copyright (c) Philip Bennett, David Graves, Nicola Salmoria, Bryan McPhail, Brad Oliver, Andrew Prime, Brian Troha
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/taitosnd.cpp and taito/taito_f2.cpp (BSD-3-Clause). */

// The sound side of Taito's boards from 1987 on: a Z80 that the 68000 talks to four bits at a time through a chip of Taito's
// (TC0140SYT; PC060HA before it), and a YM2610. Older ones, and a few others, have other chips in its place.

#ifndef ARQCADE_TAITOSOUND_H
#define ARQCADE_TAITOSOUND_H

#include "../board.h"
#include "../ym2610.h"

enum TaitoSounds {
	TAITO_2610,
	TAITO_2203,  // a YM2203, and an MSM6295 or an MSM5205 on some
	TAITO_2203_HIGH,  // a YM2203 alone, with twice the RAM, and other addresses
	TAITO_OKI,   // a copy's: an MSM6295, and a latch for the 68000's bytes in place of Taito's chip
	TAITO_2151,  // a YM2151, whose two pins choose the bank, and one or two MSM5205s on some
	TAITO_2203_SWITCHES,  // a YM2203 that the cabinet's switches are on
	TAITO_2203_PAIR,      // another copy's: two YM2203s, and the latch
	TAITO_2203_MIXED,     // two YM2203s, whose own ports set how loud each of their voices is, and a second Z80 that feeds an MSM5205
};
struct TaitoSoundRom {
	enum TaitoSounds kind;
	const uint8_t* program;  // NULL for no Z80: the 68000 has the YM2610 to itself
	uint32_t programSize, banksAt;  // and where in it the first bank is
	struct Ym2610Rom samples;
	const uint8_t* oki;
	uint32_t okiSize;
	const uint8_t* speech;  // an MSM5205's samples, or two's, or NULL
	uint32_t speechSize;
	const uint8_t* talker;  // the second Z80's program, of 64 KB, which is all that it has
	uint8_t speakers;     // how many MSM5205s; two have their volumes set, and the YM2151's with them
	const uint8_t* loop;  // or the second has samples of its own, and a Z80 CTC sets how fast it plays them; NULL without
	uint32_t loopSize;
	const uint32_t* switches[2];  // what a YM2203's ports A and B read
	uint32_t z80Hertz, fmHertz, okiHertz;
	bool six;             // the YM2610 is a YM2610B
	bool like2610;        // a YM2151, on a board that is otherwise as the YM2610's are
	uint8_t firstBank;    // the one that is in at the start
	uint8_t banks;        // how many of 16 KB its program can choose from, a power of two; 0 for none
	bool okiFast;         // a sample every 132 clocks, not 165
	enum TaitoLevels { TAITO_LEVELS_NONE, TAITO_LEVELS_FM, TAITO_LEVELS_ALL } levels;  // there are chips that set how loud each half
	                      // of the YM2610 is on each side; or two TC0310FAMs, which have its PSG as well, and 32 steps
	const uint32_t* knob; // a knob inside the cabinet that the program reads, or NULL
	bool one;             // speaker for both halves of the YM2610
	bool cabinet;         // whose sides are the front and the back of a cabinet: both are heard on both
	double fmGain, psgGain, okiGain, speechGain;  // as MAME has them
};

double taitoSoundRate(const struct TaitoSoundRom* rom);
void taitoSoundLoad(const struct TaitoSoundRom* rom, uint64_t ticksSecond);  // and has its state kept
void taitoSoundPower(void);
void taitoSoundLoaded(void);                // after a state is put back
void taitoSoundTo(uint64_t ticks);          // runs it; before those below, to the time they are at
void taitoSoundPort(uint8_t data);          // the 68000 says which of the chip's registers is next
void taitoSoundWrite(uint8_t data);
uint8_t taitoSoundRead(void);
void taitoSoundVolume(uint64_t ticks, uint8_t percent);  // of the FM chip, on the boards that can set it
void taitoSoundLatch(uint8_t data);         // to the latch of the pair's board
void taitoSoundHalf(unsigned n, uint8_t data);  // to the latch: which half is next (0), or it (1)
void taitoSoundHold(bool held);             // the Z80, in reset
uint8_t taitoSoundChipRead(uint64_t ticks, unsigned port);  // the YM2610, with no Z80
void taitoSoundChipWrite(uint64_t ticks, unsigned port, uint8_t data);
void taitoSoundLevel(uint64_t ticks, unsigned n, uint8_t data);  // the left half on the right side and the left, the right half on the same
unsigned taitoSoundFrame(uint64_t ticks, int32_t* sums);  // to the frame's end: its sound, and how many pairs that is

#endif
