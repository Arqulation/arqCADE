/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) David Haywood, Luca Elia, Sebastien Volpe
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_calc3.cpp and kaneko_toybox.cpp (BSD-3-Clause). */

// Kaneko's two protection processors, NEC µPD78322s and µPD78324s whose programs nobody has read out: they keep the settings in an EEPROM, read the
// switches, and hand out parts of a data ROM, scrambled, that the main program can't do without. What is done here is what they were seen to do.

#ifndef ARQCADE_KANGUARD_H
#define ARQCADE_KANGUARD_H

#include "../board.h"
#include "../eeprom.h"

enum KanGuardKind { KANGUARD_NONE, TOYBOX_FIRST, TOYBOX_LATER, KANGUARD_CALC3 };
enum { KANGUARD_RAM = 0x10000 };     // what it shares with the main processor, in bytes
struct KanGuard {                    // part of a board's state
	uint16_t asked[4];               // the TOYBOX's four registers: once all are ones, it looks at the RAM
	uint8_t seen;                    // which of its own the CALC3 has had written
	uint8_t spare;
	uint16_t command;                // where it finds the next one
	uint16_t switches, settings;     // where it puts those
	uint32_t stack;                  // where the next part goes, in the main processor's addresses
	uint16_t header;                 // the last part's first two bytes
	uint16_t spare2;
};
struct KanGuardWiring {
	enum KanGuardKind kind;
	uint8_t* data;                   // its data ROM
	size_t size;
	const uint32_t* port;            // the switches
	uint16_t sum;                    // the CALC3's: of the ROM's bytes
};

bool kanGuardLoad(struct KanGuardWiring* w);                 // `kind` is set, the rest is not
void kanGuardPower(struct KanGuard* g);
void kanGuardLoaded(struct KanGuard* g);
void kanGuardWrite(struct KanGuard* g, const struct KanGuardWiring* w, unsigned n, uint16_t data, uint16_t mask, uint16_t* ram, struct Eeprom* settings);
void kanGuardFrame(struct KanGuard* g, const struct KanGuardWiring* w, uint16_t* ram, struct Eeprom* settings);  // the CALC3 looks once in a frame

#endif
