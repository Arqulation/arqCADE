/* Copyright (c) Quench, Yochizo, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/batsugun.cpp, dogyuun.cpp, fixeight.cpp, ghox.cpp, kbash.cpp, pipibibi.cpp, raizing.cpp, raizing_batrider.cpp and tekipaki.cpp
 * (BSD-3-Clause). */

// The sound of the boards with a GP9001: an FM chip and up to two MSM6295s, which the 68000 works itself, or another processor that it
// shares RAM with or has latches to. Times are in the boards' ticks from the frame's start.

#ifndef ARQCADE_TP2SOUND_H
#define ARQCADE_TP2SOUND_H

#include "../board.h"

enum { TP2_HERTZ = 27000000, TP2_SHARED = 0x8000 };  // the boards' ticks; bytes of shared RAM
enum Tp2Side {      // who works the chips
	TP2_ALONE,      // the 68000
	TP2_DOGYUUNTO,  // a Z80, in the order that MAME wrote about them
	TP2_PIPIBIBS,
	TP2_MAHOUDAI,
	TP2_BGAREGGA,
	TP2_BATRIDER,
	TP2_BBAKRAID,
	TP2_TEKIPAKI,   // an HD647180X: with the chip and a latch among its ports,
	TP2_GHOX,       // or with the chip, the switches and the shared RAM in its memory
	TP2_KBASH,      // a V25: with its program in a ROM,
	TP2_BATSUGUN,   // in the shared RAM,
	TP2_FIXEIGHT,   // and there too, with switches and an EEPROM of its own
};
enum Tp2Chip { TP2_NO_CHIP, TP2_2151, TP2_3812, TP2_280B };
enum Tp2Parts { TP2_WHOLE, TP2_QUARTERS, TP2_LAST };  // all 256 KiB, each quarter of them, or the last quarter
struct Tp2Sound {
	uint32_t ticks;            // the board's, a second, where it hasn't TP2_HERTZ of them
	enum Tp2Side side;
	uint32_t hertz;            // that processor's clock
	enum Tp2Chip chip;
	uint32_t chipHertz;
	double chipGain;
	const char* oki[2];        // the memories of the MSM6295s' samples, or NULL
	uint32_t okiHertz;
	bool okiFast[2];           // their pin 7
	double okiGain;
	enum Tp2Parts parts;       // which of their samples are switched
	const uint8_t* opcodes;    // what the V25's program's first bytes stand for; NULL for themselves
	const char* switches[3];   // what the V25 has on its port T and its ports 0 and 1, and ghox's in its memory
};

bool tp2SoundLoad(const struct Tp2Sound* s, char* problem, size_t size);
void tp2SoundPower(void);
void tp2SoundLoaded(void);
void tp2SoundTo(uint64_t ticks);     // the sound's processor is brought up to a time
void tp2SoundReset(uint64_t ticks);  // the 68000's RESET instruction
void tp2SoundHold(uint64_t ticks, bool held);   // in reset (and once let go it starts again)
void tp2SoundPause(uint64_t ticks, bool paused);  // off its bus, which another wants
bool tp2SoundPaused(void);
unsigned tp2SoundFrame(uint32_t ticks, int32_t* sums);

// For the 68000, by the time it is
uint8_t tp2SharedRead(uint64_t ticks, unsigned at);
void tp2SharedWrite(uint64_t ticks, unsigned at, uint8_t data);
uint8_t tp2ChipRead(uint64_t ticks, unsigned port);
void tp2ChipWrite(uint64_t ticks, unsigned port, uint8_t data);
uint8_t tp2OkiRead(uint64_t ticks, unsigned n);
void tp2OkiWrite(uint64_t ticks, unsigned n, uint8_t data);
void tp2OkiBank(uint64_t ticks, unsigned n, uint8_t bank);  // 256 KiB each
void tp2LatchWrite(uint64_t ticks, unsigned n, uint8_t data);
uint8_t tp2LatchRead(uint64_t ticks, unsigned n);           // what is for the 68000
bool tp2LatchWaits(uint64_t ticks);                         // the sound's processor hasn't taken it yet
uint8_t tp2SoundRom(uint32_t at);
extern uint8_t tp2Shared[TP2_SHARED];

// What the sound's processor does to the rest of the board
void tp2Coins(uint8_t data);         // the coin counters and the slots' locks
void tp2Asks(void);                  // it wants the 68000's attention
void tp2Pins(uint64_t ticks, uint8_t data);  // its port 0, where it has an EEPROM
uint8_t tp2PinsRead(uint64_t ticks);

#endif
