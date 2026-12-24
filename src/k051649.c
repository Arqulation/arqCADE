/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k051649.cpp (BSD-3-Clause). */

#include "k051649.h"

#include <string.h>

enum { LAST = K051649_VOICES - 1, HALTED = 8, LEVEL = 32, PERIOD = 0xFFF };  // a voice with a period up to 8 stands still; the chip puts out 11 bits
enum { WAVES_END = 0x80, PERIODS = 0x00, VOLUMES = 0x0A, ON = 0x0F, TEST = 0xE0 };
enum { WAVE_4_STAYS = 0x80, WAVES_STAY = 0x40, PLACES_START = 0x20 };  // the test register

void k051649Power(struct K051649* k) {
	memset(k, 0, sizeof(*k));
	for (unsigned i = 0; i < K051649_VOICES; i++) {
		k->voices[i].volume = 15;
	}
}

static const int8_t* waveOf(const struct K051649* k, unsigned voice) {
	return k->waves[voice < LAST ? voice : LAST - 1];
}

// The sum of what a voice puts out in so many clocks
static int32_t voiceRun(const struct K051649* k, unsigned n, struct K051649Voice* v, unsigned clocks) {
	int32_t sum = 0;
	if (v->period <= HALTED) {
		return (v->level >> 4) * (int32_t) clocks;
	}
	while (clocks) {
		unsigned const quiet = v->clock < 0 ? 0 : (unsigned) (v->period - v->clock), some = quiet < clocks ? quiet : clocks;
		sum += (v->level >> 4) * (int32_t) some;
		v->clock = (int16_t) (v->clock + (int) some), clocks -= some;
		if (clocks) {
			v->place = (uint8_t) ((v->place + (v->clock >= 0)) % K051649_WAVE);
			v->clock = 0;
			v->level = (int16_t) (v->on ? waveOf(k, n)[v->place] * v->volume : 0);
			sum += v->level >> 4;
			clocks--;
		}
	}
	return sum;
}

void k051649To(struct K051649* k, unsigned step, int64_t clock, struct ArcStream* s) {
	while (k->at + (int64_t) step <= clock) {
		int32_t sum = 0;
		for (unsigned i = 0; i < K051649_VOICES; i++) {
			sum += voiceRun(k, i, &k->voices[i], step);
		}
		int32_t const level = sum * LEVEL / (int32_t) step;
		arcStreamAdd(s, level, level);
		k->at += step;
	}
}

static void waveWrite(struct K051649* k, uint8_t at, uint8_t data) {
	unsigned const wave = at / K051649_WAVE;
	if (!(k->test & WAVES_STAY) && !(k->test & WAVE_4_STAYS && wave == LAST - 1)) {
		k->waves[wave][at % K051649_WAVE] = (int8_t) data;
	}
}

void k051649Write(struct K051649* k, uint8_t at, uint8_t data) {
	if (at < WAVES_END) {
		waveWrite(k, at, data);
		return;
	}
	if (at >= TEST) {
		k->test = data;
		return;
	}
	unsigned const n = at & 15;
	if (at >= 0xA0) {
		return;
	}
	if (n < VOLUMES) {
		struct K051649Voice* const v = &k->voices[n / 2];
		v->period = (uint16_t) (n & 1 ? (v->period & 0xFF) | (data & 15) << 8 : (v->period & 0xF00) | data);
		v->place = k->test & PLACES_START ? 0 : v->place;
		v->clock = -1;
	} else if (n < ON) {
		k->voices[n - VOLUMES].volume = data & 15;
	} else {
		for (unsigned i = 0; i < K051649_VOICES; i++) {
			k->voices[i].on = data >> i & 1;
		}
	}
}

uint8_t k051649Read(const struct K051649* k, uint8_t at) {
	unsigned const wave = at / K051649_WAVE;
	if (at >= WAVES_END) {
		return 0;
	}
	unsigned place = at;
	if (k->test & (WAVES_STAY | WAVE_4_STAYS)) {  // (the waves are read where the voices are)
		bool const both = (k->test & WAVES_STAY) && (k->test & WAVE_4_STAYS);
		place += wave == LAST - 1 && !both ? k->voices[k->test & WAVES_STAY ? LAST : LAST - 1].place : k->test & WAVES_STAY ? k->voices[wave].place : 0;
	}
	return (uint8_t) k->waves[wave][place % K051649_WAVE];
}

void k051649Frame(struct K051649* k, int64_t clocks) {
	k->at -= clocks;
}

void k051649Loaded(struct K051649* k) {
	k->at = k->at < -1000000 || k->at > 1000000 ? 0 : k->at;
	for (unsigned i = 0; i < K051649_VOICES; i++) {
		struct K051649Voice* const v = &k->voices[i];
		v->period &= PERIOD, v->place %= K051649_WAVE, v->volume &= 15;
		v->clock = v->clock < -1 || v->clock > v->period ? 0 : v->clock;
	}
}
