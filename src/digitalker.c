/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/digitalk.cpp (BSD-3-Clause). */

#include "digitalker.h"

#include <string.h>

enum { QUARTER = 32, NOTHING = 0xFFFF, LAST = 81920, TIMES = 40 * DIGITALKER_WAVE };
enum { VOICE_ODD, UNKNOWN, VOICE_EVEN, NOISE };
enum { ENDS = 1, SILENT = 2 };
enum { CS = 1, CMS = 2, WR = 4 };

static const int16_t levels[8][8] = {
	{ 473, 945, 1418, 1890, 2363, 2835, 3308, 3781 }, { 655, 1310, 1966, 2621, 3276, 3931, 4586, 5242 },
	{ 925, 1851, 2776, 3702, 4627, 5553, 6478, 7404 }, { 1249, 2498, 3747, 4996, 6245, 7494, 8743, 9992 },
	{ 1638, 3276, 4914, 6552, 8190, 9828, 11466, 13104 }, { 2252, 4504, 6757, 9009, 11261, 13514, 15766, 18018 },
	{ 2989, 5979, 8968, 11957, 14947, 17936, 20925, 23915 }, { 4095, 8190, 12285, 16380, 20475, 24570, 28665, 32760 },
};
static const int8_t steps[16] = { -4, -4, -1, -1, -2, -2, 0, 0, 0, 0, 2, 2, 1, 1, 4, 4 };           // by the code before and, times four, this one
static const int8_t noiseSteps[16] = { 0, -1, -2, -3, 1, 0, -1, -2, 2, 1, 0, -1, 3, 2, 1, 0 };
static const uint8_t pitches[32] = {
	97, 95, 92, 89, 87, 84, 82, 80, 77, 75, 73, 71, 69, 67, 65, 63, 61, 60, 58, 56, 55, 53, 52, 50, 49, 48, 46, 45, 43, 42, 41, 40,
};

static int16_t level(unsigned loudness, unsigned value) {  // the value has four bits, and a sign among them
	value &= 15;
	return value >= 9 ? (int16_t) -levels[loudness][15 - value] : value ? levels[loudness][value - 1] : 0;
}

static uint8_t byteAt(const uint8_t* rom, uint32_t size, uint32_t at) {
	return at < size ? rom[at] : 0;
}

static void voice(struct Digitalker* d, const uint8_t* rom, uint32_t size) {
	uint8_t const head = byteAt(rom, size, d->data), loudness = head >> 5;
	int pitch = head & 31;
	if (d->wave1) {                      // it goes up or down from the one before, a step each time, but no further than this
		int const most = head & 15, way = most > d->time + 1 ? d->time + 1 : most;
		pitch = d->last + (head & 16 ? -way : way);
		pitch = pitch < 0 ? 0 : pitch > 31 ? 31 : pitch;
	}
	d->pitch = pitches[pitch];
	int16_t half[QUARTER];
	unsigned before = 2, value = 0;
	for (unsigned i = 0; i < QUARTER; i++) {
		unsigned const code = byteAt(rom, size, d->data + 1u + i / 4) >> (i % 4 * 2) & 3;
		value += (unsigned) steps[code << 2 | before];
		half[i] = level(loudness, value), before = code;
	}
	for (unsigned i = 0; i < DIGITALKER_WAVE; i++) {
		unsigned const quarter = i / QUARTER, in = i % QUARTER;
		int16_t const up = half[in], down = half[QUARTER - 1 - in];
		d->wave[i] = d->mode == VOICE_EVEN ? quarter & 1 ? down : up : quarter == 1 ? up : quarter == 2 ? down : 0;
	}
	if (++d->time == d->times) {
		d->data += 1 + QUARTER / 4, d->last = (uint8_t) pitch, d->time = 0, d->wave1++;
	}
}

static void noise(struct Digitalker* d, const uint8_t* rom, uint32_t size) {
	uint8_t const head = byteAt(rom, size, d->data), loudness = head >> 5;
	d->pitch = pitches[head & 31];
	unsigned before = d->wave1 || d->time ? d->bits : 1, value = 0;
	unsigned const from = d->data + 1u + DIGITALKER_WAVE / 4 * d->wave1;
	for (unsigned i = 0; i < DIGITALKER_WAVE; i++) {
		unsigned const at = from + i / 4, code = byteAt(rom, size, arcMameLike ? at & 0xFF : at) >> (i % 4 * 2) & 3;  // (MAME keeps eight bits of where that is)
		value += (unsigned) noiseSteps[code << 2 | before];
		d->wave[i] = level(loudness, value), before = code;
	}
	d->bits = (uint8_t) before;
	if (++d->wave1 == d->waves) {
		d->wave1 = 0, d->time++;
	}
}

