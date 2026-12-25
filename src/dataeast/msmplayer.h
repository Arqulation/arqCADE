/* Copyright (c) Nicola Salmoria, Paul Hampson, Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/chinagat.cpp (BSD-3-Clause). */
#pragma once

#include "../board.h"
#include "../cpu8048.h"
#include "../msm5205.h"

// An Intel 8748 that plays samples on an MSM5205, where the original has an MSM6295: on a copy of Technos' board of 1988. Its own program has the list of
// the samples. It reads the command from its bus, latches the ROM's address through its ports 1 and 2, makes the chip's clock with its T0 pin, and
// counts the chip's periods at its T1 pin.

struct MsmPlayer {            // part of a board's state
	struct Arc8048 cpu;
	struct ArcClock clock;
	int64_t fall;             // when the chip's VCK falls next, in pulses of T0
	struct Msm5205 msm;
	uint8_t command;
	uint8_t lines, strobes;   // what is on ports 1 and 2
	uint8_t upper, lower;     // the address's two latches
	uint8_t spare[7];
};

void msmPlayerLoad(const uint8_t* program, const uint8_t* samples, uint32_t size);  // 1 KB of program; the size is a power of 2
void msmPlayerPower(struct MsmPlayer* p, uint64_t ticksSecond, double gain);        // the gain as MAME has it
void msmPlayerWrite(struct MsmPlayer* p, uint64_t ticks, uint8_t command);
void msmPlayerFrame(struct MsmPlayer* p, uint64_t ticks, int32_t* sums, unsigned n);  // at a frame's end
void msmPlayerLoaded(struct MsmPlayer* p, uint64_t ticksSecond);
