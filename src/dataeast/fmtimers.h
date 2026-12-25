/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After ymfm's ymfm_fm.ipp (BSD-3-Clause), which MAME has for these chips. */

#ifndef ARQCADE_DATAEAST_FMTIMERS_H
#define ARQCADE_DATAEAST_FMTIMERS_H

// The two timers of a YM2203, YM3526 or YM3812 as MAME has them, for the mode for comparisons only. There each runs from the write that starts it, to the
// clock. The chips' own count samples or groups of samples that no write moves, so a program whose interrupts come from them soon parts from MAME's.

#include "../board.h"
#include "../slices.h"

enum {
	FM_SAMPLE = 72,                     // the clocks of a sample. A YM2203 can be told to take a half or a third of that
	FM_FREE = 16,                       // samples to a step of the second timer. They are counted all the time
	FM_ROUND = FM_SAMPLE * FM_FREE,
};

struct FmTimers {
	int64_t at[2];                      // when they run out, in ticks from the frame's start,
	uint32_t part[2];                   // and in parts of a tick: as many as the chip has clocks a second
	uint32_t before;                    // the chip's clocks before this frame, of FM_ROUND
	uint16_t value[2];
	uint8_t address, mode, on, flags;   // the last two: bit 0 for the first timer, bit 1 for the second
	uint8_t divider;                    // a sample is FM_SAMPLE / (divider + 1) clocks,
	uint8_t ahead;                      // and so many more samples have been counted than there would be if it had always been that
	uint8_t spare[2];
};

static inline unsigned fmTimersSample(const struct FmTimers* t) {
	return FM_SAMPLE / (t->divider + 1u);
}

// How many samples there have been, the one that is being made included: of FM_FREE. (Where a cycle of the processor isn't a whole number of attoseconds
// MAME takes it for a hair less, so a sample that begins with the very cycle of the write hasn't begun yet: early.)
static inline unsigned fmTimersFree(const struct FmTimers* t, const struct ArcClock* chip, uint64_t ticks, bool early) {
	uint64_t const sum = ticks * chip->hertz + chip->rest, clocks = t->before + sum / chip->base;
	unsigned const sample = fmTimersSample(t);
	bool const begun = !early || sum % chip->base || clocks % sample;
	return (unsigned) ((clocks / sample + begun + t->ahead) % FM_FREE);
}

static inline void fmTimersStart(struct FmTimers* t, unsigned i, const struct ArcClock* chip, int64_t ticks, uint32_t part, unsigned less) {
	unsigned const samples = (i ? FM_FREE * (256u - t->value[1]) : 1024u - t->value[0]) - less;
	uint64_t const due = (uint64_t) samples * fmTimersSample(t) * chip->base + part;
	t->at[i] = ticks + (int64_t) (due / chip->hertz), t->part[i] = (uint32_t) (due % chip->hertz);
}

// How many cycles the processor runs before one of them runs out
static inline int64_t fmTimersCycle(const struct FmTimers* t, unsigned i, const struct ArcClock* cpu, const struct ArcClock* chip) {
	uint64_t const part = (uint64_t) t->part[i] * cpu->hertz;
	int64_t const sum = t->at[i] * (int64_t) cpu->hertz + (int64_t) (cpu->rest + part / chip->hertz);
	return sum < 0 ? -1 : sum / (int64_t) cpu->base - (!(sum % (int64_t) cpu->base) && !(part % chip->hertz) && isEarly(cpu->hertz, chip->hertz));
}

// Whether one that runs out raises its flag, and whether that asks for the interrupt
static inline bool fmTimersFlags(const struct FmTimers* t, bool opl, unsigned i) {
	return opl || t->mode & 4 << i;
}

static inline bool fmTimersAsks(const struct FmTimers* t, bool opl, unsigned i) {
	return opl ? !(t->mode & 0x40 >> i) : fmTimersFlags(t, opl, i);
}

static inline bool fmTimersIrq(const struct FmTimers* t, bool opl) {
	return t->flags & (opl ? (fmTimersAsks(t, opl, 0) ? 1 : 0) | (fmTimersAsks(t, opl, 1) ? 2 : 0) : 3);
}

