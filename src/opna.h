/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * Its status and interrupts, drums and samples are after ymfm's model of it (ymfm_opn.cpp and ymfm_adpcm.cpp, BSD-3-Clause). */

// Yamaha's YM2608: six FM channels and two timers of the OPN family, a PSG as General Instrument's, six drums out of a ROM of its own, and a channel of
// samples of any pitch out of the board's memory. Times are in its clocks from the frame's start. The PSG's two ports are the board's to look at: what is
// written to registers 0E and 0F.

// (ym2610.c has a YM2608 as well, made at the same time by itself: one of the two is to go.)

#ifndef ARQCADE_OPNA_H
#define ARQCADE_OPNA_H

#include "board.h"
#include "deltat.h"

#include "opn.h"
#include "ssg.h"

// Clocks to a sample in each stream. (A program can have the FM's come two or three times as often: its stream's rate then follows.)
enum { OPNA_FM = 144, OPNA_PSG = SSG_SAMPLE };
enum { OPNA_DRUMS = 0x2000 };
struct OpnaRom {
	const uint8_t* drums;        // its own ROM, or NULL
	struct DeltaTMemory samples;
};
struct Opna {                  // part of a board's state
	struct Opn fm;
	struct Ay8910 psg;
	struct Ssg ssg;
	struct DeltaT samples;
	int64_t fmAt;                // how far its FM, its drums and its samples have run
	int64_t busy;                // until when it says it is
	struct {
		uint32_t place;
		int32_t level, step;
		uint8_t playing, nibble, byte, spare;
	} drums[6];
	uint8_t drumRegister[16];
	uint16_t address;
	uint8_t divider;             // how its clock is divided for the FM and the PSG: 0 by 6 and 4, as after a reset, 1 by 3 and 2, 2 by 2 and 1
	uint8_t streamed;            // the one that the FM's stream has its rate for
	uint8_t asks, hides;         // which of its flags ask for an interrupt, and whether all six FM channels play (bit 7); those that never show
	uint8_t spare[2];
};

void opnaPower(struct Opna* y);  // before its streams are set
// Runs it. A PSG channel at its loudest is 16,384.
void opnaTo(struct Opna* y, const struct OpnaRom* rom, int64_t clock, struct ArcStream* fm, struct ArcStream* psg);
void opnaWrite(struct Opna* y, const struct OpnaRom* rom, unsigned port, uint8_t data, int64_t now);  // after opnaTo, as the two below
uint8_t opnaRead(struct Opna* y, const struct OpnaRom* rom, unsigned port, int64_t now);
bool opnaIrq(const struct Opna* y);
int64_t opnaNext(const struct Opna* y);  // the first time it can ask for an interrupt, or an earlier one; INT64_MAX for none
void opnaFrame(struct Opna* y, int64_t cycles);
void opnaLoaded(struct Opna* y);

#endif
