/* Copyright (c) Tatsuyuki Satoh, Frank Palazzolo, Couriersud, Jonathan Gevaryahu
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/vlm5030.cpp, and the VLM5030's tables in its devices/sound/tms5110r.hxx (BSD-3-Clause). */

#include "vlm5030.h"

#include <string.h>

enum { IDLE, SETUP, WAITS, RUNS, STOPS };
enum { PARTS = 4 };            // of a frame, at each of which the filter's settings move on by one
enum { UNIT = 512, LOUD = 64, CHANGE = 8, HISS = 1 };  // a whole in the filter; an output of 512 is 32,768; how much higher or lower a voice can be
enum { FRAME_BYTES = 6 };
enum { ENDS = 2, SPECIAL = 1 };  // the lowest bits of a frame that isn't one
enum { NOISE_START = 1 };

static const uint8_t samplesOf[8] = { 40, 30, 20, 20, 40, 60, 50, 50 };  // to a part of a frame, by the parameter's bits 3 to 5

static const int16_t energies[32] = {
	0, 1, 2, 3, 5, 6, 7, 9, 11, 13, 15, 17, 19, 22, 24, 27, 31, 34, 38, 42, 47, 51, 57, 62, 68, 75, 82, 89, 98, 107, 116, 127,
};
static const int16_t pitches[32] = {
	0, 21, 22, 23, 24, 25, 26, 27, 28, 29, 31, 33, 35, 37, 39, 41, 43, 45, 49, 53, 57, 61, 65, 69, 73, 77, 85, 93, 101, 109, 117, 125,
};
static const int16_t firsts[64] = {
	390, 403, 414, 425, 434, 443, 450, 457, 463, 469, 474, 478, 482, 485, 488, 491, 494, 496, 498, 499, 501, 502, 503, 504, 505, 506, 507, 507, 508, 508, 509, 509,
	-390, -376, -360, -344, -325, -305, -284, -261, -237, -211, -183, -155, -125, -95, -64, -32, 0, 32, 64, 95, 125, 155, 183, 211, 237, 261, 284, 305, 325, 344, 360, 376,
};
static const int16_t seconds[32] = {
	0, 50, 100, 149, 196, 241, 284, 325, 362, 396, 426, 452, 473, 490, 502, 510, 0, -510, -502, -490, -473, -452, -426, -396, -362, -325, -284, -241, -196, -149, -100, -50,
};
// Where each stage's number is in a frame, and of how many bits. Those after the first two are the setting itself.
static const struct { uint8_t at, bits; } places[VLM5030_STAGES] = {
	{ 42, 6 }, { 37, 5 }, { 33, 4 }, { 29, 4 }, { 26, 3 }, { 23, 3 }, { 20, 3 }, { 17, 3 }, { 14, 3 }, { 11, 3 },
};

static uint8_t romRead(const struct Vlm5030Rom* r, uint16_t at) {
	return at < r->size ? r->data[at] : 0;
}

static unsigned bits(const struct Vlm5030* v, const struct Vlm5030Rom* r, unsigned at, unsigned count) {
	uint16_t const from = (uint16_t) (v->address + (at >> 3));
	return (unsigned) (romRead(r, from) | romRead(r, (uint16_t) (from + 1)) << 8) >> (at & 7) & ((1u << count) - 1);
}

static int16_t setting(unsigned stage, unsigned number, unsigned count) {
	if (stage < 2) {
		return stage ? seconds[number] : firsts[number];
	}
	unsigned const sign = 1u << (count - 1);
	return (int16_t) (((int) (number ^ sign) - (int) sign) * (UNIT >> (count - 1)));  // (a fraction with a sign)
}

// The next frame. Gives how many parts it has; 0 at the end.
static uint8_t frameRead(struct Vlm5030* v, const struct Vlm5030Rom* r) {
	uint8_t const first = romRead(r, v->address);
	v->old = v->next;
	if (first & SPECIAL) {
		memset(&v->next, 0, sizeof(v->next));
		v->address++;
		return (uint8_t) (first & ENDS ? 0 : ((first >> 2) + 1) * 2 * PARTS);  // (some silent ones)
	}
	v->next.pitch = pitches[bits(v, r, 1, 5)];
	if (v->next.pitch) {
		v->next.pitch = (int16_t) (v->next.pitch + (v->parameter & 0x80 ? -CHANGE : v->parameter & 0x40 ? CHANGE : 0));
	}
	v->next.energy = energies[bits(v, r, 6, 5)];
	for (unsigned i = 0; i < VLM5030_STAGES; i++) {
		v->next.k[i] = setting(i, bits(v, r, places[i].at, places[i].bits), places[i].bits);
	}
	v->address += FRAME_BYTES;
	return PARTS;
}

static int16_t between(int from, int to, int part) {
	return (int16_t) (from + (to - from) * part / PARTS);
}

static void partBegins(struct Vlm5030* v, const struct Vlm5030Rom* r) {
	v->samples = samplesOf[v->parameter >> 3 & 7];
	if (!v->intervals) {
		v->intervals = frameRead(v, r);
		if (!v->intervals) {
			v->intervals = PARTS;
			v->phase = STOPS;  // (once the last frame has died away)
		}
		v->now = v->old, v->target = v->next;
		if (!v->now.energy) {  // (from silence it doesn't slide)
			v->target = v->now;
		}
	}
	// 2,400 bits a second have it take every step from frame to frame, 4,800 each second one, and 9,600 none.
	v->intervals = (uint8_t) (v->intervals - (v->parameter & 2 ? 4 : v->parameter & 1 ? 2 : 1));
	int const part = PARTS - v->intervals % PARTS;
	v->now.energy = between(v->old.energy, v->target.energy, part);
	v->now.pitch = v->old.pitch > HISS ? between(v->old.pitch, v->target.pitch, part) : v->now.pitch;
	for (unsigned i = 0; i < VLM5030_STAGES; i++) {
		v->now.k[i] = between(v->old.k[i], v->target.k[i], part);
	}
}

