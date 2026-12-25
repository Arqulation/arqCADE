/* Copyright (c) Ed Bernard, Jonathan Gevaryahu, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/s14001a.cpp (BSD-3-Clause). */

// Silicon Systems' S14001A, which says one of 64 words out of a ROM of 4 KB. The ROM has two bits for each step of the sound: which way, and how far, its
// level goes from 0 to 15. A word is a list of parts. Of one with voice each period is 32 steps out of the ROM, the same backwards and 64 of silence, and is
// said several times over.

#ifndef ARQCADE_S14001A_H
#define ARQCADE_S14001A_H

#include <stdbool.h>
#include <stdint.h>

enum { S14001A_ROM = 0x1000, S14001A_LEVEL = 4096 };  // (what 32768 is by the level's 8)
struct S14001a {                  // part of a board's state
	uint16_t at;                  // the byte of the ROM that it reads next
	uint16_t list;                // where the next part of the word stands
	uint16_t piece;               // eight bytes of the sound,
	uint8_t step;                 // and which of their 32 steps
	uint8_t length;               // quarters of a period, in bits 0 and 1; above them how often a period has been said, and how many of them
	uint8_t last, voiced, silent, again;  // of the part: the word ends with it; how often a period is said
	uint8_t was;                  // the two bits before
	uint8_t level, heard;         // the level, and what is at its pin
	uint8_t state;                // enum State in s14001a.c
	uint8_t half;                 // of a step, which takes two clocks
	uint8_t word, start, busy;    // pins
	uint8_t spare[2];
};
void s14001aPower(struct S14001a* s);
void s14001aWord(struct S14001a* s, uint8_t word);
void s14001aStart(struct S14001a* s, bool on);  // it speaks once this goes low again
int s14001aClock(struct S14001a* s, const uint8_t* rom);  // one more: its level from -7 to 8
void s14001aLoaded(struct S14001a* s);

#endif
