/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's exidy/exidy440_a.cpp (BSD-3-Clause). */

#include "exidycvsd.h"

#include <string.h>

enum { ONE = 1 << 30, FLATTEST = 44667660, STEEPEST = 1176176794, LOUD = 10000, SILENT_END = 512, ALL = 32768 };
enum { BUSY = 0x40, DONE = 0x80 };  // of a channel's control register

// How much of it is left after a sample of an MC3418 (50,700 a second here) and an MC3417 (half as many), less than ONE by this much
static const struct { uint32_t rises, falls, leaks; } paces[2] = { { 3559464, 3008771, 20970847 }, { 7107129, 6009112, 41532120 } };

static const int16_t taps[CVSD_TAPS / 2 + 1] = {  // (the other half is the same turned around)
	8, 4, -16, -32, -16, 16, 64, 64, -4, -64, -128, -32, 128, 128, 128, -64, -256, -256, 8, 256, 512, 128, -512, -1024, -512, 512, 2048, 4096, 4096,
};

static int64_t lost(int64_t value, uint32_t part) {
	return (value * part + ONE / 2) >> 30;
}

void exidyCvsdPower(struct ExidyCvsd* c) {
	memset(c, 0, sizeof(*c));
}

static void finish(struct ExidyVoice* v) {
	v->active = 0, v->left = 0;
	v->counter = 0, v->address = v->firstAddress + v->firstCounter;
	v->control = (uint8_t) ((v->control & ~BUSY) | DONE);
}

static void next(struct ExidyVoice* v, unsigned pace, bool bit, unsigned at) {  // the sample that this bit makes
	unsigned const all = pace ? 7 : 15;            // the last three of an MC3417, four of an MC3418
	v->level += bit ? v->slope : -v->slope;
	v->bits = (uint8_t) ((v->bits << 1 | bit) & all);
	v->level -= lost(v->level, paces[pace].leaks);
	if (!v->bits || v->bits == all) {              // all of them the same: steeper
		v->slope += lost(STEEPEST - v->slope, paces[pace].rises);
	} else {
		v->slope -= lost(v->slope, paces[pace].falls);
		v->slope = v->slope < FLATTEST ? FLATTEST : v->slope;
	}
	// (what is loud is squeezed)
	int64_t const size = (v->level < 0 ? -v->level : v->level) * LOUD >> 10, squeezed = size * ALL / (size + ((int64_t) ALL << 20));
	v->past[at % CVSD_PAST] = (int16_t) (v->level < 0 ? -squeezed : squeezed);

	int32_t sum = v->past[(at - CVSD_TAPS / 2) % CVSD_PAST] * taps[CVSD_TAPS / 2];
	for (unsigned k = 0; k < CVSD_TAPS / 2; k++) {
		sum += (v->past[(at - k) % CVSD_PAST] + v->past[(at - (CVSD_TAPS - 1 - k)) % CVSD_PAST]) * taps[k];
	}
	sum >>= 14;
	v->sample = (int16_t) (sum < -ALL ? -ALL : sum >= ALL ? ALL - 1 : sum);
}

static void start(struct ExidyVoice* v, bool isSlow) {
	unsigned bank = 0;
	while (bank < 4 && !(v->bank >> bank & 1)) {
		bank++;
	}
	v->from = (bank & 3) * 0x8000 + (uint32_t) v->address, v->total = (uint32_t) v->counter * 8;
	v->at = 0, v->left = v->total << isSlow;
	v->level = 0, v->slope = FLATTEST, v->bits = isSlow ? 2 : 10, v->sample = 0;
	memset(v->past, 0, sizeof(v->past));
	if (v->counter <= 3) {
		finish(v);
	}
}

