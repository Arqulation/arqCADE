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

static int32_t levelOf(const struct Ay8910* chip, unsigned channel, uint8_t level) {
	// (Each step of the part's envelope is two of this one's.)
	bool const upper = level && (!(chip->regs[8 + channel] & ENVELOPE) || chip->envelopeHolding || chip->envelopeHalf == (chip->envelopeAttack != 0));
	return levels[level * 2 + upper];
}

static void loudness(const struct Ay8910* chip, const uint8_t level[3], const uint8_t (*percent)[2], int32_t now[2]) {
	now[0] = now[1] = 0;
	for (unsigned c = 0; c < 3; c++) {
		int32_t const x = levelOf(chip, c, level[c]);
		now[0] += percent ? x * percent[c][0] : x, now[1] += percent ? x * percent[c][1] : x;
	}
}

// Goes on for as many steps as nothing changes in, at most `most`, and says how many those were
static unsigned steps(struct Ay8910* chip, unsigned most, uint8_t level[3]) {
	const uint8_t* const r = chip->regs;
	if (((r[8] | r[9] | r[10]) & ENVELOPE) && !chip->envelopeHolding) {  // (the envelope moves in the middle of one of the part's steps too)
		unsigned const until = ssgAyUntilWrap(chip->envelopeCount, (unsigned) (r[11] | r[12] << 8)) - 1;
		most = most < until ? most : until;
	}
	ssgAyLevels(chip, level);
	unsigned const n = most ? ssgAySkip(chip, most, 7) : 0;
	if (n) {
		return n;
	}
	ssgAyStep(chip, level);
	return 1;
}

static int32_t blocked(struct Ssg* s, unsigned side, int32_t level) {  // by the capacitor
	int32_t const sound = level - (int32_t) (s->rest[side] >> DC);
	s->rest[side] += sound;
	return sound;
}

void ssgTo(struct Ay8910* chip, struct Ssg* s, int64_t clock, unsigned step, const uint8_t (*percent)[2], struct ArcStream* out) {
	int64_t left = (clock - s->at) / step;
	if (left <= 0 || !s->sample) {
		return;
	}
	s->at += left * step;
	int32_t const whole = percent ? 100 * s->sample : s->sample;
	while (left) {
		uint8_t level[3];
		unsigned const n = steps(chip, left < 4096 ? (unsigned) left : 4096, level);
		left -= n;
		int32_t now[2];
		loudness(chip, level, percent, now);
		for (unsigned clocks = n * step; clocks;) {
			unsigned const room = s->sample - s->part, take = clocks < room ? clocks : room;
			s->sums[0] += now[0] * (int32_t) take, s->sums[1] += now[1] * (int32_t) take;
			s->part = (uint8_t) (s->part + take), clocks -= take;
			if (s->part == s->sample) {
				int32_t const l = blocked(s, 0, s->sums[0] / whole), r = blocked(s, 1, s->sums[1] / whole);
				s->sums[0] = s->sums[1] = 0, s->part = 0;
				arcStreamAdd(out, l, r);
			}
		}
	}
}

void ssgToThrough(struct Ay8910* chip, struct Ssg* s, int64_t clock, unsigned step, SsgThrough* through, void* of, struct ArcStream* out) {
	for (; s->sample && s->at + s->sample <= clock; s->at += s->sample) {
		int32_t sums[3] = { 0, 0, 0 };
		for (unsigned left = s->sample / step; left;) {
			uint8_t level[3];
			unsigned const n = steps(chip, left, level);
			left -= n;
			for (unsigned c = 0; c < 3; c++) {
				sums[c] += levelOf(chip, c, level[c]) * (int32_t) (n * step);
			}
		}
		for (unsigned c = 0; c < 3; c++) {
			sums[c] /= s->sample;
		}
		int32_t const all = through(of, sums);
		if (out) {
			int32_t const sound = blocked(s, 0, all);
			arcStreamAdd(out, sound, sound);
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
