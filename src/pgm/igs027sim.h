/* Copyright (c) David Haywood, ElSemi, Xing Xing
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgmprot_igs027a_type1.cpp (BSD-3-Clause). */

// The orders of cartridges whose 027A has a ROM that nobody has read out yet, answered as the games were seen to want them. The 68000 writes a number and
// then an order, both xored with a key that goes on by one with each order, and reads the answer's two halves with the same key.

#ifndef ARQCADE_IGS027SIM_H
#define ARQCADE_IGS027SIM_H

#include <stdbool.h>
#include <stdint.h>

enum Igs027Game { SIM_DDP3, SIM_KOV, SIM_PY2K2, SIM_PSTARS, SIM_OLDSPLUS, SIM_PUZZLI2 };
enum { SIM_COLUMNS = 8, SIM_ROWS = 10, SIM_GIVEN = 14 };

struct Igs027Sim {               // part of the state
	uint32_t slots[0x100], answer;
	uint16_t notes[0x100];       // numbers kept until another order wants them, by the order that brought them
	uint16_t counters[0x10];     // pstar's
	uint16_t number, key, region;
	uint16_t spriteBase, spriteAt, spriteLast;  // py2k2's
	// puzzli2's: a level comes in as a packed stream and goes out as columns of things
	uint16_t level[SIM_COLUMNS][SIM_ROWS], given[SIM_GIVEN];
	uint16_t rows;               // which of the column's rows have something
	uint8_t stage, use, from, step, high, columns, column, row, left, taken, read, spare[3];
};

void igs027SimPower(struct Igs027Sim* s);
uint16_t igs027SimRead(const struct Igs027Sim* s, unsigned at);                             // at: 0 the answer's low half, 1 its high half
void igs027SimWrite(struct Igs027Sim* s, enum Igs027Game game, unsigned at, uint16_t data, uint8_t region);
uint16_t igs027SimShared(struct Igs027Sim* s, enum Igs027Game game, unsigned word, uint8_t region);  // the RAM both have
void igs027SimLoaded(struct Igs027Sim* s);

#endif
