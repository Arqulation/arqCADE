/* Copyright (c) David Haywood, Xing Xing, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2.cpp (BSD-3-Clause). */

// kov3's program ROM: a module with a flash ROM behind a logic chip. Until it is unlocked its words lie at other addresses and are xored. The main
// processor speaks to the chip by a clock and a data line for each direction: it sends an order and eight bytes, and gets eight back with their sum. Then
// it writes parts of the module's key into the ROM's area, reads the ROM's checksum there, and has the ROM as it should be.
//
// How the key makes the two numbers that the ROM is scrambled with isn't known: they are listed with it.

#ifndef ARQCADE_PGM2MODULE_H
#define ARQCADE_PGM2MODULE_H

#include <stdbool.h>
#include <stdint.h>

struct Pgm2ModuleKey {
	const char* init;            // MAME's name for it
	uint8_t key[8], sum[8];
	uint32_t address;            // what a word's address is xored with
	uint16_t data;
};
struct Pgm2Module {              // part of a board's state
	uint8_t bits;                // of the order and its answer: how many have gone over the lines
	uint8_t clock, out;          // the lines as they are
	uint8_t sums;                // its checksum is in the ROM's place
	uint8_t open;                // the ROM can be read
	uint8_t got[10], answer[9];
};
const struct Pgm2ModuleKey* pgm2ModuleKey(const char* init);  // or NULL
void pgm2ModuleSums(struct Pgm2ModuleKey* k, const uint8_t* rom, uint32_t size);  // those of a ROM that is as an open module shows it
void pgm2ModulePower(struct Pgm2Module* m);
void pgm2ModuleLines(struct Pgm2Module* m, const struct Pgm2ModuleKey* k, bool data, bool clock);
void pgm2ModuleWrite(struct Pgm2Module* m, const struct Pgm2ModuleKey* k, uint16_t data);
uint16_t pgm2ModuleSum(struct Pgm2Module* m, const struct Pgm2ModuleKey* k, unsigned word);  // word: 1 to 4, from the ROM's start on
void pgm2ModuleOpen(const struct Pgm2ModuleKey* k, const uint8_t* from, uint8_t* to, uint32_t size);
void pgm2ModuleLoaded(struct Pgm2Module* m);

#endif