static int32_t filter(struct Vlm5030* v, int32_t in) {
	int32_t u[VLM5030_STAGES + 1];
	const int16_t* const k = v->now.k;
	u[VLM5030_STAGES] = in;
	for (unsigned i = VLM5030_STAGES; i-- > 0;) {
		u[i] = u[i + 1] + k[i] * v->x[i] / UNIT;
	}
	for (unsigned i = VLM5030_STAGES - 1; i > 0; i--) {
		v->x[i] = v->x[i - 1] - k[i - 1] * u[i - 1] / UNIT;
	}
	return v->x[0] = u[0];
}

static int32_t sample(struct Vlm5030* v, const struct Vlm5030Rom* r) {
	if (v->phase == SETUP) {
		v->phase = WAITS;
	}
	if (v->phase < RUNS) {
		return 0;
	}
	if (!v->samples) {
		if (v->phase == STOPS) {
			v->phase = IDLE, v->busy = 0;
			return 0;
		}
		partBegins(v, r);
	}
	int32_t in = 0;
	if (v->old.energy && v->old.pitch <= HISS) {
		// (Nobody knows the circuit that makes its noise.)
		v->noise = v->noise >> 1 ^ (v->noise & 1 ? 0x12000 : 0);
		in = v->noise & 1 ? v->now.energy : -v->now.energy;
	} else if (v->old.energy && !v->pulse) {
		in = v->now.energy;
	}
	int32_t const out = filter(v, in);
	v->samples--;
	v->pulse = (uint8_t) (v->pulse + 1);
	v->pulse = v->pulse >= v->now.pitch ? 0 : v->pulse;
	return (out < -UNIT ? -UNIT : out >= UNIT ? UNIT - 1 : out) * LOUD;
}

void vlm5030Power(struct Vlm5030* v) {
	memset(v, 0, sizeof(*v));
	v->noise = NOISE_START;
}

void vlm5030To(struct Vlm5030* v, const struct Vlm5030Rom* r, int64_t clock, struct ArcStream* s) {
	for (; v->at + VLM5030_CLOCKS <= clock; v->at += VLM5030_CLOCKS) {
		int32_t const level = sample(v, r);
		arcStreamAdd(s, level, level);
	}
}

void vlm5030Data(struct Vlm5030* v, uint8_t data) {
	v->latch = data;
}

void vlm5030Vcu(struct Vlm5030* v, bool high) {
	v->vcu = high;
}

void vlm5030Reset(struct Vlm5030* v, bool high) {
	if (v->rst && !high) {
		v->parameter = v->latch;
	} else if (!v->rst && high && v->busy) {
		struct Vlm5030 const was = *v;
		vlm5030Power(v);
		v->at = was.at, v->noise = was.noise, v->st = was.st, v->vcu = was.vcu, v->latch = was.latch;
	}
	v->rst = high;
}

void vlm5030Start(struct Vlm5030* v, const struct Vlm5030Rom* r, bool high) {
	if (!v->st && high) {
		v->phase = SETUP;
		v->busy = 1;
	} else if (v->st && !high && v->vcu) {
		v->high = (uint16_t) (v->latch << 8 | 1);
	} else if (v->st && !high) {
		if (v->high) {
			v->address = (uint16_t) ((v->high & 0xFF00) + v->latch);
			v->high = 0;
		} else {  // (by a table at the ROM's beginning)
			uint16_t const at = (uint16_t) ((v->latch & 0xFE) | (v->latch & 1) << 8);
			v->address = (uint16_t) (romRead(r, at) << 8 | romRead(r, (uint16_t) (at + 1)));
		}
		v->samples = samplesOf[v->parameter >> 3 & 7];
		v->intervals = PARTS;
		v->phase = RUNS;
	}
	v->st = high;
}

void vlm5030Frame(struct Vlm5030* v, int64_t clocks) {
	v->at -= clocks;
}

static void frameLoaded(struct Vlm5030Frame* f) {
	f->energy = f->energy < 0 || f->energy > 127 ? 0 : f->energy;
	f->pitch = f->pitch < 0 || f->pitch > 125 + CHANGE ? 0 : f->pitch;
	for (unsigned i = 0; i < VLM5030_STAGES; i++) {
		f->k[i] = f->k[i] < -UNIT || f->k[i] > UNIT ? 0 : f->k[i];
	}
}

void vlm5030Loaded(struct Vlm5030* v) {
	v->at = v->at < -100000 || v->at > 1000000 ? 0 : v->at;
	frameLoaded(&v->old);
	frameLoaded(&v->next);
	frameLoaded(&v->target);
	frameLoaded(&v->now);
	for (unsigned i = 0; i < VLM5030_STAGES; i++) {
		v->x[i] = v->x[i] < -(1 << 20) || v->x[i] > 1 << 20 ? 0 : v->x[i];
	}
	v->phase = v->phase <= STOPS ? v->phase : IDLE;
	v->noise = v->noise & 0x1FFFF ? v->noise & 0x1FFFF : NOISE_START;
}
