/* Copyright (c) Aaron Giles, smf, m1macrophage
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/sente6vb.cpp and devices/machine/6850acia.cpp (BSD-3-Clause). */

// Sente's sound board 6VB: a Z80 that plays six CEM3394s (cem3394.h), of which a serial line between two 6850s asks it. Times are ticks of 40 MHz
// from the frame's start, whose length has to be a whole number of SENTE_UNIT.

#ifndef ARQCADE_SENTE6VB_H
#define ARQCADE_SENTE6VB_H

#include <stdbool.h>
#include <stdint.h>

enum {
	SENTE_HERTZ = 40000000, SENTE_SAMPLE = 440, SENTE_UNIT = 1760,  // of time: a second, a sample, and what all its clocks go into
	SENTE_SLICE = 640,                                              // as long as the two sides may run one after the other: a byte takes longer
};

struct SenteSerial {          // a 6850, part of a board's state
	int64_t sends, free;      // when the byte that waits goes out, and when the next can
	int64_t comes[2];         // when bytes have come in whole
	uint8_t coming[2];
	uint8_t control, waits, got, in, missed, lost;
	// waits: for its turn to be sent; got: what came, in: it wasn't read yet; missed: another came since, lost: the program reads of it
};
enum SenteSide { SENTE_BOARD, SENTE_GAME };

void senteSerialPower(struct SenteSerial* s);
uint8_t senteSerialRead(struct SenteSerial* s, unsigned port);
void senteSerialWrite(struct SenteSerial* s, enum SenteSide side, unsigned port, uint8_t data, int64_t now);
int64_t senteSerialNext(const struct SenteSerial* s);  // when something happens in it
void senteSerialTo(struct SenteSerial* s, enum SenteSide side, struct SenteSerial* other, int64_t now);
bool senteSerialAsks(const struct SenteSerial* s);     // for an interrupt
void senteSerialFrame(struct SenteSerial* s, int64_t ticks);
void senteSerialLoaded(struct SenteSerial* s);

extern struct SenteSerial senteLine;                   // the sound board's
extern uint8_t senteRam[0x4000];
void senteLoad(const uint8_t* program);                // 8 KiB; after the board's own part of the state
void sentePower(double mixRate);
void senteTo(int64_t ticks, struct SenteSerial* game);
void senteFrame(int64_t ticks, int32_t* sums, unsigned samples);

#endif
