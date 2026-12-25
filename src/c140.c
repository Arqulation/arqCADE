/* Copyright (c) R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/c140.cpp (BSD-3-Clause). */

#include "c140.h"

#include <string.h>

enum {
	LEFT = 1, RIGHT = 0, PACE = 2, BANK = 4, MODE = 5, START = 6, END = 8, LOOP = 10, EACH = 16, SEEDED = 0x1234,
	ON = 0x80, PLAYS = 0x40, LOOPS = 0x10, C140_PACKED = 0x08, C219_PACKED = 0x01, C219_NOISE = 0x04, C219_LEFT_TURNED = 0x08, C219_TURNED = 0x40,
	TIMER = 0x1F8, TAKEN = 0x1FA, TIMER_ON = 0x1FE,
};
#define NEVER (INT64_MAX / 2)

static int16_t unpacked[2][256];                 // of 12 bits: the C140's codes, and the C219's

static void tables(void) {
	if (unpacked[0][1]) {
		return;
	}
	for (int i = 0; i < 256; i++) {
		int const code = i < 128 ? i : i - 256, shift = code & 7, part = (code < 0 ? -(code >> 3) : code >> 3) & 31;
		int const loud = (0x80 << shift & 0xFF00) + (part << (shift ? shift + 3 : 4));
		unpacked[0][i] = (int16_t) ((int16_t) (code < 0 ? -loud : loud) >> 4);
	}
	int loud = 0;
	for (int i = 0; i < 128; i++) {
		unpacked[1][i] = (int16_t) loud, unpacked[1][i + 128] = (int16_t) ~loud;
		loud += i < 16 ? 1 : i < 24 ? 2 : i < 48 ? 4 : i < 100 ? 8 : 16;
	}
}

static uint32_t pair(const uint8_t* r, unsigned which) {
	return (uint32_t) r[which] << 8 | r[which + 1];
}

static int32_t fetched(struct C140* c, const struct C140Wiring* w, unsigned n, const struct C140Voice* v) {
	uint32_t const at = ((uint32_t) v->bank << 16) + v->start + (uint32_t) v->place;
	if (!w->isC219) {
		uint16_t const word = w->read(at) & 0xFFF0;
		return v->mode & C140_PACKED ? unpacked[0][word >> 8] : (int16_t) word >> 4;
	}
	static const uint16_t banks[4] = { 0x1F7, 0x1F1, 0x1F3, 0x1F5 };
	int32_t value;
	if (v->mode & C219_NOISE) {
		c->noise = (uint16_t) (c->noise >> 1 ^ (c->noise & 1 ? 0xFFF6 : 0));
		value = (int16_t) c->noise;
	} else {
		uint8_t const byte = (uint8_t) w->read((c->registers[banks[n / 4]] & 3u) * 0x20000 + at);
		value = v->mode & C219_PACKED ? unpacked[1][byte] : (int8_t) byte * 8;
	}
	return v->mode & C219_TURNED ? -value : value;
}

static void sample(struct C140* c, const struct C140Wiring* w, struct ArcStream* to) {
	int32_t left = 0, right = 0;
	for (unsigned n = 0; n < (w->isC219 ? C219_VOICES : C140_VOICES); n++) {
		struct C140Voice* const v = &c->voice[n];
		const uint8_t* const r = &c->registers[n * EACH];
		uint32_t const pace = pair(r, PACE) * 2;
		if (!v->on || !pace) {
			continue;
		}
		uint32_t const sum = v->part + pace, steps = sum >> 16;
		v->part = (uint16_t) sum;
		v->place += (int32_t) steps;
		bool const noisy = w->isC219 && v->mode & C219_NOISE;
		if (v->place >= (int32_t) (v->end - v->start)) {
			if (!(v->mode & LOOPS) && !noisy) {
				v->on = 0;
				continue;
			}
			v->place = (int32_t) (v->loop - v->start);
		}
		if (steps) {
			v->before = v->last, v->last = fetched(c, w, n, v);
		}
		int32_t const value = (int32_t) (((int64_t) (v->last - v->before) * v->part) >> 16) + v->before;
		unsigned const shift = !w->isC219 ? 9 : noisy ? 13 : 8;
		int32_t const leftLoud = value * (r[LEFT] * 32 / C140_VOICES);
		left += (w->isC219 && v->mode & C219_LEFT_TURNED ? -leftLoud : leftLoud) >> shift;
		right += value * (r[RIGHT] * 32 / C140_VOICES) >> shift;
	}
	int32_t const most = 4095;                   // (an eighth of a full scale, as MAME has it)
	left = left > most ? most : left < -most - 1 ? -most - 1 : left, right = right > most ? most : right < -most - 1 ? -most - 1 : right;
	arcStreamAdd(to, (w->crossed ? right : left) * 8, (w->crossed ? left : right) * 8);
}

