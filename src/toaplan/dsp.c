/* Copyright (c) Darren Olafson, Quench, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/toaplan_dsp.cpp (BSD-3-Clause). */

#include "dsp.h"

#include <string.h>

enum {
	LIMIT = 100000,  // cycles that a sum takes at most: a broken program must not hold everything up
	RETURNS = 8,     // and from the end of a sum to the loop it waits in
};

static struct ToaplanDsp* dsp;
static struct ToaplanDspBus* board;

static uint16_t in(unsigned port) {
	if (port == 1) {
		return board->read(dsp->at);
	} else if (port == 2 && board->asks) {  // (it asks three times: the first and the last answer must be the same, and the other not)
		return dsp->reads++ & 1;
	}
	return 0;
}

static void out(unsigned port, uint16_t data) {
	if (port == 0) {
		dsp->at = data;
	} else if (port == 1) {
		dsp->ends = board->write(dsp->at, data);
	} else if (port == 3 && arcMameLike) {
		dsp->owns = data & 0x8000 ? 1 : data ? dsp->owns : 0;
		if (!data && dsp->ends) {
			dsp->ends = 0;
			tms32010Stop(&dsp->chip);
		}
	} else if (port == 3) {
		dsp->asks = data >> 15;
		dsp->owns = 0;
		tms32010Stop(&dsp->chip);
	}
}

static bool bio(void) {
	return !dsp->owns;
}

static struct Tms32010Bus bus = { .mask = 0xFFF, .words = 144, .in = in, .out = out, .bio = bio };

static int64_t own(int64_t main) {
	return arcCycles(&dsp->clock, arcTicks(board->main, main));
}

// It works beside the main processor until it asks for the bus
static void works(void) {
	if (!dsp->asks) {
		tms32010Run(&dsp->chip, &bus, dsp->chip.clock + LIMIT);
	}
	dsp->wants = dsp->asks ? arcCycles(board->main, arcTicks(&dsp->clock, dsp->chip.clock)) : INT64_MAX;
}

int64_t toaplanDspGiven(int64_t now) {
	int64_t const from = own(now), start = dsp->chip.clock > from ? dsp->chip.clock : from;
	dsp->chip.clock = start;
	dsp->owns = 1, dsp->asks = dsp->ends = 0;
	tms32010Run(&dsp->chip, &bus, start + LIMIT);
	int64_t const took = dsp->chip.clock - start;
	bool const done = dsp->ends || took >= LIMIT;
	dsp->owns = dsp->ends = 0;
	if (done) {
		tms32010Run(&dsp->chip, &bus, dsp->chip.clock + RETURNS);
	}
	dsp->wants = INT64_MAX;
	if (!done || dsp->asks || dsp->chip.asks) {
		works();
	}
	return took * (int64_t) board->main->hertz / TOAPLAN_DSP_HERTZ;
}

int64_t toaplanDspLine(bool high, int64_t now) {
	int64_t const from = own(now);
	if (!arcMameLike) {
		if (!high) {
			tms32010Interrupt(&dsp->chip);
			if (dsp->wants == INT64_MAX) {  // (or it comes to this one after what it is at)
				dsp->chip.clock = from;
				works();
			}
		}
		return 0;
	}
	if (high == board->falls) {
		if (dsp->runs) {  // (it is halted wherever its loop is)
			tms32010Run(&dsp->chip, &bus, from);
		}
		dsp->runs = 0;
		return 0;
	}
	dsp->chip.clock = dsp->chip.clock > from ? dsp->chip.clock : from;
	dsp->ends = 0, dsp->runs = 1;
	tms32010Interrupt(&dsp->chip);
	tms32010Run(&dsp->chip, &bus, dsp->chip.clock + LIMIT);
	return (dsp->chip.clock - from) * (int64_t) board->main->hertz / TOAPLAN_DSP_HERTZ;
}

void toaplanDspFrame(uint64_t ticks, int64_t main) {
	if (dsp->runs) {
		tms32010Run(&dsp->chip, &bus, arcCycles(&dsp->clock, ticks));
	}
	dsp->wants -= dsp->wants == INT64_MAX ? 0 : main;
	dsp->chip.clock -= arcClockFrame(&dsp->clock, ticks);
	dsp->chip.clock = dsp->chip.clock < 0 ? 0 : dsp->chip.clock;
}

void toaplanDspSet(struct ToaplanDsp* d, struct ToaplanDspBus* to) {
	dsp = d, board = to, bus.program = to->program;
	dsp->clock.hertz = TOAPLAN_DSP_HERTZ;
	dsp->clock.rest %= dsp->clock.base;
	dsp->wants = dsp->wants < 0 || dsp->wants > 10000000 ? INT64_MAX : dsp->wants;
	dsp->owns &= 1, dsp->asks &= 1, dsp->ends &= 1, dsp->runs &= 1;
	tms32010Loaded(&dsp->chip);
}

void toaplanDspPower(struct ToaplanDsp* d, struct ToaplanDspBus* to, uint64_t base) {
	memset(d, 0, sizeof(*d));
	d->clock.base = base;
	d->wants = INT64_MAX;
	d->owns = arcMameLike;  // (its /BIO is high to begin with there)
	tms32010Power(&d->chip);
	toaplanDspSet(d, to);
}

bool toaplanDspLoad(struct ToaplanDspBus* to) {
	const struct ArcMemory* const from = arcMemory("dsp:dsp");
	if (!from) {
		return false;
	}
	for (uint32_t i = 0; i < sizeof(to->program) / 2 && 2 * i + 1 < from->size; i++) {
		to->program[i] = (uint16_t) (from->data[2 * i] << 8 | from->data[2 * i + 1]);
	}
	return true;
}