// Up to a cycle of the processor
static inline void fmTimersTo(struct FmTimers* t, bool opl, const struct ArcClock* cpu, const struct ArcClock* chip, int64_t cycle) {
	for (unsigned i = 0; i < 2; i++) {
		while (t->on & 1 << i && fmTimersCycle(t, i, cpu, chip) <= cycle) {
			t->flags |= (uint8_t) (fmTimersFlags(t, opl, i) << i);
			fmTimersStart(t, i, chip, t->at[i], t->part[i], 0);
		}
	}
}

// The cycle before which the interrupt is asked for next
static inline int64_t fmTimersNext(const struct FmTimers* t, bool opl, const struct ArcClock* cpu, const struct ArcClock* chip) {
	int64_t next = INT64_MAX;
	for (unsigned i = 0; i < 2; i++) {
		if (t->on & ~t->flags & 1 << i && fmTimersAsks(t, opl, i)) {
			int64_t const cycle = fmTimersCycle(t, i, cpu, chip);
			next = cycle < next ? cycle : next;
		}
	}
	return next;
}

static inline void fmTimersMode(struct FmTimers* t, bool opl, const struct ArcClock* chip, uint64_t ticks, bool early, uint8_t data) {
	enum { OPL_CLEAR = 0x80 };
	if (opl && data & OPL_CLEAR) {      // (the rest of the byte counts for nothing)
		t->flags = 0;
		return;
	}
	t->mode = data;
	t->flags &= (uint8_t) ~(opl ? (data >> 6 & 1) | (data >> 4 & 2) : data >> 4 & 3);
	for (unsigned i = 0; i < 2; i++) {
		uint8_t const bit = (uint8_t) (1 << i);
		if (data & ~t->on & bit) {
			fmTimersStart(t, i, chip, (int64_t) ticks, 0, i ? fmTimersFree(t, chip, ticks, early) : 0);
		}
		t->on = (uint8_t) ((t->on & ~bit) | (data & bit));
	}
}

// The YM2203's three addresses that need no data
static inline void fmTimersDivide(struct FmTimers* t, const struct ArcClock* chip, uint64_t ticks, bool early, uint8_t address) {
	enum { BY_6 = 0x2D, BY_3, BY_2 };
	if (address == BY_6 || address == BY_2 || (address == BY_3 && !t->divider)) {
		unsigned const free = fmTimersFree(t, chip, ticks, early);
		t->divider = address - BY_6;
		t->ahead = (uint8_t) ((t->ahead + FM_FREE + free - fmTimersFree(t, chip, ticks, early)) % FM_FREE);
	}
}

// A write to the chip by a processor of so many cycles a second, at the time `ticks`
static inline void fmTimersWrite(struct FmTimers* t, bool opl, const struct ArcClock* chip, uint64_t hertz, uint64_t ticks, unsigned port, uint8_t data) {
	bool const early = isEarly(1, hertz);
	if (!port) {
		t->address = data;
		if (!opl) {
			fmTimersDivide(t, chip, ticks, early, data);
		}
	} else if (t->address == (opl ? 0x02 : 0x24)) {
		t->value[0] = (uint16_t) (opl ? data << 2 : data << 2 | (t->value[0] & 3));
	} else if (!opl && t->address == 0x25) {
		t->value[0] = (uint16_t) ((t->value[0] & 0x3FC) | (data & 3));
	} else if (t->address == (opl ? 0x03 : 0x26)) {
		t->value[1] = data;
	} else if (t->address == (opl ? 0x04 : 0x27)) {
		fmTimersMode(t, opl, chip, ticks, early, data);
	}
}

static inline void fmTimersFrame(struct FmTimers* t, uint64_t ticks, int64_t clocks) {
	t->at[0] -= t->on & 1 ? (int64_t) ticks : 0, t->at[1] -= t->on & 2 ? (int64_t) ticks : 0;
	t->before = (uint32_t) ((t->before + (uint64_t) clocks) % FM_ROUND);
}

static inline void fmTimersLoaded(struct FmTimers* t, const struct ArcClock* chip) {
	for (unsigned i = 0; i < 2; i++) {
		t->at[i] = t->at[i] < -INT32_MAX || t->at[i] > INT32_MAX ? 0 : t->at[i];
		t->part[i] = chip->hertz ? t->part[i] % chip->hertz : 0;
	}
	t->value[0] &= 0x3FF, t->value[1] &= 0xFF, t->on &= 3, t->flags &= 3;
	t->before %= FM_ROUND, t->divider = t->divider < 3 ? t->divider : 0, t->ahead %= FM_FREE;
}

#endif
