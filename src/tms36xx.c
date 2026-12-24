/* Copyright (c) Juergen Buchmueller
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/tms36xx.cpp (BSD-3-Clause). */

#include "tms36xx.h"

#include <string.h>

enum { MOST = 0x7FFF, TUNE = 96, TONES = 12, NOTES = 4, HALF = TMS36XX_VOICES };

// The tunes: what is played on the 16 foot voice and on the 4 foot one, a tone's number being its half-tones above a C, from 1 on; 0: nothing new
static const uint8_t tune1[TUNE][2] = {
	{ 37, 25 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 49 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 0 },
	{ 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 25 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 49 }, { 44, 0 },
	{ 37, 0 }, { 44, 0 }, { 37, 0 }, { 44, 0 }, { 37, 0 }, { 44, 0 },
};
static const uint8_t tune2[TUNE][2] = {
	{ 39, 0 }, { 38, 0 }, { 39, 0 }, { 38, 0 }, { 39, 0 }, { 34, 0 }, { 37, 0 }, { 35, 0 }, { 32, 0 }, { 15, 0 }, { 20, 0 }, { 23, 0 }, { 27, 0 },
	{ 32, 0 }, { 34, 0 }, { 15, 0 }, { 22, 0 }, { 27, 0 }, { 31, 0 }, { 34, 0 }, { 35, 0 }, { 15, 0 }, { 20, 0 }, { 23, 0 }, { 39, 0 }, { 38, 0 },
	{ 39, 0 }, { 38, 0 }, { 39, 0 }, { 34, 0 }, { 37, 0 }, { 35, 0 }, { 32, 0 }, { 15, 0 }, { 20, 0 }, { 23, 0 }, { 27, 0 }, { 32, 0 }, { 34, 0 },
	{ 15, 0 }, { 22, 0 }, { 27, 0 }, { 35, 0 }, { 34, 0 }, { 0, 32 }, { 15, 0 }, { 20, 0 }, { 0, 0 },
};
static const uint8_t tune3[TUNE][2] = {
	{ 34, 15 }, { 0, 0 }, { 34, 0 }, { 0, 0 }, { 34, 0 }, { 0, 0 }, { 34, 22 }, { 0, 0 }, { 32, 0 }, { 0, 0 }, { 30, 0 }, { 0, 0 }, { 30, 18 },
	{ 0, 0 }, { 29, 18 }, { 0, 0 }, { 27, 18 }, { 0, 0 }, { 27, 22 }, { 0, 0 }, { 30, 0 }, { 0, 0 }, { 34, 0 }, { 0, 0 }, { 39, 15 }, { 0, 0 },
	{ 0, 15 }, { 0, 18 }, { 0, 22 }, { 0, 27 }, { 39, 15 }, { 0, 0 }, { 37, 0 }, { 0, 0 }, { 35, 0 }, { 0, 0 }, { 35, 23 }, { 0, 0 }, { 34, 0 },
	{ 0, 0 }, { 32, 0 }, { 0, 0 }, { 32, 20 }, { 0, 0 }, { 34, 0 }, { 0, 0 }, { 35, 0 }, { 0, 0 }, { 34, 22 }, { 0, 0 }, { 35, 0 }, { 0, 0 }, { 34, 0 },
	{ 0, 0 }, { 38, 22 }, { 0, 0 }, { 35, 0 }, { 0, 0 }, { 34, 0 }, { 0, 0 }, { 34, 18 }, { 0, 0 }, { 32, 0 }, { 0, 0 }, { 30, 0 }, { 0, 0 },
	{ 30, 15 }, { 0, 0 }, { 29, 0 }, { 0, 0 }, { 27, 0 }, { 0, 0 }, { 29, 17 }, { 0, 0 }, { 29, 0 }, { 0, 0 }, { 29, 0 }, { 0, 0 }, { 29, 23 },
	{ 0, 0 }, { 30, 0 }, { 0, 0 }, { 29, 18 }, { 0, 0 }, { 27, 15 }, { 0, 0 }, { 30, 22 }, { 0, 0 }, { 34, 18 }, { 0, 0 }, { 39, 15 }, { 0, 0 },
	{ 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },
};
static const uint8_t (*const tunes[])[2] = { NULL, tune1, tune2, tune3 };
static const uint8_t above[TMS36XX_VOICES] = { 0, 12, 19, 24, 31, 36 };  // how many half-tones a voice is above the note: 16', 8', 5 1/3', 4', 2 2/3', 2'

static int32_t pitchOf(const struct Tms36xx* t, const struct Tms36xxWiring* w, unsigned tone) {
	static const uint32_t parts[TONES] = { 118921, 125992, 133484, 141421, 149831, 158740, 168179, 178180, 188775, 200000, 211892, 224492 };
	uint64_t const part = (UINT64_C(1024) * parts[(tone - 1) % TONES] << (tone - 1) / TONES) / 200000;  // (in whole numbers, as MAME has it)
	return (int32_t) (part * (w->clock << t->octave) / 1024);
}

