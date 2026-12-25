/* Copyright (c) Andrew Gardner
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/okim9810.cpp and okiadpcm.cpp (BSD-3-Clause; the latter by Andrew Gardner, Aaron Giles). */

#include "msm9810.h"

#include <string.h>

enum { ADPCM, ADPCM2, NONLINEAR, PLAIN };
enum { SINGLE, NEXT_PHRASE, PHRASE, PAUSE };
enum { STEPS = 49, PAUSE_STEPS = 16384 / MSM9810_STEP };

static int16_t changes[2][STEPS][16];

static void tablesMake(void) {
	static const uint16_t first[STEPS] = { 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
		230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552 };
	float second = 64;
	for (unsigned s = 0; s < STEPS; s++) {
		second *= 1.08f;
		for (unsigned kind = 0; kind < 2; kind++) {
			int const size = kind ? (int) second : first[s];
			for (unsigned n = 0; n < 16; n++) {
				int const change = (n & 4 ? size : 0) + (n & 2 ? size / 2 : 0) + (n & 1 ? size / 4 : 0) + size / 8;
				changes[kind][s][n] = (int16_t) (n & 8 ? -change : change);
			}
		}
	}
}

static uint8_t byteAt(const struct Msm9810Rom* rom, uint32_t at) {
	return at < rom->size ? rom->data[at] : 0;
}
static uint32_t placeAt(const struct Msm9810Rom* rom, uint32_t at) {
	return (uint32_t) byteAt(rom, at) << 16 | (uint32_t) byteAt(rom, at + 1) << 8 | byteAt(rom, at + 2);
}

static int32_t decode(struct Msm9810Voice* v, const struct Msm9810Rom* rom, uint32_t sample) {
	static const int8_t moves[2][8] = { { -1, -1, -1, -1, 2, 4, 6, 8 }, { -2, -2, -2, -2, 2, 6, 9, 11 } };
	if (v->kind >= NONLINEAR) {
		return (int8_t) byteAt(rom, v->at + sample) * 16;
	}
	unsigned const nibble = byteAt(rom, v->at + sample / 2) >> (sample & 1 ? 0 : 4) & 15;
	if (!sample) {
		v->signal = v->kind == ADPCM2 ? -2 : 0, v->step = 0;
	}
	int const signal = v->signal + changes[v->kind][v->step][nibble], step = v->step + moves[v->kind][nibble & 7];
	v->signal = (int16_t) (signal > 2047 ? 2047 : signal < -2048 ? -2048 : signal);
	v->step = (uint8_t) (step >= STEPS ? STEPS - 1 : step < 0 ? 0 : step);
	return v->signal;
}

static void phrase(struct Msm9810Voice* v, uint32_t start, uint32_t end, unsigned kind, unsigned rate) {
	v->sample = v->part = 0;
	v->at = start;
	v->count = (end - start + 1) * (kind < NONLINEAR ? 2 : 1);
	v->kind = (uint8_t) kind, v->rate = (uint8_t) rate;
}

static unsigned volumeOf(unsigned all, unsigned voice, unsigned side) {
	static const uint8_t volumes[16] = { 0x80, 0x65, 0x50, 0x40, 0x32, 0x28, 0x20, 0x19, 0x14, 0x10, 0x0C, 0x0A, 0x08, 0x06, 0x05, 0x04 };
	unsigned const down = voice + side + all * 3;
	return volumes[down < 15 ? down : 15];
}

// One step of a voice; false: it is silent
static bool voiceStep(struct Msm9810Voice* v, const struct Msm9810Rom* rom, bool smooth, int32_t* value) {
	static const uint16_t clocks[16] = { 1024, 512, 256, 128, 0, 640, 320, 160, 0, 768, 384, 192 };
	if (!clocks[v->rate]) {
		return false;
	}
	if (v->state == PAUSE) {
		if (--v->wait > 0) {
			return false;
		}
		v->state = NEXT_PHRASE;
	}
	if (v->state == NEXT_PHRASE) {
		if (v->left <= 0) {
			v->state = SINGLE;
			v->playing = false;
			return false;
		}
		uint8_t const flags = byteAt(rom, v->list);
		if (!(flags & 0x80)) {
			v->list++, v->left--;
			v->state = PAUSE;
			v->wait = (flags & 0x1F) * PAUSE_STEPS;
			return false;
		}
		phrase(v, placeAt(rom, v->list + 1), placeAt(rom, v->list + 5), flags >> 4 & 3, flags & 15);
		v->volume = byteAt(rom, v->list + 4) & 15;
		v->list += 8, v->left -= 8;
		v->state = PHRASE;
		if (!clocks[v->rate]) {
			return false;
		}
	}
	int32_t const length = clocks[v->rate];
	if (!v->part) {
		v->from = v->sample ? v->to : decode(v, rom, 0);
		v->to = decode(v, rom, v->sample + 1);
	}
	*value = smooth ? (v->from * length + (v->to - v->from) * (int32_t) v->part) / length : v->from;
	v->part += MSM9810_STEP;
	if (v->part >= (uint32_t) length) {
		v->part = 0;
		v->sample++;
	}
	if (v->sample >= v->count) {
		if (v->loops) {
			v->sample = 0;
		} else if (v->state == SINGLE) {
			v->playing = false;
		} else {
			v->state = NEXT_PHRASE;
		}
	}
	return true;
}

