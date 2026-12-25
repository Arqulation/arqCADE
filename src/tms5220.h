/* Copyright (c) Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Couriersud, Raphael Nabet, Michael Zapf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/tms5220.cpp (BSD-3-Clause). */

// Texas Instruments' TMS5220, TMS5220C and TMS5200, which speak what a processor writes into them, 16 bytes ahead, or what a ROM of their own holds.
// The processor writes and reads over eight lines with two strobes, RS and WS, and waits for READY; or it writes without them, where a board does so.

#ifndef ARQCADE_TMS5220_H
#define ARQCADE_TMS5220_H

#include "board.h"
#include "tispeech.h"

enum { TMS5220_CLOCKS = 80, TMS5220_BYTES = 16, TMS5220_WS = 1, TMS5220_RS = 2 };  // clocks to a sample; the strobes, which are high at rest

struct Tms5220 {                 // part of a board's state
	int64_t at;                  // how far it has run, in clocks from the frame's start
	int64_t serves;              // when it takes or gives what a strobe asked for
	struct TiVoice voice;
	uint8_t bytes[TMS5220_BYTES], first, count, taken;  // what it is to say; taken: bits of the first byte
	uint8_t part;                // clocks since the last sample
	uint8_t outside;             // it speaks what is written
	uint8_t low, empty, talked;  // those bytes run low, or have run out; whether it spoke when they were last looked at
	uint8_t irq, ready;
	uint8_t strobes, strobed;    // strobed: they are in use on this board
	uint8_t written, latched, status;
	uint8_t command;             // one that waits until it has spoken
	uint8_t rate;                // the TMS5220C's
	uint8_t byte, hasByte;       // read out of its ROM
	uint8_t spare[5];
};
struct Tms5220Wiring {
	enum TiKind kind;
	bool isC;                    // the TMS5220C, which can speak faster
	unsigned (*bit)(void);       // the next bit out of its ROM, and four bits of where that is to be; or NULL
	void (*address)(uint8_t data);
};

void tms5220Power(struct Tms5220* t);
void tms5220To(struct Tms5220* t, const struct Tms5220Wiring* w, int64_t clock, struct ArcStream* s);  // before anything is written or read
void tms5220Strobes(struct Tms5220* t, uint8_t strobes);
void tms5220Write(struct Tms5220* t, const struct Tms5220Wiring* w, uint8_t data);
uint8_t tms5220Read(struct Tms5220* t);
bool tms5220Ready(const struct Tms5220* t);
static inline bool tms5220Irq(const struct Tms5220* t) {
	return t->irq;
}
int64_t tms5220Next(const struct Tms5220* t);  // when READY or its interrupt may change by themselves
void tms5220Frame(struct Tms5220* t, int64_t clocks);
void tms5220Loaded(struct Tms5220* t, const struct Tms5220Wiring* w);

#endif
