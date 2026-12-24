/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ssg.h"

#include <string.h>

#define AY8910_NAME(x) ssgAy##x
#include "ay8910.inc"

enum { DC = 14, ENVELOPE = 16 };

// 1.5 dB a step: a channel's own 16 levels are the first and the odd ones, the envelope's are all of them.
static const int32_t levels[32] = {
	0, 91, 108, 128, 152, 181, 215, 256, 304, 362, 431, 512, 609, 724, 861, 1024,
	1218, 1448, 1722, 2048, 2435, 2896, 3444, 4096, 4871, 5793, 6889, 8192, 9742, 11585, 13777, 16384,
};

void ssgPower(struct Ay8910* chip, struct Ssg* s) {
	memset(s, 0, sizeof(*s));
	s->sample = SSG_SAMPLE;
	ssgAyPower(chip);
}

static void loudness(const struct Ay8910* chip, const uint8_t level[3], const uint8_t (*percent)[2], int32_t now[2]) {
	bool const rising = chip->envelopeAttack != 0;
	now[0] = now[1] = 0;
	for (unsigned c = 0; c < 3; c++) {
		// (Each step of the part's envelope is two of this one's.)
		bool const upper = level[c] && (!(chip->regs[8 + c] & ENVELOPE) || chip->envelopeHolding || chip->envelopeHalf == rising);
		int32_t const x = levels[level[c] * 2 + upper];
		now[0] += percent ? x * percent[c][0] : x, now[1] += percent ? x * percent[c][1] : x;
	}
}

void ssgTo(struct Ay8910* chip, struct Ssg* s, int64_t clock, unsigned step, const uint8_t (*percent)[2], struct ArcStream* out) {
	int64_t left = (clock - s->at) / step;
	if (left <= 0 || !s->sample) {
		return;
	}
	s->at += left * step;
	const uint8_t* const r = chip->regs;
	bool const follows = (r[8] | r[9] | r[10]) & ENVELOPE;
	int32_t const whole = percent ? 100 * s->sample : s->sample;
	while (left) {
		uint8_t level[3];
		unsigned most = left < 4096 ? (unsigned) left : 4096;
		if (follows && !chip->envelopeHolding) {  // (the envelope moves in the middle of one of the part's steps too)
			unsigned const until = ssgAyUntilWrap(chip->envelopeCount, (unsigned) (r[11] | r[12] << 8)) - 1;
			most = most < until ? most : until;
		}
		ssgAyLevels(chip, level);
		unsigned n = most ? ssgAySkip(chip, most, 7) : 0;
		if (!n) {
			ssgAyStep(chip, level);
			n = 1;
		}
		left -= n;
		int32_t now[2];
		loudness(chip, level, percent, now);
		for (unsigned clocks = n * step; clocks;) {
			unsigned const room = s->sample - s->part, take = clocks < room ? clocks : room;
			s->sums[0] += now[0] * (int32_t) take, s->sums[1] += now[1] * (int32_t) take;
			s->part = (uint8_t) (s->part + take), clocks -= take;
			if (s->part == s->sample) {
				int32_t sound[2];
				for (unsigned i = 0; i < 2; i++) {
					sound[i] = s->sums[i] / whole - (int32_t) (s->rest[i] >> DC);
					s->rest[i] += sound[i], s->sums[i] = 0;
				}
				s->part = 0;
				arcStreamAdd(out, sound[0], sound[1]);
			}
		}
	}
}

void ssgWrite(struct Ay8910* chip, uint8_t n, uint8_t data) {
	ssgAyStore(chip, n, data);
}

uint8_t ssgRead(struct Ay8910* chip, uint8_t n) {
	return ssgAyLoad(chip, n);
}

void ssgLoaded(struct Ay8910* chip, struct Ssg* s) {
	int64_t const most = (int64_t) 1 << (17 + DC);
	int32_t const full = 3 * 16384 * 100 * SSG_SAMPLE;
	ssgAyLoaded(chip);
	s->at = s->at < -200000 || s->at > 200000 ? 0 : s->at;
	s->sample = !s->sample || s->sample == SSG_SAMPLE / 2 ? s->sample : SSG_SAMPLE;  // (none on a board without the chip)
	s->part = s->part < s->sample ? s->part : 0;
	for (unsigned i = 0; i < 2; i++) {
		s->rest[i] = s->rest[i] < -most || s->rest[i] > most ? 0 : s->rest[i];
		s->sums[i] = s->sums[i] < 0 || s->sums[i] > full ? 0 : s->sums[i];
	}
}
