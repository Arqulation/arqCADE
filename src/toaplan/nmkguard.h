/* Copyright (c) David Haywood, Sergio Galiano
 * Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp and nmk214.cpp (BSD-3-Clause). */

// NMK's controllers that guard a game: NMK-110 and NMK-113 (Toshiba's TMP91640) and NMK-215 (its TMP90840). Each takes the 68000 off its bus from time to time
// and works in its memory. The NMK-215 also tells two NMK214s, which are between the graphics' ROMs and the rest, how to put their bits in order.

#ifndef ARQCADE_NMKGUARD_H
#define ARQCADE_NMKGUARD_H

#include "../board.h"
#include "../tlcs90.h"

struct NmkGuardWiring {
	uint32_t ticks;                                   // the board's, a second
	uint8_t game;                                     // what its port 7 reads: the NMK-113 knows several games
	uint8_t (*read)(uint32_t address);                // the 68000's bus
	void (*write)(uint32_t address, uint8_t data);
	unsigned (*line)(uint64_t ticks);                 // which the beam is in
};
struct NmkGuard {                                     // part of a board's state
	struct Tlcs90 cpu;
	struct ArcClock clock;
	uint8_t ram[0x100];                               // what a TMP91640 has more than a TMP90840
	uint8_t holds;                                    // the bus, which the 68000 is off
	uint8_t granted;                                  // what it reads of that
	uint8_t strobe, setting;                          // to the NMK214s
	uint8_t settings[2];                              // theirs: the sprites' and the map's, with bit 7 once one is told
	uint8_t spare[2];
};

bool nmkGuardLoad(const struct NmkGuardWiring* w);    // from "protcpu"
void nmkGuardPower(struct NmkGuard* g);
void nmkGuardTo(struct NmkGuard* g, uint64_t ticks);
uint64_t nmkGuardNow(const struct NmkGuard* g);       // while it works on the bus
void nmkGuardFrame(struct NmkGuard* g, uint32_t ticks);
void nmkGuardLoaded(struct NmkGuard* g);

// What an NMK214 makes of its ROM. chip: 0 takes words, which the sprites come in, 1 bytes, as the map's tiles do
void nmkUnscramble(uint8_t* to, const uint8_t* from, uint32_t size, unsigned chip, unsigned setting);

#endif
