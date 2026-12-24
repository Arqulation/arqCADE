/* Copyright (c) Nicola Salmoria, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/namco.cpp (BSD-3-Clause). */

#include "wsg8.h"

#include <string.h>

enum { STEPS = 4, PLACE = 18, PHASE = 0x7FFFFF, HALFWAY = 8, FULL = 32768, LOUDEST = 128 * WSG8_VOICES, BUFFER = 128 };  // STEPS: of a phase in a sample
enum { HOLD = 4, BEAT = 0xFFF, HISS = 7, TAPS = 0x28000, SEEDS = 0x1FFFF };  // the noise's

struct Voice {
	uint32_t pace;
	unsigned wave;
	int32_t left, right;
	bool noise;
};

static struct Voice voiceOf(const struct Wsg8* w, const struct Wsg8Wiring* wiring, unsigned v) {
	if (wiring->waves) {
		const uint8_t* const r = &w->ram[8 * v];
		int32_t const loud = r[3] & 15;
		return (struct Voice) { r[4] | (uint32_t) r[5] << 8 | (uint32_t) (r[6] & 15) << 16, r[6] >> 4 & 7, loud, loud, false };
	}
	const uint8_t *const r = &w->ram[0x100 + 8 * v], *const before = &w->ram[0x100 + 8 * ((v + 7) & 7)];
	return (struct Voice) { r[3] | (uint32_t) r[2] << 8 | (uint32_t) (r[1] & 15) << 16, r[1] >> 4, r[0] & 15, wiring->sides ? r[4] & 15 : r[0] & 15,
		before[4] >> 7 };
}

static int32_t hiss(struct Wsg8* w, unsigned v, uint32_t pace, uint8_t hold) {
	int32_t sum = 0;
	for (unsigned i = 0; i < STEPS; i++) {
		sum += w->high[v] ? HISS : -HISS;
		if (w->hold[v]) {
			w->hold[v]--;
			continue;
		}
		w->hold[v] = hold;
		uint32_t const beat = w->rest[v] + ((pace & 0xFF) << 4);
		if (beat > BEAT) {
			w->high[v] ^= (w->seed[v] + 1) >> 1 & 1;
			w->seed[v] = (w->seed[v] ^ (w->seed[v] & 1 ? TAPS : 0)) >> 1;
		}
		w->rest[v] = beat & BEAT;
	}
	return sum;
}

void wsg8To(struct Wsg8* w, const struct Wsg8Wiring* wiring, int64_t sample, struct ArcStream* to) {
	int32_t left[BUFFER], right[BUFFER];
	unsigned const place = PLACE + wiring->slow;  // (a phase has one bit more there)
	while (w->at < sample) {
		unsigned const n = sample - w->at > BUFFER ? BUFFER : (unsigned) (sample - w->at);
		memset(left, 0, n * sizeof(*left));
		memset(right, 0, n * sizeof(*right));
		for (unsigned v = 0; v < WSG8_VOICES && w->on; v++) {
			struct Voice const voice = voiceOf(w, wiring, v);
			if (voice.noise && (voice.left | voice.right)) {
				for (unsigned i = 0; i < n; i++) {
					int32_t const sum = hiss(w, v, voice.pace, (uint8_t) (HOLD << wiring->slow));
					left[i] += sum * (voice.left >> 1), right[i] += sum * (voice.right >> 1);
				}
			} else if (voice.left | voice.right) {
				int8_t wave[32];
				for (unsigned i = 0; i < 32; i++) {
					unsigned const at = voice.wave << 5 | i;
					wave[i] = (int8_t) (wiring->waves ? wiring->waves[at] & 15 : at & 1 ? w->ram[at >> 1] & 15 : w->ram[at >> 1] >> 4);
				}
				uint32_t phase = w->phase[v];
				for (unsigned i = 0; i < n; i++) {
					int32_t sum = -STEPS * HALFWAY;
					for (unsigned k = 0; k < STEPS; k++) {
						sum += wave[phase >> place & 31];
						phase += voice.pace;
					}
					left[i] += sum * voice.left, right[i] += sum * voice.right;
				}
				w->phase[v] = phase & ((1u << (place + 5)) - 1);
			}
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(to, left[i] * (FULL / LOUDEST / STEPS), right[i] * (FULL / LOUDEST / STEPS));
		}
		w->at += n;
	}
}

uint8_t wsg8Read(const struct Wsg8* w, const struct Wsg8Wiring* wiring, unsigned at) {
	at &= WSG8_RAM - 1;
	return !wiring->waves && (at & 0x3C7) == 0x105 ? w->phase[at >> 3 & 7] >> (PLACE + wiring->slow) & 31 : w->ram[at];
}

bool wsg8Heard(const struct Wsg8Wiring* wiring, unsigned at) {
	return (at & (WSG8_RAM - 1)) < (wiring->waves ? 0x40 : 0x140);
}

void wsg8Write(struct Wsg8* w, const struct Wsg8Wiring* wiring, unsigned at, uint8_t data) {
	at &= WSG8_RAM - 1;
	if (wiring->waves && (at & 0x3C7) == 2 && w->ram[at] != data) {      // it sets the place in the wave
		w->phase[at >> 3] = (w->phase[at >> 3] & ((1 << PLACE) - 1)) | (uint32_t) (data & 31) << PLACE;
	}
	w->ram[at] = data;
}

void wsg8On(struct Wsg8* w, bool on) {
	w->on = on;
}

void wsg8Power(struct Wsg8* w) {
	memset(w, 0, sizeof(*w));
	w->on = 1;
	for (unsigned v = 0; v < WSG8_VOICES; v++) {
		w->seed[v] = 1;
	}
}

void wsg8Frame(struct Wsg8* w, int64_t samples) {
	w->at -= samples;
}

void wsg8Loaded(struct Wsg8* w) {
	for (unsigned v = 0; v < WSG8_VOICES; v++) {
		w->phase[v] &= 2 * PHASE + 1, w->rest[v] &= BEAT, w->high[v] &= 1, w->hold[v] = w->hold[v] > 2 * HOLD ? 0 : w->hold[v];
		w->seed[v] = (w->seed[v] & (SEEDS << 1 | 1)) ? w->seed[v] & (SEEDS << 1 | 1) : 1;
	}
	w->on &= 1;
	w->at = w->at < 0 || w->at > WSG8_RATE ? 0 : w->at;
	memset(w->spare, 0, sizeof(w->spare));
}
