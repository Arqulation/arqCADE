/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// (Its clock is taken to be divided as after a reset: a program can choose two other ways, which none here does.)

#include "ym2203.h"

#include <math.h>
#include <string.h>

#define OPN_NAME(x) ym2203Opn##x
#define OPN_CHANNELS 7
#define OPN_DAC 0
#define OPN_OPNB 1
#include "opn.inc"
#define AY8910_NAME(x) ym2203Ay##x
#include "ay8910.inc"

enum { PSG_STEP = 32, BUSY = 192, DC = 14 };

static int32_t levels[16];

void ym2203Power(struct Ym2203* y) {
	memset(y, 0, sizeof(*y));
	ym2203OpnPower(&y->fm);
	ym2203AyPower(&y->psg);
	for (int i = 1; i < 16; i++) {
		levels[i] = (int32_t) (16384 * pow(2, (i - 15) / 2.0) + 0.5);  // 3 dB a step
	}
}

// The DAC beside it, a YM3014, takes 10 bits and an exponent.
static int32_t dac(int32_t x) {
	x = x < -32768 ? -32768 : x > 32767 ? 32767 : x;
	int shift = 0;
	for (int32_t const size = x < 0 ? ~x : x; size >> shift >= 0x200; shift++) {
	}
	return x >> shift << shift;
}

void ym2203To(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg) {
	for (; y->fmAt + YM2203_FM <= clock; y->fmAt += YM2203_FM) {
		int32_t out[2];
		ym2203OpnClockWide(&y->fm, out);
		int32_t const sound = dac(out[0] * 2);
		arcStreamAdd(fm, sound, sound);
	}
	for (; y->psgAt + YM2203_PSG <= clock; y->psgAt += YM2203_PSG) {
		int32_t sum = 0;
		for (unsigned i = 0; i < YM2203_PSG / PSG_STEP; i++) {
			uint8_t level[3];
			ym2203AyStep(&y->psg, level);
			sum += levels[level[0]] + levels[level[1]] + levels[level[2]];
		}
		int32_t const sound = sum / (YM2203_PSG / PSG_STEP) - (int32_t) (y->rest >> DC);
		y->rest += sound;
		arcStreamAdd(psg, sound, sound);
	}
}

void ym2203ToLevels(struct Ym2203* y, int64_t clock, struct ArcStream* fm, struct ArcStream* psg, const uint8_t (*percent)[2], int64_t* rest) {
	for (; y->fmAt + YM2203_FM <= clock; y->fmAt += YM2203_FM) {
		int32_t out[2];
		ym2203OpnClockWide(&y->fm, out);
		int32_t const sound = dac(out[0] * 2);
		arcStreamAdd(fm, sound * percent[3][0] / 100, sound * percent[3][1] / 100);
	}
	for (; y->psgAt + YM2203_PSG <= clock; y->psgAt += YM2203_PSG) {
		int32_t sum[2] = { 0, 0 };
		for (unsigned i = 0; i < YM2203_PSG / PSG_STEP; i++) {
			uint8_t level[3];
			ym2203AyStep(&y->psg, level);
			for (unsigned c = 0; c < 3; c++) {
				sum[0] += levels[level[c]] * percent[c][0], sum[1] += levels[level[c]] * percent[c][1];
			}
		}
		for (unsigned s = 0; s < 2; s++) {
			sum[s] = sum[s] / (100 * YM2203_PSG / PSG_STEP) - (int32_t) (rest[s] >> DC);
			rest[s] += sum[s];
		}
		arcStreamAdd(psg, sum[0], sum[1]);
	}
}

void ym2203Write(struct Ym2203* y, unsigned port, uint8_t data, int64_t now) {
	if (!(port & 1)) {
		y->address = data;
	} else if (y->address < 0x10) {
		ym2203AyStore(&y->psg, y->address, data);
	} else {
		// (It has none of the family's later registers: no LFO, no DAC and nothing left or right.)
		if ((y->address >= 0x24 && y->address <= 0x28) || (y->address >= 0x30 && y->address < 0xB4)) {
			ym2203OpnWriteAddress(&y->fm, y->address);
			ym2203OpnWriteData(&y->fm, data);
		}
		y->busy = now + BUSY;
	}
}

uint8_t ym2203Read(struct Ym2203* y, unsigned port, int64_t now) {
	if (port & 1) {
		return y->address < 0x10 ? ym2203AyLoad(&y->psg, y->address) : 0;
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
	return samples == INT64_MAX ? INT64_MAX : y->fmAt + samples * YM2203_FM;
}

void ym2203Frame(struct Ym2203* y, int64_t cycles) {
	y->fmAt -= cycles, y->psgAt -= cycles;
	y->busy = y->busy > cycles ? y->busy - cycles : 0;
}

void ym2203Loaded(struct Ym2203* y) {
	int64_t const most = (int64_t) 1 << (17 + DC);
	ym2203OpnLoaded(&y->fm);
	ym2203AyLoaded(&y->psg);
	y->fmAt = y->fmAt < -100000 || y->fmAt > 100000 ? 0 : y->fmAt;
	y->psgAt = y->psgAt < -100000 || y->psgAt > 100000 ? 0 : y->psgAt;
	y->rest = y->rest < -most || y->rest > most ? 0 : y->rest;
}
