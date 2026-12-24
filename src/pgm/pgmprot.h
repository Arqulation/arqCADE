/* Copyright (c) David Haywood, ElSemi, Olivier Galibert, iq_132
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs022.cpp, igs025.cpp, igs028.cpp, pgmprot_igs025_igs012.cpp, pgmprot_igs025_igs022.cpp, pgmprot_igs025_igs028.cpp and
 * pgmprot_orlegend.cpp (BSD-3-Clause). */

// The protection chips on the PGM's cartridges that have no processor of their own to run. None of them has been opened: all of this is what the games
// were seen to ask for.
//
// ASIC 3 and the 025 are state machines on two addresses, a register's number and its data. The program feeds them bytes and compares what they
// make of them. The 022 and the 028 share 16 KB of RAM with the 68000. They copy blocks of a ROM of their own to it, decrypted, and calculate with a
// few numbers; the 025 passes the command on.

#ifndef ARQCADE_PGMPROT_H
#define ARQCADE_PGMPROT_H

#include <stdbool.h>
#include <stdint.h>

enum PgmProt { PGM_FREE, PGM_ASIC3, PGM_025_012, PGM_025_022, PGM_025_028 };
enum { PGMPROT_RAM = 0x2000, PGMPROT_TABLE = 0xEC, PGMPROT_REGISTERS = 0x300, PGMPROT_STACK = 0x100 };

struct PgmProtState {                     // part of a board's state
	uint16_t ram[PGMPROT_RAM];            // what the 022 or the 028 shares with the 68000
	uint32_t registers[PGMPROT_REGISTERS], stack[PGMPROT_STACK];
	uint16_t stackAt;
	uint16_t reg;                         // the register that the data's address means
	uint16_t hold, mix;                   // what the bytes given so far have become, and what goes into it from the table
	uint16_t counter, swap, given;
	uint8_t mixAt, answer, answer3;
	uint8_t latch[3], looks;              // ASIC 3's
	uint8_t spare[3];
};
struct PgmProtOf {                        // what doesn't change
	enum PgmProt kind;
	const uint8_t* rom;                   // the 022's or the 028's, 64 KB
	uint32_t id;                          // the four bytes the 025 gives to know the game by
	uint8_t region;
	uint8_t table[PGMPROT_TABLE];
};

// The 025's table for a region is in the game's program too, mixed with its warning text. False when this program has none for it: then the table stays empty
// (and the 68000 will find that). few: the regions are killbld's six
bool pgmProtTable(struct PgmProtOf* of, const uint8_t* program, uint32_t size, bool few);
enum PgmCipher { PGM_PLAIN, PGM_DRGW2, PGM_KILLBLD, PGM_DRGW3 };
void pgmProtDecrypt(uint8_t* program, uint32_t size, enum PgmCipher how);
void pgmProtPower(struct PgmProtState* p, const struct PgmProtOf* of);
uint16_t pgmProtRead(struct PgmProtState* p, const struct PgmProtOf* of, bool data);
void pgmProtWrite(struct PgmProtState* p, const struct PgmProtOf* of, bool data, uint16_t value);
void pgmProtLoaded(struct PgmProtState* p);

#endif