void msm9810Power(struct Msm9810* m) {
	tablesMake();
	memset(m, 0, sizeof(*m));
	for (unsigned i = 0; i < MSM9810_VOICES; i++) {
		m->voice[i].kind = ADPCM2, m->voice[i].rate = 2;
	}
}

void msm9810To(struct Msm9810* m, const struct Msm9810Rom* rom, int64_t steps, struct ArcStream* out) {
	bool const smooth = m->filter < 2;
	for (; m->made < steps; m->made++) {
		int32_t left = 0, right = 0;
		for (unsigned i = 0; i < MSM9810_VOICES; i++) {
			struct Msm9810Voice* const v = &m->voice[i];
			unsigned const volume = v->volume;
			int32_t value;
			if (v->playing && voiceStep(v, rom, smooth, &value)) {
				left += value * (int32_t) volumeOf(m->volume, volume, v->sideLeft);
				right += value * (int32_t) volumeOf(m->volume, volume, v->sideRight);
			}
		}
		arcStreamAdd(out, left, right);
	}
}

uint8_t msm9810Read(const struct Msm9810* m) {
	unsigned rest = 0;
	for (unsigned i = 0; i < MSM9810_VOICES; i++) {
		rest |= (unsigned) !m->voice[i].playing << i;
	}
	return (uint8_t) rest;
}

void msm9810Data(struct Msm9810* m, uint8_t data) {
	m->data = data;
	if (m->directs < sizeof(m->direct)) {
		m->direct[m->directs++] = data;
	}
}

void msm9810Command(struct Msm9810* m, const struct Msm9810Rom* rom, uint8_t data) {
	struct Msm9810Voice* const v = &m->voice[data & 7];
	switch (data >> 3) {
	case 0: case 1: case 2:  // starts, stops, loops: those voices whose bits are on
		for (unsigned i = 0; i < MSM9810_VOICES; i++) {
			bool const chosen = m->data >> i & 1;
			if (data >> 3 == 2) {
				m->voice[i].loops = chosen;
			} else if (chosen) {
				m->voice[i].playing = data >> 3 == 0;
			}
		}
		break;
	case 3:
		m->volume = m->data >> 3 & 3, m->filter = m->data >> 1 & 3;
		break;
	case 5: {  // a phrase of the table at the ROM's start
		uint32_t const at = m->data * 8U, start = placeAt(rom, at + 1), end = placeAt(rom, at + 5);
		uint8_t const flags = byteAt(rom, at);
		if (flags & 0x80) {
			v->list = start, v->left = (int32_t) (end - start + 1);
			v->state = NEXT_PHRASE;
		} else {
			v->state = SINGLE;
			phrase(v, start, end, flags >> 4 & 3, flags & 15);
		}
		break;
	}
	case 6:
		if (!(data & 4)) {
			const uint8_t* const d = m->direct;
			v->state = SINGLE;
			phrase(v, (uint32_t) d[0] << 16 | (uint32_t) d[1] << 8 | d[2], (uint32_t) d[3] << 16 | (uint32_t) d[4] << 8 | d[5], d[6] >> 2 & 3, d[6] >> 4);
		}
		break;
	case 7: v->volume = m->data & 15; break;
	case 8: v->sideLeft = m->data >> 4, v->sideRight = m->data & 15; break;
	}
	m->directs = 0;
}

void msm9810Frame(struct Msm9810* m, int64_t steps) {
	m->made -= steps;
}

void msm9810Loaded(struct Msm9810* m) {
	tablesMake();
	m->made = m->made < 0 || m->made > 16 ? 0 : m->made;
	m->directs = m->directs > sizeof(m->direct) ? 0 : m->directs;
	m->volume &= 3, m->filter &= 3;
	for (unsigned i = 0; i < MSM9810_VOICES; i++) {
		struct Msm9810Voice* const v = &m->voice[i];
		v->kind &= 3, v->rate &= 15, v->state &= 3, v->volume &= 15, v->sideLeft &= 15, v->sideRight &= 15;
		v->step = v->step >= STEPS ? 0 : v->step;
		v->from = v->from < -2048 || v->from > 2047 ? 0 : v->from, v->to = v->to < -2048 || v->to > 2047 ? 0 : v->to;
		v->part = v->part >= 1024 ? 0 : v->part / MSM9810_STEP * MSM9810_STEP;
	}
}
