/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp (BSD-3-Clause). */

// Which parts each of the boards in seta.c has, and where.

#ifndef ARQCADE_SETAMACHINES_H
#define ARQCADE_SETAMACHINES_H

#include <stdint.h>

enum SetaKind {
	SETA_END,
	// Memories, in whole pages
	SETA_ROM,           // the program from `n` times 80000 on
	SETA_RAM,
	SETA_KEPT,          // with a battery; a page of RAM that is there already
	SETA_WORK,          // up to 64 KB, the program's own
	SETA_PALETTE, SETA_PALETTE2,  // in a page of RAM
	SETA_MAP,           // a layer's maps
	SETA_CODES,         // the sprites'
	// Read only
	SETA_READ,
	SETA_PORTS = SETA_READ,  // from port `n` on, a word each
	SETA_SWITCHES,      // the DIP switches' upper byte and lower byte
	SETA_DIALS,         // two uPD4701s
	SETA_ONES,
	SETA_WORDS, SETA_WORDS_START, SETA_PRIZE_COINS,  // keroppi's
	SETA_LOGIC,         // thunderl's
	SETA_GUN,           // zombraid's
	SETA_RACE_SWITCHES, SETA_CLOCK,  // jockeyc's
	// Read and written
	SETA_CONTROL,       // a layer's registers
	SETA_FLAG,          // whether the columns' dots of 0 are drawn too
	SETA_LINES, SETA_PLACE,  // the sprites' and columns' places down; and their registers
	SETA_SOUND,
	SETA_TIMER,         // a uPD71054
	SETA_DOG,
	SETA_ACK_BOTH,      // interrupt `n` is over
	SETA_PAIRS,         // pairlove's
	SETA_KEYS,          // jockeyc's
	SETA_SIX,           // inttoote's
	SETA_OKI, SETA_OPL,
	SETA_TABLE,         // setaroul's
	SETA_CODE_BYTES,    // the sprites', a byte in each word: the upper one's first
	// Written only
	SETA_WRITTEN,
	SETA_ACK = SETA_WRITTEN,
	SETA_ACK_ZERO,      // over if the lowest bit is 0
	SETA_COUNTERS, SETA_LOCKS,  // the coins'; the second with the slots' locks
	SETA_ORDER,         // of the layers and sprites, with the samples' bank
	SETA_LOGIC_SET, SETA_PRIZE, SETA_GUN_SET, SETA_RACE_OUT,
	SETA_LATCH, SETA_LATCH_HIGH,  // to the sound's processor
	SETA_ONE_LINE,      // crazyfgt's EEPROM
	SETA_PLACE_HIGH,    // the first of the sprites' registers, on the bus's upper half
	SETA_LINE_BYTES, SETA_PLACE_BYTES,  // the places down and the registers in every other word's upper byte
	SETA_VOICES,        // the bank of the MSM6295's upper half
	SETA_KINDS,
};
struct SetaArea {
	uint32_t at, end;   // the last byte
	uint8_t kind, n;    // enum SetaKind
};

enum SetaPort { SETA_P1, SETA_P2, SETA_COINS, SETA_P3, SETA_P4, SETA_EXTRA, SETA_FIGHT_COINS, SETA_FIGHT_MORE, SETA_FIGHT_KEYS, SETA_RACE_COINS, SETA_RACE_SERVICE, SETA_PORTS_ALL };

enum SetaAsks {         // when the 68000 is interrupted
	SETA_BLANK,         // at the blank's start only
	SETA_TWICE_1_2,     // at line 240 and at line 112
	SETA_TWICE_2_4,
	SETA_RACE,          // at many lines
	SETA_EVERY_32,      // at every 32nd line and at the blank
};
enum SetaColors { SETA_NO_LAYERS, SETA_ONE_LAYER, SETA_FOURS, SETA_SIX_OR_FOUR, SETA_SIXES, SETA_SIXES_BY_64, SETA_SIXES_BY_64_OTHER, SETA_SIX_AND_FOUR, SETA_SIXES_APART, SETA_ONE_OF_8 };
enum SetaHas {
	SETA_HOLDS = 1,         // the blank's interrupt lasts until the program ends it
	SETA_TWO_SPEAKERS = 2,
	SETA_COPIES = 4,        // the sprites are copied at the blank
	SETA_COPIES_FIRST = 8,  // before MAME makes the picture
	SETA_TURNED = 0x10,     // the layers are turned over when the sprites aren't
	SETA_BANKS = 0x20, SETA_LONG_BANKS = 0x40,  // of samples: 256 KB of the chip's megabyte, or half of it
	SETA_NO_SOUND = 0x80,   // no X1-010
};

enum { SETA_MAPS = 5 };
struct SetaMachine {
	const char* name;                       // in MAME's list
	const struct SetaArea* maps[SETA_MAPS]; // a later one goes before an earlier one
	uint32_t hertz;                         // of the 68000
	uint32_t rate;                          // pictures in 10,000 seconds
	uint32_t soundHertz;                    // of the X1-010
	uint8_t asks, blank;                    // enum SetaAsks, and the level at the blank's start (0: none)
	uint8_t colors;                         // enum SetaColors
	uint8_t has;                            // enum SetaHas
	uint16_t left, top, width, height;      // what is seen
	int8_t across, acrossTurned;            // the sprites are this far to the right
	int16_t layers, layersTurned;           // and the layers
};
extern const struct SetaMachine setaMachines[];
extern const unsigned setaMachineCount;

#endif
