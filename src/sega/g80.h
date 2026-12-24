/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// What all of Sega's G-80 boards have, be their picture made of dots or of lines: a chip against copies on the processor's board, and the
// order in which the inputs are read.

#ifndef ARQCADE_G80_H
#define ARQCADE_G80_H

#include <stdint.h>

// Where the instruction LD (nn),A (32) really writes: the chip changes the address' lower byte, in one of four ways that go by where the
// instruction is. `chip` is the last two digits of its number, 315-00xx, or 0 for a board without one.
uint8_t g80Scrambled(unsigned chip, uint16_t instruction, uint8_t low);
// For a write to an address while the Z80 runs: the address as the chip leaves it
struct ArcZ80Bus;
uint16_t g80Address(unsigned chip, const struct ArcZ80Bus* bus, uint16_t address);

// 32 switches in four rows of eight, D7D6, D5D4, D3D2 and D1D0: each of the four input ports has two of every row.
uint8_t g80Inputs(const uint8_t rows[4], unsigned port);

#endif
