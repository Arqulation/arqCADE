/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/t11/t11.cpp and t11ops.hxx (BSD-3-Clause). */

// DEC's T-11 (DCT11), a PDP-11 on one chip: eight registers of 16 bits, of which the last two are the stack pointer and the place in the program, and
// eight ways to say where an instruction's numbers are. Its words are little-endian, and one at an odd address is the one before it.
//
// It is used as the Z80 is (board.h). Times are in its clock's cycles, of which the shortest instruction takes twelve. Its trace trap, its halt and
// power-fail pins and its waits for DMA aren't here: no board uses them.

#ifndef ARQCADE_CPUT11_H
#define ARQCADE_CPUT11_H

#include <stdbool.h>
#include <stdint.h>

struct ArcT11 {                  // part of a board's state
	int64_t clock, event;        // in its own cycles, from the frame's start; while it runs, clock is where its instruction ends
	uint16_t r[8];
	uint16_t psw;                // its priority (bits 5 to 7), and N, Z, V and C
	uint16_t start;              // where it begins after a reset, which its mode word says
	uint8_t lines;               // its interrupt, a number from 0 (none) to 15 (the first of all) on four pins, CP3 to CP0
	uint8_t vectored;            // /VEC is low: `acknowledge` says where the interrupt's routine is
	uint8_t held;                // held in reset
	uint8_t waits;               // after WAIT, for an interrupt
	uint8_t spare[4];
};
struct ArcT11Bus {
	const uint8_t* read[256];    // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t* write[256];
	uint16_t (*readOther)(uint16_t address, uint16_t mask);  // an even address, and which of its two bytes are wanted
	void (*writeOther)(uint16_t address, uint16_t data, uint16_t mask);
	void (*event)(int64_t now);  // called when the clock gets to ArcT11.event, which it sets anew
	uint8_t (*acknowledge)(unsigned lines);  // an interrupt is taken; gives its vector, if /VEC is low; may be NULL
	void (*reset)(void);         // the program resets what is on its bus; may be NULL
};

void arcT11Map(struct ArcT11Bus* b, uint16_t start, uint16_t end, const void* read, void* write);  // whole pages; end: the last byte
void arcT11Power(struct ArcT11* p, uint16_t mode);  // the mode word that is on its bus when it starts
void arcT11Reset(struct ArcT11* p);
void arcT11Run(struct ArcT11* p, const struct ArcT11Bus* b, int64_t until);  // may be called from another's bus, never its own
void arcT11Frame(struct ArcT11* p, int64_t cycles);
void arcT11Loaded(struct ArcT11* p);

#endif
