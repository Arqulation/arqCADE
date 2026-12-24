/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/dcs.cpp (BSD-3-Clause). */

// Midway's sound board of 1993 to 1997: an ADSP-2105 makes everything that is heard out of ROMs of up to 12 MiB, which it sees 4,096 words at a time
// and starts from; its second serial port sends a ring of its memory to a DAC by itself. Its external RAM is program and data at once. The game talks
// to it through two latches. There is one with 2,048 words of RAM (on two of them the latch is elsewhere) and one with 8,192.
// It takes its turns together with the game's processor (turns.h), in units of which each second has the same number.

#ifndef ARQCADE_MIDWAYDCS_H
#define ARQCADE_MIDWAYDCS_H

#include "turns.h"

#include <stddef.h>

enum DcsBoard { DCS_2K, DCS_2K_UART, DCS_8K };
struct DcsWiring {
	enum DcsBoard kind;
	int64_t units;                // to a second: a whole number for each of the 10 million cycles
	double gain;
	void (*answers)(bool there);  // a line that says that an answer waits; or NULL
};
enum { DCS_INPUT_EMPTY = 0x800, DCS_OUTPUT_EMPTY = 0x400 };

bool dcsLoad(const struct DcsWiring* w, char* problem, size_t size);  // its state is a part of its own; its ROMs are "dcs"
void dcsPower(void);
void dcsReset(void);
unsigned dcsCpus(struct TurnsCpu* cpus);
int64_t dcsNext(void);
void dcsHappen(int64_t now);
extern int64_t dcsFineUntil;      // up to when the turns have to be as short as they get

// From the game's processor, whose run has to end after this instruction where it writes or holds (at: the time)
void dcsWrite(uint16_t data, int64_t at);
void dcsHold(bool held, int64_t at);
uint16_t dcsRead(void);           // its answer, which counts as taken then
uint16_t dcsControl(void);        // which latches are empty

void dcsMix(int64_t frame, int32_t* sums, unsigned n);
void dcsFrame(int64_t frame);

#endif