void c140To(struct C140* c, const struct C140Wiring* w, int64_t until, struct ArcStream* to) {
	for (; c->at < until; c->at++) {
		sample(c, w, to);
	}
}

uint8_t c140Read(const struct C140* c, const struct C140Wiring* w, unsigned which) {
	which &= C140_REGISTERS - 1;
	if (which < (w->isC219 ? C219_VOICES : C140_VOICES) * EACH && which % EACH == MODE) {
		return (uint8_t) ((c->voice[which / EACH].on ? PLAYS : 0) | (c->registers[which] & 0x3F));
	}
	return (uint8_t) (c->registers[which] + (!w->isC219 && which == TIMER));
}

static void start(struct C140* c, const struct C140Wiring* w, unsigned n) {
	const uint8_t* const r = &c->registers[n * EACH];
	unsigned const twice = w->isC219;
	c->voice[n] = (struct C140Voice) { .on = 1, .mode = r[MODE], .bank = r[BANK], .start = pair(r, START) << twice, .end = pair(r, END) << twice, .loop = pair(r, LOOP) << twice };
}

void c140Write(struct C140* c, const struct C140Wiring* w, unsigned which, uint8_t data, int64_t now) {
	which &= C140_REGISTERS - 1;
	which -= w->isC219 && which >= TIMER && which & 1 ? 8 : 0;
	c->registers[which] = data;
	if (which < (w->isC219 ? C219_VOICES : C140_VOICES) * EACH) {
		struct C140Voice* const v = &c->voice[which / EACH];
		if (which % EACH != MODE) {
			return;
		}
		if (data & ON || (!w->isC219 && data & PLAYS && v->on)) {
			start(c, w, which / EACH);
		} else {
			v->on = 0;
		}
	} else if (!w->isC219 && which == TAKEN) {
		c->irq = 0;
		if (c->registers[TIMER_ON] & 1) {
			c->rings = now + ((c->registers[TIMER] + 1) * 2ll * w->second + w->rate - 1) / w->rate;
		}
	} else if (!w->isC219 && which == TIMER_ON) {
		if (!(data & 1)) {
			c->irq = 0, c->rings = NEVER;
		} else if (c->rings == NEVER) {
			c->irq = 1;
		}
	}
}

int64_t c140Next(const struct C140* c) {
	return c->rings == NEVER ? INT64_MAX : c->rings;
}
bool c140Asks(struct C140* c, int64_t now) {
	if (c->rings <= now) {
		c->rings = NEVER, c->irq = 1;
	}
	return c->irq;
}

void c140Power(struct C140* c) {
	tables();
	memset(c, 0, sizeof(*c));
	c->rings = NEVER, c->noise = SEEDED;
}

void c140Frame(struct C140* c, int64_t samples, int64_t units) {
	c->at -= samples;
	c->rings -= c->rings < NEVER ? units : 0;
}

void c140Loaded(struct C140* c) {
	tables();
	c->at = 0;
	for (unsigned n = 0; n < C140_VOICES; n++) {
		struct C140Voice* const v = &c->voice[n];
		v->on &= 1;
		v->place = v->place < -(int64_t) v->start || v->place > 0x20000 ? 0 : v->place;  // (one whose loop begins before its start is below 0 there)
		v->last = (int16_t) v->last, v->before = (int16_t) v->before;
	}
	c->irq &= 1, c->rings = c->rings < 0 || c->rings > NEVER ? NEVER : c->rings;
}
