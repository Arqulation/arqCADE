/* Copyright (c) David Haywood, ElSemi, Xing Xing
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgmprot_igs027a_type1.cpp, pgmprot_igs027a_type2.cpp and pgmprot_igs027a_type3.cpp (BSD-3-Clause). */

// IGS's 027A on the PGM's later cartridges: an ARM7 with 16 KB of ROM and some RAM in the chip. The 68000 gives it orders through a latch and a piece of
// RAM that they share. Three kinds are known by the numbers of their silicon. On the first it calculates a few things for the game; on the second it has a
// program ROM on the cartridge too; on the third it runs the game, and the 68000 has the picture and the controls.
//
// Where the ROM inside isn't dumped the orders themselves are answered (igs027sim.c).

#ifndef ARQCADE_IGS027_H
#define ARQCADE_IGS027_H

#include "../board.h"

enum Igs027 { IGS027_NONE, IGS027_E, IGS027_F, IGS027_G, IGS027_ALIKE };  // 55857E, 55857F, 55857G, and what stands in for one

// The set's cartridge by the name of its init in MAME: takes the ciphers and turned wires out of its ROMs, and makes the chip and its part of the state.
// ticks: the time's unit in a second. program: the 68000's as its bytes lie in the ROM
bool igs027Load(enum Igs027 kind, uint32_t hertz, uint32_t ticks, uint8_t* program, uint32_t programSize, char* problem, size_t size);
bool igs027PictureIrq(void);  // whether MAME gives this cartridge the second interrupt of each picture
void igs027Power(void);
// The 68000's bus: whether an address is the chip's, and its accesses at a time from the frame's start on
bool igs027Has(uint32_t address);
uint16_t igs027Read(uint32_t address, uint16_t mask, uint64_t now);
void igs027Write(uint32_t address, uint16_t data, uint16_t mask, uint64_t now);
void igs027To(uint64_t now);
void igs027Frame(uint64_t ticks);
void igs027Loaded(void);
void igs027Map(struct Arc68kBus* b, const uint8_t* program, uint32_t last);  // the 68000's program: up to last, where this cartridge doesn't have it otherwise
struct ArcWork igs027Shared(uint32_t size);  // the RAM of the second kind, for arcWatched

#endif
