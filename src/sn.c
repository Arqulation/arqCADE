/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "sn.h"

#define SN76489_NAME(x) snTi##x
#define SN76489_TI 1
#include "sn76489.inc"

enum { DC = 14 };
static const int16_t loud[16] = { 8192, 6507, 5169, 4106, 3261, 2590, 2058, 1635, 1298, 1031, 819, 651, 517, 411, 326, 0 };  // (2 dB each)

static int32_t level(const struct Sn76489* c) {
	return (c->tone[0].output ? loud[c->tone[0].volume] : 0) + (c->tone[1].output ? loud[c->tone[1].volume] : 0)
		+ (c->tone[2].output ? loud[c->tone[2].volume] : 0) + (c->noise.output ? loud[c->noise.volume] : 0);
}

// Moves on by the steps in which none of its channels does anything, at most this many
static unsigned skip(struct Sn76489* c, unsigned most) {
	for (unsigned i = 0; i < 3; i++) {
		unsigned const quiet = c->tone[i].counter ? c->tone[i].counter - 1u : 0;
		most = most < quiet ? most : quiet;
	}
	unsigned const quiet = c->noise.counter ? c->noise.counter - 1u : 0;
	most = most < quiet ? most : quiet;
	for (unsigned i = 0; i < 3; i++) {
		c->tone[i].counter = (uint16_t) (c->tone[i].counter - most);
	}
	c->noise.counter = (uint16_t) (c->noise.counter - most);
	return most;
}

void snPower(struct Sn* s) {
	memset(s, 0, sizeof(*s));
	snTiPower(&s->chip);
	if (arcMameLike) {                                // (it has the chip hum until its volumes are written; what a real one starts with isn't settled)
		s->chip.tone[0].volume = s->chip.tone[1].volume = s->chip.tone[2].volume = s->chip.noise.volume = 0;
	}
}

void snTo(struct Sn* s, unsigned steps, int64_t step, struct ArcStream* to) {
	int64_t left = (step - s->at) / steps;
	if (left <= 0) {
		return;
	}
	s->at += left * steps;
	int32_t now = level(&s->chip);
	while (left--) {
		int32_t sum = 0;
		for (unsigned some = steps; some;) {
			unsigned n = skip(&s->chip, some);
			if (!n) {
				uint8_t output[4];
				snTiClock(&s->chip, output);
				now = level(&s->chip);
				n = 1;
			}
			sum += now * (int32_t) n, some -= n;
		}
		int32_t const sound = (int32_t) (sum / (int32_t) steps - (s->rest >> DC));
		s->rest += sound;
		arcStreamAdd(to, sound, sound);
	}
}

void snWrite(struct Sn* s, uint8_t data) {
	snTiWrite(&s->chip, data);
}

void snFrame(struct Sn* s, int64_t steps) {
	s->at -= steps;
}

void snLoaded(struct Sn* s) {
	snTiLoaded(&s->chip);
	s->at = s->at < -4096 || s->at > 4096 ? 0 : s->at;
}
