/* Copyright (c) David Haywood, Xing Xing, Andreas Naive, Miodrag Milanovic
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2.cpp and pgm2_memcard.cpp (BSD-3-Clause). */

// The PGM2's reader for chip cards. A small processor (an R5F21256SN) stands between the main one and four slots; its program isn't dumped, so its orders
// are answered here as they are known from the main processor's side. It is asked by registers and an interrupt, answers by another, and the bytes of a
// card go through a RAM of two banks, of which each side has one.
//
// A card is a Siemens SLE 4442: 256 bytes, of which the first 32 can be made read-only one by one, and a code of three bytes that has to be given before
// anything can be written, with three attempts.

#ifndef ARQCADE_PGM2CARD_H
#define ARQCADE_PGM2CARD_H

#include <stdbool.h>
#include <stdint.h>

enum { PGM2_SLOTS = 4, PGM2_READER_REGS = 8, PGM2_SHARED = 0x80 };
struct Pgm2Card {                // the bytes of a card, as MAME's files have them
	uint8_t data[0x100];
	uint8_t writable[4];         // a bit for each of the first 32
	uint8_t attempts, code[3];
};
struct Pgm2Reader {              // part of a board's state
	int64_t due;                 // when it asks for the interrupt, in the main processor's cycles from the frame's start; 0: it doesn't
	uint32_t reg[PGM2_READER_REGS];
	uint32_t result[2];
	uint8_t shared[2][PGM2_SHARED];
	uint8_t order;               // the one whose answer is to come
	uint8_t bank;                // which half of the shared RAM the main processor has
	uint8_t in, open;            // slots that have a card, and cards whose code was given
	uint8_t spare[4];
};

// What the main processor writes, at a time in cycles of `hertz`. True: its interrupt line falls.
bool pgm2ReaderWrite(struct Pgm2Reader* r, struct Pgm2Card* cards, unsigned reg, uint32_t data, uint32_t mask, int64_t now, uint32_t hertz);

#endif
