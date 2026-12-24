/* Copyright (c) Jonathan Gevaryahu, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taitocchip.cpp (BSD-3-Clause). */

// Taito's TC0030CMD, the "C-Chip": an NEC uPD78C11 with a ROM that is the same in every one, 8 KiB of a game's own program,
// 8 KiB of RAM and a gate array, in one package. The board's 68000 sees the RAM in pages of 1 KiB, and what the program there
// has made of it.

#ifndef ARQCADE_CCHIP_H
#define ARQCADE_CCHIP_H

#include "../board.h"

struct CchipWires {
	uint8_t (*in)(unsigned n);              // what its ports A, B and C are wired to (0 to 2), and its eight analog inputs, a bit each (3)
	void (*out)(unsigned n, uint8_t data);  // what it gives out on them
};

// hertz: of its crystal pins. Has its state kept. False with no file of its ROM, and why in problem. wires: NULL for none
bool cchipLoad(uint64_t hertz, uint64_t ticksSecond, const struct CchipWires* wires, char* problem, size_t size);
void cchipUnload(void);
void cchipPower(void);
void cchipLoaded(void);            // after a state is put back
void cchipTo(uint64_t ticks);      // runs it; before those below, to the time they are at
uint8_t cchipRead(unsigned n);     // n: a byte's number from the chip's first address, 0 to 7FF
void cchipWrite(unsigned n, uint8_t data);
void cchipInterrupt(void);         // the short pulse that the picture's blank gives it
void cchipFrame(uint64_t ticks);   // to the frame's end

#endif
