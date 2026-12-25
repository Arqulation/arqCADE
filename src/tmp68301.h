/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/m68000/tmp68301.cpp (BSD-3-Clause). */

// What Toshiba's TMP68301 has beside its 68000, in the last kilobyte of the address space: an interrupt controller with three pins, a parallel port of
// sixteen lines, three timers and three serial lines. Of the timers, those that count the 68000's clock over and over are here; of the serial lines, the
// time that sending takes (nothing is connected to them). Times are in the 68000's cycles from the frame's start.

#ifndef ARQCADE_TMP68301_H
#define ARQCADE_TMP68301_H

#include <stdbool.h>
#include <stdint.h>

enum { TMP68301_AT = 0xFFFC00, TMP68301_WORDS = 0x130, TMP68301_LINES = 3 };
struct Tmp68301 {                       // part of a board's state
	int64_t total;                      // cycles before this frame
	int64_t due[TMP68301_LINES];        // when each timer comes to its end, or INT64_MAX; these four count from the start of it all
	int64_t counted[TMP68301_LINES];    // up to when it has counted
	int64_t starts[TMP68301_LINES];     // when each serial line takes the next byte, or INT64_MAX
	int64_t free[TMP68301_LINES];       // and when the one before is out
	uint32_t asked;                     // the interrupts, a bit for each vector
	uint16_t regs[TMP68301_WORDS];
	uint8_t pins;                       // the lines from outside that are on
	uint8_t serial[TMP68301_LINES];     // what each serial line asks for
	uint8_t spare[4];
};
struct Tmp68301Port {                   // the parallel port; either may be NULL
	uint16_t (*in)(void);
	void (*out)(uint16_t data);         // the lines that are outputs
};

void tmp68301Power(struct Tmp68301* t);
void tmp68301Reset(struct Tmp68301* t);
void tmp68301To(struct Tmp68301* t, int64_t now);
// at: the word's address. After tmp68301To; the level may be another one afterwards
uint16_t tmp68301Read(struct Tmp68301* t, const struct Tmp68301Port* port, uint32_t at, int64_t now);
void tmp68301Write(struct Tmp68301* t, const struct Tmp68301Port* port, uint32_t at, uint16_t data, uint16_t mask, int64_t now);
void tmp68301Pin(struct Tmp68301* t, unsigned pin, bool on);
int tmp68301Level(const struct Tmp68301* t);
int tmp68301Vector(struct Tmp68301* t);           // the 68000 takes the interrupt
int64_t tmp68301Next(const struct Tmp68301* t);   // when it may ask by itself next, or INT64_MAX
void tmp68301Frame(struct Tmp68301* t, int64_t cycles);
void tmp68301Loaded(struct Tmp68301* t);

#endif
