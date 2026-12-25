/* Copyright (c) Nicola Salmoria, Hiromitsu Shioya
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/k007232.cpp (BSD-3-Clause). */

#include "k007232.h"

#include <string.h>

enum { SPACE = 0x20000, PERIOD = 0x1000, ENDS = 0x80, SILENT = 0x40, LOOPS = 13 };

void k007232Power(struct K007232* k) {
	memset(k, 0, sizeof(*k));
	k->voices[0].counter = k->voices[1].counter = PERIOD;
	k->voices[0].volume[0] = k->voices[1].volume[1] = 255;
}

static uint32_t limit(const struct K007232Wiring* w) {
	return w->size < SPACE ? w->size : SPACE;
}

static uint8_t sample(const struct K007232Voice* v, const struct K007232Wiring* w, uint32_t address) {
	return w->rom[((v->bank | (address & (SPACE - 1)))) & (w->size - 1)];
}

static void voiceStep(struct K007232* k, unsigned n, const struct K007232Wiring* w, int32_t* first, int32_t* second) {
	struct K007232Voice* const v = &k->voices[n];
	uint32_t address = v->address & (SPACE - 1);
	while (v->counter <= v->step) {
		if (address >= limit(w) || (sample(v, w, address++) & ENDS)) {
			if (!(k->registers[LOOPS] >> n & 1)) {
				v->playing = 0;
				break;
			}
			address = v->start;
		}
		v->counter += PERIOD - v->step;
	}
	v->address = address;
	if (v->playing) {
		int const level = (sample(v, w, address) & 0x7F) - SILENT;
		v->counter -= K007232_CLOCKS / 4;
		*first += level * v->volume[0] * 2, *second += level * v->volume[1] * 2;
	}
}

void k007232To(struct K007232* k, const struct K007232Wiring* w, int64_t clock, struct ArcStream* s) {
	for (; k->at + K007232_CLOCKS <= clock; k->at += K007232_CLOCKS) {
		int32_t first = 0, second = 0;
		for (unsigned i = 0; i < 2; i++) {
			if (k->voices[i].playing) {
				voiceStep(k, i, w, &first, &second);
			}
		}
		if (w->tied) {
			first = second = first + second;
		}
		arcStreamAdd(s, first, second);
	}
}

static void start(struct K007232* k, const struct K007232Wiring* w, unsigned n) {
	struct K007232Voice* const v = &k->voices[n];
	if (v->start < limit(w)) {
		v->playing = 1;
		v->address = v->start;
		v->counter = PERIOD;
	}
}

void k007232Write(struct K007232* k, const struct K007232Wiring* w, unsigned n, uint8_t data) {
	if (n >= K007232_REGISTERS) {
		return;
	}
	k->registers[n] = data;
	if (n == K007232_PINS) {
		if (w->port) {
			w->port(data);
		}
	} else if (n < K007232_PINS) {
		unsigned const voice = n / 6;
		const uint8_t* const r = k->registers + 6 * voice;
		if (n % 6 < 2) {
			k->voices[voice].step = (uint16_t) ((r[1] & 15) << 8 | r[0]);
		} else if (n % 6 < 5) {
			k->voices[voice].start = (uint32_t) (r[4] & 1) << 16 | (uint32_t) r[3] << 8 | r[2];
		} else {
			start(k, w, voice);
		}
	}
}

uint8_t k007232Read(struct K007232* k, const struct K007232Wiring* w, unsigned n) {
	if (n == 5 || n == 11) {
		start(k, w, n / 6);
	}
	return 0;
}

void k007232Volume(struct K007232* k, unsigned voice, uint8_t first, uint8_t second) {
	k->voices[voice].volume[0] = first, k->voices[voice].volume[1] = second;
}

void k007232Banks(struct K007232* k, unsigned first, unsigned second) {
	k->voices[0].bank = first * SPACE, k->voices[1].bank = second * SPACE;
}

void k007232Frame(struct K007232* k, int64_t clocks) {
	k->at -= clocks;
}

void k007232Loaded(struct K007232* k) {
	k->at = k->at < -100000 || k->at > 1000000 ? 0 : k->at;
	for (unsigned i = 0; i < 2; i++) {
		struct K007232Voice* const v = &k->voices[i];
		v->step &= PERIOD - 1;
		v->counter = v->counter < 0 || v->counter > 2 * PERIOD ? PERIOD : v->counter;
		v->playing &= 1;
	}
}
