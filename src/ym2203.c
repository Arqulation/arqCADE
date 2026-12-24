/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ym2203.h"

#include <string.h>

#define OPN_NAME(x) ym2203Opn##x
#define OPN_CHANNELS 7
#define OPN_DAC 0
#define OPN_OPNB 1
#include "opn.inc"

enum { BUSY = 192 };

void ym2203Power(struct Ym2203* y) {
	memset(y, 0, sizeof(*y));
	ym2203OpnPower(&y->fm);
	ssgPower(&y->psg, &y->ssg);
}

void ym2203Reset(struct Ym2203* y) {
	uint8_t const streamed = y->streamed;
	int64_t const fmAt = y->fmAt;
	struct Ssg const ssg = y->ssg;
	ym2203Power(y);
	y->streamed = streamed, y->fmAt = fmAt, y->ssg = ssg;
}

// How many clocks an FM sample takes, and one of the PSG's steps (half as many as on the family's later chips)
static unsigned each(const struct Ym2203* y) {
	return YM2203_FM / (y->divider + 1u);
}

static unsigned step(const struct Ym2203* y) {
	return 16u >> y->divider;
}

// The DAC beside it, a YM3014, takes 10 bits and an exponent.
static int32_t dac(int32_t x) {
	x = x < -32768 ? -32768 : x > 32767 ? 32767 : x;
	int shift = 0;
	for (int32_t const size = x < 0 ? ~x : x; size >> shift >= 0x200; shift++) {
	}
	return x & -(1 << shift);
}

static void musicTo(struct Ym2203* y, int64_t clock, struct ArcStream* fm, const uint8_t* percent) {
	if (y->streamed != y->divider) {
		fm->step = fm->step / (y->streamed + 1u) * (y->divider + 1u);
		y->streamed = y->divider;
	}
	for (unsigned const sample = each(y); y->fmAt + sample <= clock; y->fmAt += sample) {
		int32_t out[2];
		ym2203OpnClockWide(&y->fm, out);
		int32_t const sound = dac(out[0] * 2);
		arcStreamAdd(fm, percent ? sound * percent[0] / 100 : sound, percent ? sound * percent[1] / 100 : sound);
	}
}

void ym2203ToLevels(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg, const uint8_t (*percent)[2]) {
	musicTo(y, clock, fm, percent ? percent[3] : NULL);
	ssgTo(&y->psg, &y->ssg, clock, step(y), percent, psg);
}

void ym2203ToThrough(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg, SsgThrough* through, void* of) {
	musicTo(y, clock, fm, NULL);
	ssgToThrough(&y->psg, &y->ssg, clock, step(y), through, of, psg);
}

void ym2203To(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg) {
	ym2203ToLevels(y, clock, fm, psg, NULL);
}

void ym2203Write(struct Ym2203* y, unsigned port, uint8_t data, int64_t now) {
	if (!(port & 1)) {
		y->address = data;
		if (data == 0x2D || data == 0x2F || (data == 0x2E && !y->divider)) {
			y->divider = (uint8_t) (data - 0x2D);
		}
	} else if (y->address < 0x10) {
		ssgWrite(&y->psg, y->address, data);
		if (arcMameLike) {  // (Its data sheet has no wait after these, but MAME's is as busy as after the others.)
			y->busy = now + BUSY / (y->divider + 1);
		}
	} else {
		// (It has none of the family's later registers: no LFO, no DAC and nothing left or right.)
		if ((y->address >= 0x24 && y->address <= 0x28) || (y->address >= 0x30 && y->address < 0xB4)) {
			ym2203OpnWriteAddress(&y->fm, y->address);
			ym2203OpnWriteData(&y->fm, y->address == 0x28 ? data & ~0x04 : data);  // (it has three voices: the bit for the YM2608's others means nothing)
		}
		y->busy = now + BUSY / (y->divider + 1);
	}
}

uint8_t ym2203Read(struct Ym2203* y, unsigned port, int64_t now) {
	if (port & 1) {
		return y->address < 0x10 ? ssgRead(&y->psg, y->address) : 0;
	}
	return (uint8_t) ((ym2203OpnReadStatus(&y->fm) & 3) | (now < y->busy ? 0x80 : 0));
}

bool ym2203Irq(const struct Ym2203* y) {
	return ym2203OpnReadStatus(&y->fm) & 3;
}

int64_t ym2203Next(const struct Ym2203* y) {
	int64_t samples = INT64_MAX;
	if (y->fm.timerA.enable && y->fm.timerA.irq && !y->fm.timerA.line) {
		samples = y->fm.timerA.enable == y->fm.timerA.enableLatch ? 0x400 - (y->fm.timerA.counter & 0x3FF) : 1;
	}
	if (y->fm.timerB.enable && y->fm.timerB.irq && !y->fm.timerB.line) {
		int64_t const b = y->fm.timerB.enable == y->fm.timerB.enableLatch ? (0x100 - y->fm.timerB.counter) * 16 - (y->fm.timerB.divider & 15) : 1;
		samples = b < samples ? b : samples;
	}
	return samples == INT64_MAX ? INT64_MAX : y->fmAt + samples * each(y);
}

void ym2203Frame(struct Ym2203* y, int64_t cycles) {
	y->fmAt -= cycles, y->ssg.at -= cycles;
	y->busy = y->busy > cycles ? y->busy - cycles : 0;
}

void ym2203Loaded(struct Ym2203* y) {
	ym2203OpnLoaded(&y->fm);
	ssgLoaded(&y->psg, &y->ssg);
	y->divider = y->divider < 3 ? y->divider : 0, y->streamed = y->streamed < 3 ? y->streamed : 0;
	y->fmAt = y->fmAt < -100000 || y->fmAt > 100000 ? 0 : y->fmAt;
}
