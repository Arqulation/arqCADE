/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/exidysound.cpp (BSD-3-Clause). */

#include "exidysfx.h"

#include <string.h>

enum { LOUD = 32767 / 6 };     // one of the six voices
enum { HELD = 1, CLOCKED = 2, BYTES = 4, HEARD = 0x80 };  // a counter's control. The first's lowest bit holds all, the last's divides its clock by eight

static bool noise(struct ExidySfx* s) {  // 128 bits that move on by one; true when they give a pulse
	uint8_t const back = (uint8_t) ((s->noise[3] ^ s->noise[2]) >> 31);
	for (unsigned i = 3; i > 0; i--) {
		s->noise[i] = s->noise[i] << 1 | s->noise[i - 1] >> 31;
	}
	s->noise[0] = s->noise[0] << 1 | (back ^ s->before);
	s->before = back;
	return (s->noise[2] & 3) == 1;
}

static bool count(struct ExidySfxCounter* c) {  // true when its output goes up
	if (c->control & BYTES) {
		if (c->count & 0xFF) {
			c->count--;
			return false;
		}
		unsigned const high = c->count >> 8;
		if (!high) {
			c->high = 0;
			c->count = c->from;
			return false;
		}
		c->count = (uint16_t) ((high - 1) << 8 | (c->from & 0xFF));
		c->high = high == 1 ? 1 : c->high;
		return high == 1;
	}
	if (c->count) {
		c->count--;
		return false;
	}
	c->count = c->from;
	c->high ^= 1;
	return c->high;
}

static uint32_t clock(struct ExidySfx* s) {  // the 6840 for one of its clocks: how loud it is
	struct ExidySfxCounter* const c = s->counters;
	if (c[0].control & HELD) {
		return 0;
	}
	bool const isNoisy = !(c[0].control & c[1].control & c[2].control & CLOCKED), later = s->control & 1;
	bool pulse = isNoisy && !later && noise(s);
	bool const up = (c[0].control & CLOCKED || pulse) && count(&c[0]);
	uint32_t level = c[0].high && c[0].control & HEARD && !(s->control & 2) ? s->volumes[0] : 0;
	if (isNoisy && later) {                  // (the first counter gives the noise its clock)
		pulse = up && noise(s);
	}
	if (c[1].control & CLOCKED || pulse) {
		count(&c[1]);
	}
	level += c[1].high && c[1].control & HEARD ? s->volumes[1] : 0;
	if (c[2].control & CLOCKED || pulse) {
		c[2].eighths = c[2].control & 1 ? (c[2].eighths + 1) & 7 : 0;
		if (!c[2].eighths) {
			count(&c[2]);
		}
	}
	level += c[2].high && c[2].control & HEARD ? s->volumes[2] : 0;
	return level * LOUD / 7;
}

void exidySfxTo(struct ExidySfx* s, int64_t now, struct ArcStream* to) {
	while (s->at < now) {
		unsigned const left = EXIDY_SFX_CLOCKS - s->have, n = now - s->at < left ? (unsigned) (now - s->at) : left;
		for (unsigned i = 0; i < PIT8253_COUNTERS; i++) {
			s->sum += (uint32_t) pit8253Run(&s->pit, i, n) * LOUD;
		}
		unsigned const halves = s->half + n;
		for (unsigned i = 0; i < halves / 2; i++) {
			s->sum += 2 * clock(s);
		}
		s->half = halves & 1;
		s->at += n;
		if ((s->have += (uint8_t) n) == EXIDY_SFX_CLOCKS) {
			int32_t const level = (int32_t) (s->sum / EXIDY_SFX_CLOCKS);
			arcStreamAdd(to, level, level);
			s->have = 0, s->sum = 0;
		}
	}
}

uint8_t exidySfxRead(struct ExidySfx* s, unsigned at) {
	if (at < 2) {
		return 0;
	} else if (at & 1) {
		return s->second;
	}
	uint16_t const left = s->counters[at / 2 - 1].count;
	s->second = (uint8_t) left;
	return (uint8_t) (left >> 8);
}

void exidySfxWrite(struct ExidySfx* s, unsigned at, uint8_t data) {
	if (at == 0) {
		s->counters[s->counters[1].control & 1 ? 0 : 2].control = data;
	} else if (at == 1) {
		s->counters[1].control = data;
	} else if (!(at & 1)) {
		s->first = data;
	} else {
		struct ExidySfxCounter* const c = &s->counters[(at - 3) / 2];
		c->from = (uint16_t) (s->first << 8 | data);
		if (!(c->control & 0x10)) {
			c->count = c->from;
		}
	}
}

void exidySfxControl(struct ExidySfx* s, unsigned at, uint8_t data) {
	if (at) {
		s->volumes[at - 1] = data & 7;
	} else {
		s->control = data;
	}
}

void exidySfxReset(struct ExidySfx* s) {
	memset(s->counters, 0, sizeof(s->counters));
	memset(s->volumes, 0, sizeof(s->volumes));
	memset(s->noise, 0xFF, sizeof(s->noise));
	s->before = s->control = s->first = s->second = 0;
}

void exidySfxPower(struct ExidySfx* s) {
	memset(s, 0, sizeof(*s));
	pit8253Power(&s->pit);
	exidySfxReset(s);
}

void exidySfxFrame(struct ExidySfx* s, int64_t clocks) {
	s->at -= clocks;
}

void exidySfxLoaded(struct ExidySfx* s) {
	pit8253Loaded(&s->pit);
	s->half &= 1, s->before &= 1;
	s->have %= EXIDY_SFX_CLOCKS;
	s->sum = s->sum > 8 * 6 * LOUD ? 0 : s->sum;
	s->at = s->at < -64 || s->at > 1000000 ? 0 : s->at;
	for (unsigned i = 0; i < 3; i++) {
		s->counters[i].high &= 1, s->counters[i].eighths &= 7, s->volumes[i] &= 7;
	}
}
