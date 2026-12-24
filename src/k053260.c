/* Copyright (c) Ernesto Corvi, Alex W. Jackson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k053260.cpp (BSD-3-Clause). */

#include "k053260.h"

#include <string.h>

enum { PERIOD = 0x1000, ROM_READ = 1, HEARD = 2 };
enum { KEYS = 0x28, STATUS = 0x29, KINDS = 0x2A, PLACE_01 = 0x2C, PLACE_23 = 0x2D, ROM_DATA = 0x2E, CONTROL = 0x2F };

// How loud a voice is on the left and on the right for each place: none, 0, 24, 35, 45, 55, 66 and 90 degrees
static const uint32_t places[8][2] = {
	{ 0, 0 }, { 65536, 0 }, { 59870, 26656 }, { 53684, 37950 }, { 46341, 46341 }, { 37950, 53684 }, { 26656, 59870 }, { 0, 65536 },
};

void k053260Power(struct K053260* k) {
	memset(k, 0, sizeof(*k));
}

static uint8_t rom(const struct K053260Wiring* w, uint32_t address) {
	address &= 0x1FFFFF;
	return address < w->size ? w->rom[address] : 0;
}

// Its position counts on before a sample is fetched: the byte at the start itself is never played.
static void voiceStep(struct K053260Voice* v, const struct K053260Wiring* w) {
	static const int8_t steps[16] = { 0, 1, 2, 4, 8, 16, 32, 64, -128, -64, -32, -16, -8, -4, -2, -1 };
	for (v->counter += K053260_CLOCKS; v->counter >= PERIOD; ) {
		v->counter += v->pitch - PERIOD;
		uint32_t at = ++v->position >> (v->packed ? 1 : 0);
		if (at > v->length) {
			if (!v->loops) {
				v->playing = 0;
				return;
			}
			v->position = at = 0, v->output = 0;
		}
		uint8_t const data = rom(w, v->backwards ? v->start - at : v->start + at);
		if (v->packed) {
			v->output = (int8_t) (v->output + steps[v->position & 1 ? data >> 4 : data & 15]);
		} else {
			v->output = (int8_t) data;
		}
	}
}

static int32_t clipped(int32_t x) {
	return x > 32767 ? 32767 : x < -32768 ? -32768 : x;
}

void k053260To(struct K053260* k, const struct K053260Wiring* w, int64_t clock, struct ArcStream* s) {
	for (; k->at + K053260_CLOCKS <= clock; k->at += K053260_CLOCKS) {
		int32_t left = 0, right = 0;
		if (k->mode & HEARD) {
			for (unsigned i = 0; i < K053260_VOICES; i++) {
				struct K053260Voice* const v = &k->voices[i];
				if (v->playing) {
					voiceStep(v, w);
				}
				if (v->playing) {
					left += v->output * (int32_t) (v->volume * places[v->place][0]) >> 15;
					right += v->output * (int32_t) (v->volume * places[v->place][1]) >> 15;
				}
			}
			left = clipped(left), right = clipped(right);
		}
		if (w->tied) {
			left = right = left + right;
		}
		arcStreamAdd(s, left, right);
		k->samples = (uint8_t) (k->samples + 1 < K053260_TIM2 ? k->samples + 1 : 0);
	}
}

static void voiceWrite(struct K053260Voice* v, unsigned n, uint8_t data) {
	switch (n) {
	case 0: v->pitch = (uint16_t) ((v->pitch & 0xF00) | data); break;
	case 1: v->pitch = (uint16_t) ((v->pitch & 0xFF) | (data & 15) << 8); break;
	case 2: v->length = (uint16_t) ((v->length & 0xFF00) | data); break;
	case 3: v->length = (uint16_t) ((v->length & 0xFF) | data << 8); break;
	case 4: v->start = (v->start & 0x1FFF00) | data; break;
	case 5: v->start = (v->start & 0x1F00FF) | (uint32_t) data << 8; break;
	case 6: v->start = (v->start & 0xFFFF) | (uint32_t) (data & 31) << 16; break;
	default: v->volume = data & 0x7F; break;
	}
}