static void sound(struct Tms36xx* t, const struct Tms36xxWiring* w, unsigned voice, unsigned tone) {
	if (tone) {
		unsigned const n = voice + (t->second ? HALF : 0);
		t->pitch[n] = pitchOf(t, w, tone), t->level[n] = MOST;
	}
}

static void next(struct Tms36xx* t, const struct Tms36xxWiring* w) {
	t->second ^= 1;
	if (t->tune == NOTES) {
		for (unsigned i = 0; i < TMS36XX_VOICES; i++) {
			sound(t, w, i, TONES + t->place + above[i]);
		}
	} else {
		sound(t, w, 0, tunes[t->tune][t->place][0]);
		sound(t, w, 3, tunes[t->tune][t->place][1]);
	}
	t->place++;
}

void tms36xxTo(struct Tms36xx* t, const struct Tms36xxWiring* w, int64_t sample, struct ArcStream* s) {
	int32_t const rate = (int32_t) (w->clock * TMS36XX_RATE), speed = w->beat ? MOST * 1000 / w->beat : 0;
	int32_t decay[TMS36XX_VOICES], voices = 0;
	for (unsigned i = 0; i < TMS36XX_VOICES; i++) {
		decay[i] = w->decay[i] ? MOST * 1000 / w->decay[i] : 0;
		voices += w->decay[i] && !(w->off >> i & 1) ? 2 : 0;
	}
	for (; t->at < sample; t->at++) {
		int32_t sum = 0;
		if (!t->tune || !voices) {
			arcStreamAdd(s, 0, 0);
			continue;
		}
		for (unsigned i = 0; i < 2 * TMS36XX_VOICES; i++) {
			if (t->level[i] > 0) {
				t->fall[i] -= decay[i % HALF];
				while (t->fall[i] <= 0) {
					t->fall[i] += rate;
					if (t->level[i]-- <= 0) {
						t->pitch[i] = 0, t->level[i] = 0;
						break;
					}
				}
			}
		}
		t->beat -= speed;
		if (t->beat <= 0) {
			int32_t const n = -t->beat / rate + 1;
			t->beat += n * rate, t->wait -= n;
			if (t->wait <= 0) {
				t->wait += MOST;
				if (t->place < (t->tune == NOTES ? TONES + 1 : TUNE)) {
					next(t, w);
					t->place = t->tune == NOTES ? TUNE : t->place;
				}
			}
		}
		for (unsigned i = 0; i < 2 * TMS36XX_VOICES; i++) {
			if (decay[i % HALF] && !(w->off >> i % HALF & 1) && t->pitch[i]) {
				t->count[i] -= t->pitch[i];
				while (t->count[i] <= 0) {
					t->count[i] += rate;
					t->high ^= (uint16_t) (1u << i);
				}
				sum += t->high >> i & 1 ? t->level[i] : 0;
			}
		}
		arcStreamAdd(s, sum / voices, sum / voices);
	}
}

void tms36xxTune(struct Tms36xx* t, uint8_t tune) {
	if ((tune & 3) != t->tune) {
		t->tune = tune & 3, t->place = 0;
	}
}

void tms36xxNote(struct Tms36xx* t, uint8_t octave, uint8_t note) {
	if (note <= TONES) {
		t->beat = t->wait = 0;
		memset(t->fall, 0, sizeof(t->fall));
		memset(t->count, 0, sizeof(t->count));
		t->octave = octave & 3, t->tune = NOTES, t->place = note;
	}
}

void tms36xxPower(struct Tms36xx* t) {
	memset(t, 0, sizeof(*t));
}

void tms36xxFrame(struct Tms36xx* t, int64_t samples) {
	t->at -= samples;
}

void tms36xxLoaded(struct Tms36xx* t) {
	t->at = 0;
	t->tune = t->tune > NOTES ? 0 : t->tune, t->place = t->place > TUNE ? TUNE : t->place, t->octave &= 3, t->second &= 1;
	t->beat = t->beat < 0 ? 0 : t->beat, t->wait = t->wait < 0 ? 0 : t->wait;
	for (unsigned i = 0; i < 2 * TMS36XX_VOICES; i++) {
		t->level[i] &= MOST, t->fall[i] = t->fall[i] < -MOST * 1000 ? 0 : t->fall[i], t->count[i] = t->count[i] < 0 ? 0 : t->count[i];
		t->pitch[i] = t->pitch[i] < 0 || t->pitch[i] > 0xFFFF ? 0 : t->pitch[i];
	}
}
