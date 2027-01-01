/* Copyright (c) Mike Harris, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco06.cpp, namco50.cpp, namco51.cpp, namco52.cpp, namco53.cpp and namco54.cpp (BSD-3-Clause). */

// Namco's custom chips of 1981 and 1982, which are controllers of four bits (src/mb88xx.h) with programs of their own: the 50XX that counts and
// protects, the 51XX that reads the coins and the sticks, the 52XX that speaks, the 53XX that reads switches and the 54XX that makes noise. Up to
// four are on a 06XX, which hands them the bytes that a processor writes and reads at a beat of its own, and beats that processor's NMI with it.
//
// Times are in units (turns.h), NAMCO_CYCLE of them to a cycle of these controllers.

#ifndef ARQCADE_NAMCOCUSTOM_H
#define ARQCADE_NAMCOCUSTOM_H

#include "turns.h"
#include "../mb88xx.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum NamcoKind { NAMCO_NONE, NAMCO_50XX, NAMCO_51XX, NAMCO_52XX, NAMCO_53XX, NAMCO_54XX };
enum { NAMCO_CHIPS = 5, NAMCO_BUSES = 2, NAMCO_LINES = 4, NAMCO_CYCLE = 96, NAMCO_LATER = 0x100, NAMCO_K = 4 };
struct Namco {                       // part of a board's state
	struct NamcoChip {
		struct Mb88 cpu;
		uint16_t address;            // the 52XX's, in its ROMs
		uint8_t command, out, reads; // what it was last told, what it answers, and whether it is being read
		uint8_t spare[3];
	} chips[NAMCO_CHIPS];
	struct NamcoBus {
		int64_t at;                  // when its beat turns over next; INT64_MAX: it is still
		int32_t half;                // units of half a beat
		uint8_t control, high, waits, nmi;  // waits: the first beat is one without an NMI; nmi: the line
	} buses[NAMCO_BUSES];
};
struct NamcoWiring {
	uint8_t kinds[NAMCO_CHIPS];                // enum NamcoKind, in the order in which they run
	uint8_t lines[NAMCO_BUSES][NAMCO_LINES];   // the chip on each, counted from 1; 0: none
	int32_t clocks[NAMCO_BUSES];               // units to a clock of each 06XX
	uint8_t (*in)(unsigned chip, unsigned port);  // what is on its ports R0 to R3 and K (NAMCO_K), where a board has that to say
	void (*out)(unsigned chip, unsigned port, uint8_t data);  // the 51XX's lamps and counters, the 52XX's sample, and the 54XX's three (0 to 2)
	uint8_t (*speech)(uint16_t address);
	bool pulled;                               // the 52XX's serial line is at 5 V, and not at ground
	void (*nmi)(unsigned bus, bool on);
	struct Later* later;                       // where it puts what happens later, as NAMCO_LATER and up
	int64_t hair;                              // MAME counts whole attoseconds: 1 where its processors come a hair before the beat, else 0
};

bool namcoLoad(const struct NamcoWiring* w, struct Namco* state, char* problem, size_t size);  // their programs, from the zips beside the game's
void namcoFree(void);
void namcoPower(void);
void namcoRun(unsigned chip, int64_t until);        // in its cycles
void namcoReset(unsigned chip, bool held);
void namcoBlank(bool on);                           // the 51XX's
void namcoTick(void);                               // the 52XX's outer clock
uint8_t namcoRead(unsigned bus);
void namcoWrite(unsigned bus, uint8_t data, int64_t at);
uint8_t namcoControlRead(unsigned bus);
void namcoControl(unsigned bus, uint8_t data, int64_t at);
void namcoQuiet(void);                              // the board's reset: the 06XXs are still
int64_t namcoNext(void);                            // when a 06XX's beat turns over next
void namcoBeat(int64_t now);                        // does it, if it is due
void namcoLate(const struct LaterOne* one);         // one of its own whose time has come
void namcoFrame(int64_t units, int64_t cycles);
void namcoLoaded(void);

#endif