void exidyCvsdTo(struct ExidyCvsd* c, const uint8_t* rom, size_t size, int64_t samples, struct ArcStream* out) {
	for (; c->samples < samples; c->samples++) {
		int32_t sides[2] = { 0 };
		for (unsigned i = 0; i < CVSD_VOICES; i++) {
			struct ExidyVoice* const v = &c->voices[i];
			unsigned const isSlow = i >> 1;
			if (!v->left) {
				continue;
			}
			unsigned const at = v->at >> isSlow, byte = v->from + (at >> 3);
			if (!(v->at & isSlow)) {
				next(v, isSlow, byte < size && rom[byte] >> (at & 7) & 1, at);
				v->sample = v->total - at < SILENT_END ? 0 : v->sample;
			}
			for (unsigned side = 0; side < 2; side++) {
				sides[side] += (int16_t) (v->sample * v->volumes[side] / 256);
			}
			v->at++, v->left--;
			unsigned const bytes = v->at >> isSlow >> 3;
			v->address = v->firstAddress + (int32_t) bytes, v->counter = v->firstCounter - (int32_t) bytes;
			if (v->counter <= 0) {
				finish(v);
			}
		}
		for (unsigned side = 0; side < 2; side++) {
			sides[side] = sides[side] < -ALL ? -ALL : sides[side] >= ALL ? ALL - 1 : sides[side];
		}
		arcStreamAdd(out, sides[0], sides[1]);
	}
}

uint8_t exidyCvsdRead(struct ExidyCvsd* c, unsigned at) {
	struct ExidyVoice* const v = &c->voices[at >> 2 & 3];
	uint8_t result = 0;
	if (at < 0x10) {
		int32_t const pair = at & 2 ? v->counter : v->address;
		result = (uint8_t) (at & 1 ? pair : pair >> 8);
	} else if (at < 0x14) {
		result = c->voices[at & 3].control;
		c->voices[at & 3].control &= (uint8_t) ~DONE;
	} else if (at == 0x14) {
		result = c->priority;
	} else if (at == 0x15) {
		c->interrupt &= (uint8_t) ~DONE;
		for (unsigned i = 0; i < CVSD_VOICES; i++) {
			c->interrupt |= c->voices[i].control & DONE;
		}
		result = c->interrupt;
	} else if (at == 0x16) {
		result = c->chain;
	}
	return result;
}

void exidyCvsdWrite(struct ExidyCvsd* c, unsigned at, uint8_t data) {
	if (at < 0x10) {
		struct ExidyVoice* const v = &c->voices[at >> 2];
		int32_t* const pair = at & 2 ? &v->counter : &v->address;
		*pair = at & 1 ? (*pair & 0xFF00) | data : (*pair & 0xFF) | data << 8;
	} else if (at < 0x14) {
		struct ExidyVoice* const v = &c->voices[at & 3];
		v->control = (uint8_t) ((v->control & 0xC0) | (data & 0x3F));
	} else if (at == 0x14) {
		c->priority = data;
		for (unsigned i = 0; i < CVSD_VOICES; i++) {
			struct ExidyVoice* const v = &c->voices[i];
			if (!v->active && data >> i & 1) {
				v->active = 1;
				v->control = (uint8_t) ((v->control | BUSY) & ~DONE);
				v->firstAddress = v->address, v->firstCounter = v->counter;
				start(v, i >> 1);
			} else if (v->active && !(data >> i & 1)) {
				v->active = 0, v->left = 0;
			}
		}
	} else if (at == 0x15) {
		c->interrupt = (uint8_t) ((c->interrupt & DONE) | (data & 0x7F));
	} else if (at == 0x16) {
		c->chain = data;
	}
}

void exidyCvsdFrame(struct ExidyCvsd* c, int64_t samples) {
	c->samples -= samples;
}

void exidyCvsdLoaded(struct ExidyCvsd* c) {
	for (unsigned i = 0; i < CVSD_VOICES; i++) {
		struct ExidyVoice* const v = &c->voices[i];
		v->level = v->level < -64ll * ONE || v->level > 64ll * ONE ? 0 : v->level;
		v->slope = v->slope < 0 || v->slope > STEEPEST ? FLATTEST : v->slope;  // (0 before its first sound)
		v->from &= 0x3FFFF, v->total &= 0x7FFFF;
		v->at &= 0xFFFFF, v->left &= 0xFFFFF;
		v->address &= 0x1FFFF, v->counter &= 0xFFFF, v->firstAddress &= 0xFFFF, v->firstCounter &= 0xFFFF;
	}
	c->samples = c->samples < 0 || c->samples > 2000 ? 0 : c->samples;
}
