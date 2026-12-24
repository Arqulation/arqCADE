/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Yamaha's YM2203: three FM channels and two timers of the OPN family, and a PSG as General Instrument's, on Arqulators'
// parts for both. Times are in its clocks from the frame's start.

#ifndef ARQCADE_YM2203_H
#define ARQCADE_YM2203_H

#include "board.h"

#include "opn.h"
#include "ssg.h"

// Clocks to a sample in each stream. (A program can have the FM's come two or three times as often: its stream's rate then follows.)
enum { YM2203_FM = 72, YM2203_PSG = SSG_SAMPLE };
struct Ym2203 {        // part of a board's state
	struct Opn fm;
	struct Ay8910 psg;
	struct Ssg ssg;
	int64_t fmAt;        // how far its FM has run
	int64_t busy;        // until when it says it is
	uint8_t address;
	uint8_t divider;     // how its clock is divided for the FM and the PSG: 0 by 6 and 4, as after a reset, 1 by 3 and 2, 2 by 2 and 1
	uint8_t streamed;    // the one that the FM's stream has its rate for
	uint8_t spare[5];
};

void ym2203Power(struct Ym2203* y);  // before its streams are set
void ym2203Reset(struct Ym2203* y);  // while the board runs
void ym2203To(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg);  // a PSG channel at its loudest is 16,384
// The same on a board that sets how loud each of the PSG's channels and the FM are, on the left and the right, in percent
void ym2203ToLevels(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg, const uint8_t (*percent)[2]);
// Or on one with a filter behind each of the PSG's channels (ssgToThrough)
void ym2203ToThrough(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg, SsgThrough* through, void* of);
void ym2203Write(struct Ym2203* y, unsigned port, uint8_t data, int64_t now);  // after ym2203To, as the two below
uint8_t ym2203Read(struct Ym2203* y, unsigned port, int64_t now);
bool ym2203Irq(const struct Ym2203* y);
int64_t ym2203Next(const struct Ym2203* y);  // the first time a timer can ask for an interrupt, or an earlier one; INT64_MAX for none
void ym2203Frame(struct Ym2203* y, int64_t cycles);
void ym2203Loaded(struct Ym2203* y);

#endif
