/* Copyright (c) Angelo Salese, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/ms1_gatearray.cpp (BSD-3-Clause). */

// Jaleco's gate arrays between a 68000 and its program, on Mega System 1 and its driving games: the program's data lines are crossed, in another way for
// each quarter of its first 256 KiB, and a sequence of words that is written to the ROM turns 64 bytes of it into a word of the array's own.

#ifndef ARQCADE_IREM_JALGATE_H
#define ARQCADE_IREM_JALGATE_H

#include <stdbool.h>
#include <stdint.h>

enum JalGateKind { JAL_PLAIN, JAL_D65006, JAL_GS88000, JAL_UNKNOWN, JAL_KINDS };  // (none; the third answers nothing)
enum { JAL_GATED = 0x40000, JAL_GATE_WORDS = 8 };                                   // the bytes of the program that it lies before
struct JalGate {                                                                   // part of a board's state
	uint16_t words[JAL_GATE_WORDS];                                                // what it was sent
	uint8_t answers, spare[7];
};

void jalUncross(enum JalGateKind kind, uint16_t* program, uint32_t size);          // size: in bytes
bool jalGateWrite(struct JalGate* g, enum JalGateKind kind, uint32_t address, uint16_t data, uint16_t mask);  // whether what is read changes by it
uint32_t jalGatePlace(const struct JalGate* g);                                    // the first of the 64 bytes, while it answers
bool jalGateRead(const struct JalGate* g, enum JalGateKind kind, uint32_t address, uint16_t* data);  // whether it is the one that answers there

#endif
