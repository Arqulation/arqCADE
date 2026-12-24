/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas16b_isgsm.cpp (BSD-3-Clause). */

// The ports of a System 16B whose games come on cards (see isgcard.c)

#ifndef ARQCADE_SEGA_ISGCARD_H
#define ARQCADE_SEGA_ISGCARD_H

#include "../board.h"

enum { ISG_CARD_PLACES = 4 };  // the objects', the tiles', the Z80's and the 68000's

struct IsgCard {                        // part of a board's state
	uint32_t at, to, answer;            // the card's byte that was read last, and where the last one went
	uint16_t atHigh, toHigh, askedHigh;
	uint8_t kind, mode;
	uint8_t runs, bit, byte, repeats;   // which of the next eight bytes stand alone, how many of those bits are gone, and the byte that comes again
};
struct IsgCardTo {                      // a memory that the port writes to
	uint8_t* data;
	uint32_t size;
	void (*changed)(uint32_t at);       // may be NULL
};

bool isgCardLoad(const char* init, struct ArcMemory* bios, struct ArcMemory* card, const struct IsgCardTo* to);  // puts both in order; to: ISG_CARD_PLACES
void isgCardPower(struct IsgCard* c);
void isgCardWrite(struct IsgCard* c, unsigned at, uint16_t data);  // at: E00000 on from 0, E80000 on from 10
uint16_t isgCardRead(struct IsgCard* c, unsigned at, uint16_t switches);
void isgCardLoaded(struct IsgCard* c);

#endif
