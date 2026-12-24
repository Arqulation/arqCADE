/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * Its status and interrupts, drums and samples are after ymfm's model of it (ymfm_opn.cpp and ymfm_adpcm.cpp, BSD-3-Clause). */

// Yamaha's YM2608: six FM channels and two timers of the OPN family, a PSG as General Instrument's, six drums out of a ROM of its own, and a channel of
// samples of any pitch out of the board's memory. Times are in its clocks from the frame's start. The PSG's two ports are the board's to look at: what is
// written to registers 0E and 0F.

#ifndef ARQCADE_YM2608_H
#define ARQCADE_YM2608_H

#include "board.h"
#include "deltat.h"

#include "opn.h"
#include "ssg.h"

// Clocks to a sample in each stream. (A program can have the FM's come two or three times as often: its stream's rate then follows.)
enum { YM2608_FM = 144, YM2608_PSG = SSG_SAMPLE };
enum { YM2608_DRUMS = 0x2000 };
struct Ym2608Rom {
	const uint8_t* drums;        // its own ROM, or NULL
	struct DeltaTMemory samples;
};
struct Ym2608 {                  // part of a board's state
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

void ym2608Power(struct Ym2608* y);  // before its streams are set
// Runs it. A PSG channel at its loudest is 16,384.
void ym2608To(struct Ym2608* y, const struct Ym2608Rom* rom, int64_t clock, struct ArcStream* fm, struct ArcStream* psg);
void ym2608Write(struct Ym2608* y, const struct Ym2608Rom* rom, unsigned port, uint8_t data, int64_t now);  // after ym2608To, as the two below
uint8_t ym2608Read(struct Ym2608* y, const struct Ym2608Rom* rom, unsigned port, int64_t now);
bool ym2608Irq(const struct Ym2608* y);
int64_t ym2608Next(const struct Ym2608* y);  // the first time it can ask for an interrupt, or an earlier one; INT64_MAX for none
void ym2608Frame(struct Ym2608* y, int64_t cycles);
void ym2608Loaded(struct Ym2608* y);

#endif
