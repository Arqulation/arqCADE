/* Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, David Haywood, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp, nmk/nmk004.cpp and shared/seibusound.cpp (BSD-3-Clause). */

// The sound of NMK's 16-bit boards and of those made after them. Whatever plays it, a TMP90C840 with a program of its own that NMK calls the NMK004, a
// TMP90C841, a Z80 wired in one of eight ways or the 68000 itself, has an FM chip and up to two MSM6295s, whose sample ROMs are larger than they reach.

#ifndef ARQCADE_NMKSIDE_H
#define ARQCADE_NMKSIDE_H

#include "side.h"

enum NmkPlayer {
	NMK_68000,        // the main processor
	NMK_004,          // the NMK004, which can hold the 68000 in reset
	NMK_90841,        // a TMP90C841
	NMK_Z80_BANKS,    // a Z80: with the MSM6295s and their banks in its memory (tharrier)
	NMK_Z80_112,      // with 32 KB of its ROM in place and 16 KB of the rest at a time, and an NMK112 (macross2)
	NMK_Z80_PLAIN,    // the same with all of its ROM in place (powerins)
	NMK_Z80_ONE,      // with one MSM6295 only (ssmissin)
	NMK_Z80_2151,     // with a YM2151 and an MSM6295 (stagger1)
	NMK_Z80_TWO,      // with two MSM6295s only (firehawk)
	NMK_Z80_PORTS,    // with the FM chip on its ports, the MSM6295 being the 68000's (tomagic)
	NMK_SEIBU,        // Seibu's sound board (mustangb)
};
enum NmkParts {       // what an MSM6295 reaches of its ROM
	NMK_WHOLE,
	NMK_UPPER,        // the second 128 KB are one of four parts
	NMK_112,          // an NMK112 shows it four parts
	NMK_LAST,         // the last 64 KB are one of eight parts (powerinsa)
	NMK_HALVES,       // the second chip's: one of two halves (firehawk)
};
enum NmkMissing {     // the YM2203 that the program talks to isn't on the board, but something in its place that interrupts the Z80
	NMK_MISSING = 1,  // (MAME does it 120 times a second,
	NMK_MISSING_MUTE, // or not at all)
};
struct NmkSound {
	enum NmkPlayer player;
	uint32_t clock;   // of its processor
	enum SideChip chip;
	uint32_t chipClock;
	double gain, psgGain;
	const char* voices[2];     // the MSM6295s' memories, NULL for one that isn't there
	uint32_t voiceClock;
	bool fast;                 // their pin 7 is high
	double voiceGain;
	enum NmkParts parts;
	uint32_t from;             // where in the ROM the parts begin
	uint8_t missing;           // 0, or an enum NmkMissing
};

bool nmkSideNeedsRom(const struct NmkSound* s);           // the NMK004 has a ROM inside, and it wasn't found
bool nmkSideLoad(const struct NmkSound* s, uint32_t ticks);  // ticks: the board's, a second. false if a memory is missing
void nmkSideUnload(void);
void nmkSidePower(void);
void nmkSideLoaded(void);                                 // when everything of a state is in place
void nmkSideTo(uint64_t ticks);
unsigned nmkSideFrame(uint32_t ticks, int32_t* sums);
// From the 68000
void nmkSideCommand(uint64_t ticks, uint16_t data, uint16_t mask);
uint8_t nmkSideAnswered(uint64_t ticks);
void nmkSideKeep(uint64_t ticks, bool on);                // the NMK004's NMI: it has the 68000 start again if this doesn't go on and off
bool nmkSideHolds(void);                                  // it does
void nmkSideHold(uint64_t ticks, bool held);              // the Z80, in reset
void nmkSidePart(uint64_t ticks, unsigned at, uint8_t data);  // the NMK112's registers, or the one that chooses a part

#endif