static void keys(struct K053260* k, uint8_t data) {
	uint8_t const pressed = data & (uint8_t) ~k->on;
	for (unsigned i = 0; i < K053260_VOICES; i++) {
		struct K053260Voice* const v = &k->voices[i];
		v->backwards = data >> (4 + i) & 1;
		if (pressed >> i & 1) {
			v->position = v->packed;  // (it counts half bytes then, from the lower half of the first on)
			v->counter = PERIOD - K053260_CLOCKS;
			v->output = 0, v->playing = 1;
		} else if (!(data >> i & 1)) {
			v->position = 0, v->output = 0, v->playing = 0;
		}
	}
	k->on = data;
}

void k053260Write(struct K053260* k, unsigned n, uint8_t data) {
	n &= 0x3F;
	if (n >= 0x08 && n < KEYS) {
		voiceWrite(&k->voices[(n - 8) >> 3], n & 7, data);
		return;
	}
	switch (n) {
	case 0x02: case 0x03:
		k->ports[n] = data;
		break;
	case KEYS:
		keys(k, data);
		break;
	case KINDS:
		for (unsigned i = 0; i < K053260_VOICES; i++) {
			k->voices[i].loops = data >> i & 1, k->voices[i].packed = data >> (4 + i) & 1;
		}
		break;
	case PLACE_01: case PLACE_23: {
		unsigned const first = (n - PLACE_01) * 2;
		k->voices[first].place = data & 7, k->voices[first + 1].place = data >> 3 & 7;
		break;
	}
	case CONTROL:
		k->mode = data;
		break;
	default:
		break;
	}
}

uint8_t k053260Read(struct K053260* k, const struct K053260Wiring* w, unsigned n) {
	uint8_t data = 0;
	switch (n & 0x3F) {
	case 0x00: case 0x01:
		return k->ports[n & 1];
	case STATUS:
		for (unsigned i = 0; i < K053260_VOICES; i++) {
			data |= (uint8_t) (k->voices[i].playing << i);
		}
		return data;
	case ROM_DATA:
		if (k->mode & ROM_READ) {
			struct K053260Voice* const v = &k->voices[0];
			data = rom(w, v->start + v->position);
			v->position = (v->position + 1) & 0xFFFF;
		}
		return data;
	default:
		return 0;
	}
}

int64_t k053260Rises(const struct K053260* k, int64_t from) {
	int64_t const first = k->at + K053260_RISES;
	return from < first ? first : first + ((from - first) / K053260_CLOCKS + 1) * K053260_CLOCKS;
}

// (It rises with every 112th fall of SH1.)
int64_t k053260Tim2(const struct K053260* k, int64_t from) {
	enum { PERIOD_TIM2 = K053260_TIM2 * K053260_CLOCKS };
	int64_t const first = k->at + K053260_FALLS + (K053260_TIM2 - 1 - k->samples) * K053260_CLOCKS;
	return from <= first ? first : first + ((from - first + PERIOD_TIM2 - 1) / PERIOD_TIM2) * PERIOD_TIM2;
}

void k053260Frame(struct K053260* k, int64_t clocks) {
	k->at -= clocks;
}

void k053260Loaded(struct K053260* k) {
	k->at = k->at < -100000 || k->at > 1000000 ? 0 : k->at;
	k->samples %= K053260_TIM2;
	for (unsigned i = 0; i < K053260_VOICES; i++) {
		struct K053260Voice* const v = &k->voices[i];
		v->place &= 7, v->volume &= 0x7F, v->pitch &= 0xFFF, v->start &= 0x1FFFFF, v->position &= 0x3FFFF;
		v->counter = v->counter < 0 || v->counter > 2 * PERIOD ? 0 : v->counter;
		v->playing &= 1, v->loops &= 1, v->packed &= 1, v->backwards &= 1;
	}
}
