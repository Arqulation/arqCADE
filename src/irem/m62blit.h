/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A microcontroller that writes the map of one M62 board, which the Z80 tells by a RAM of both what to write: texts from a ROM of its
// own, the scores, the bars and the count, and a level column by column. Nobody has read its program: this does what the Z80 is seen
// to ask for, and the levels' tiles, whose place in the ROM isn't known, are only numbers.

#ifndef ARQCADE_M62BLIT_H
#define ARQCADE_M62BLIT_H

#include <stdbool.h>
#include <stdint.h>

enum { BLIT_SHARED = 0x800, BLIT_MAP = 0x4000 };
struct Blit {                       // part of a board's state
	uint8_t shared[BLIT_SHARED], map[BLIT_MAP];
	uint32_t score[2], best;
	uint16_t count;
	uint8_t lives, energy[2];       // the player's and the last enemy's
	uint8_t floor, floorState;
	uint8_t running;                // the Z80 has said that it may
	uint8_t level, spare[7];
	uint32_t drawn;                 // tiles of the level
	int64_t start;                  // when it began with them, in ticks from this frame's start; or BLIT_IDLE
};
#define BLIT_IDLE INT64_MIN

void blitPower(struct Blit* b);
uint8_t blitRead(struct Blit* b, unsigned n, int64_t now, uint32_t hertz);
void blitWrite(struct Blit* b, const uint8_t* rom, unsigned n, uint8_t data, int64_t now, uint32_t hertz);  // (the ROM: 64 KiB)
void blitTo(struct Blit* b, int64_t now, uint32_t hertz);

#endif