// The next wave or silence, if there is one
static void next(struct Digitalker* d, const uint8_t* rom, uint32_t size) {
	if (d->wave1 == d->waves || d->time == d->times) {
		if (d->ending == ENDS) {
			d->done = 1;
			d->list = NOTHING, d->silence = LAST, d->ending = SILENT;
			d->wave1 = d->time = d->waves = d->times = 0;
			return;
		}
		if (d->ending == SILENT) {
			d->ending = 0;
		}
		if (d->list == NOTHING) {
			return;
		}
		uint8_t const a = byteAt(rom, size, d->list), b = byteAt(rom, size, d->list + 1u), c = byteAt(rom, size, d->list + 2u);
		d->list += 3;
		d->data = (uint16_t) (b | (c & 0x3F) << 8), d->mode = c >> 6;
		d->waves = (a & 15) + 1, d->times = (a >> 4 & 7) + 1, d->ending = a >> 7;
		d->wave1 = d->time = 0;
		if (!d->data) {
			d->silence = TIMES * d->waves * d->times;
			d->waves = d->times = 0;
			return;
		}
	}
	switch (d->mode) {
	case VOICE_ODD: case VOICE_EVEN: voice(d, rom, size); break;
	case NOISE: noise(d, rom, size); break;
	default: d->silence = 1, d->wave1 = d->waves; return;  // (nobody has met a word that has it)
	}
	d->place = 0;
}

void digitalkerTo(struct Digitalker* d, const uint8_t* rom, uint32_t size, int64_t until, struct ArcStream* s) {
	while (d->at < until) {
		int64_t some = until - d->at;
		int32_t value = 0;
		if (!d->silence && d->place == DIGITALKER_WAVE) {
			next(d, rom, size);
		}
		bool const plays = !d->silence && d->place < DIGITALKER_WAVE;
		if (d->silence) {
			some = some < d->silence ? some : d->silence;
		} else if (plays) {
			int64_t const left = d->pitch - d->wait;
			some = some < left ? some : left, value = d->wave[d->place];
		}
		int64_t const room = DIGITALKER_STEPS - d->filled;
		some = some < room ? some : room;
		d->sum += value * (int32_t) some, d->at += some, d->filled = (uint8_t) (d->filled + some);
		if (some == room) {
			arcStreamAdd(s, d->sum / DIGITALKER_STEPS, d->sum / DIGITALKER_STEPS);
			d->sum = 0, d->filled = 0;
		}
		if (d->silence) {
			d->silence -= (int32_t) some;
		} else if (plays) {
			d->wait = (uint8_t) (d->wait + some);
			if (d->wait >= d->pitch) {
				d->wait = 0, d->place++;
			}
		}
	}
}

static void go(struct Digitalker* d, const uint8_t* rom, uint32_t size) {
	if (d->lines & CMS) {
		d->done = 1;
		return;
	}
	d->list = (uint16_t) ((byteAt(rom, size, 2u * d->command) << 8 | byteAt(rom, size, 2u * d->command + 1)) & 0x3FFF);
	d->wave1 = d->waves = d->time = d->times = 0, d->place = DIGITALKER_WAVE, d->silence = 0, d->ending = 0, d->done = 0;
}

void digitalkerData(struct Digitalker* d, uint8_t data) {
	d->command = data;
}

// (MAME has the lines change one after the other, in this order)
void digitalkerLines(struct Digitalker* d, const uint8_t* rom, uint32_t size, uint8_t lines) {
	bool const chosen = (d->lines & CS) && !(lines & CS), written = (d->lines & WR) && !(lines & WR);
	bool const before = !(d->lines & WR);
	d->lines = (d->lines & ~CS) | (lines & CS);
	if (chosen && before) {
		go(d, rom, size);
	}
	d->lines = lines & (CS | CMS | WR);
	if (written && !(lines & CS)) {
		go(d, rom, size);
	}
}

void digitalkerPower(struct Digitalker* d) {
	memset(d, 0, sizeof(*d));
	d->place = DIGITALKER_WAVE, d->command = 0xFF, d->lines = CS | CMS | WR, d->list = NOTHING, d->done = 1;
}

void digitalkerFrame(struct Digitalker* d, int64_t passed) {
	d->at -= passed;
}

void digitalkerLoaded(struct Digitalker* d) {
	d->at = 0, d->filled &= DIGITALKER_STEPS - 1;
	d->place = d->place > DIGITALKER_WAVE ? DIGITALKER_WAVE : d->place, d->bits &= 3, d->last &= 31, d->mode &= 3, d->lines &= CS | CMS | WR;
	d->silence = d->silence < 0 || d->silence > TIMES * 128 ? 0 : d->silence;
	d->pitch = d->pitch && d->pitch < 40 ? 40 : d->pitch, d->wait = d->wait >= d->pitch ? 0 : d->wait;
	d->sum = d->sum < -0x100000 || d->sum > 0x100000 ? 0 : d->sum;
	d->waves = d->waves > 16 ? 0 : d->waves, d->times = d->times > 8 ? 0 : d->times;
	d->wave1 = d->wave1 > d->waves ? d->waves : d->wave1, d->time = d->time > d->times ? d->times : d->time;
}
