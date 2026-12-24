/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/exidysound.cpp (BSD-3-Clause). */

// The sound circuit of Exidy's boards: a 6840, whose three counters can each count a clock or the pulses of a noise register, and an 8253 beside
// it that plays music. Whoever has only the first leaves the second alone.

#ifndef ARQCADE_EXIDYSFX_H
#define ARQCADE_EXIDYSFX_H

#include "../board.h"
#include "../pit8253.h"

enum { EXIDY_SFX_CLOCKS = 8 };  // to a sample, of the 8253's clock: half the crystal's, and twice the 6840's
#define EXIDY_SFX_HERTZ (3579545.0 / 2 / EXIDY_SFX_CLOCKS)

struct ExidySfx {               // part of a board's state
	int64_t at;                 // how far it has got, in the 8253's clocks from the frame's start
	struct Pit8253 pit;
	struct ExidySfxCounter {
		uint16_t count, from;
		uint8_t control, high, eighths, spare;
	} counters[3];
	uint32_t noise[4], sum;
	uint8_t before, half;       // the noise's last bit back, and whether the 6840's clock has had only half of its time
	uint8_t have;               // clocks of the sample that it is in
	uint8_t control, volumes[3];
	uint8_t first, second;      // the bytes that wait for the other half of a count
	uint8_t spare[3];
};

void exidySfxPower(struct ExidySfx* s);
void exidySfxReset(struct ExidySfx* s);
void exidySfxTo(struct ExidySfx* s, int64_t now, struct ArcStream* to);
// After exidySfxTo:
uint8_t exidySfxRead(struct ExidySfx* s, unsigned at);
void exidySfxWrite(struct ExidySfx* s, unsigned at, uint8_t data);     // the 6840's eight places
void exidySfxControl(struct ExidySfx* s, unsigned at, uint8_t data);   // what the noise does, and three volumes
void exidySfxFrame(struct ExidySfx* s, int64_t clocks);
void exidySfxLoaded(struct ExidySfx* s);

#endif
