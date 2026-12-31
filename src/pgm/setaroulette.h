/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/seta.cpp (BSD-3-Clause). */

// The cabinet's side of setaroul: a betting table below the screen, which is a touch panel of 26 columns and 8 rows, a slot whose coins pass two
// sensors, and a hopper. The table is drawn under the picture, where the player points at it. Times are the board's ticks from the frame's start.

#ifndef ARQCADE_SETAROULETTE_H
#define ARQCADE_SETAROULETTE_H

#include <stdint.h>

#include "../ticket.h"

struct SetaRoulette {        // part of a board's state
	int64_t coin;            // when a coin fell into the slot
	struct ArcTicket hopper;
	uint8_t falling;         // it is on its way
	uint8_t coinHeld;        // the slot's switch as it was
	uint8_t column;          // which of the table's the program reads
	uint8_t pay, lamps;      // its two registers
	uint8_t touched, row;    // the field that is touched: its column, from 1 on (0: none), and its row
	uint8_t spare;
};

void setaRouletteLoad(uint64_t base);  // ticks a second
void setaRoulettePower(struct SetaRoulette* r);
void setaRouletteTouch(struct SetaRoulette* r);  // at a frame's start: where the player points
uint16_t setaRouletteRead(const struct SetaRoulette* r, unsigned word, int64_t ticks);
void setaRouletteWrite(struct SetaRoulette* r, unsigned word, uint16_t data, uint16_t mask, int64_t ticks);
void setaRouletteShow(const struct SetaRoulette* r, uint32_t behind);  // the table, and nothing but one color above it while the program has the picture off
void setaRouletteFrame(struct SetaRoulette* r, uint64_t ticks);
void setaRouletteLoaded(struct SetaRoulette* r);

#endif
