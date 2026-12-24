/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/x1_010.cpp (BSD-3-Clause). */

#include "x1010.h"

#include <string.h>

enum { STATUS, LOUD, PITCH, PITCH_HIGH, START, END, REGISTERS = 8 };  // (for a wave: LOUD is its number, START the speed through the table END)
enum { ON = 1, WAVE = 2, ONCE = 4, HALVED = 0x80 };                   // STATUS
enum { WAVES = 0x1000, TABLE = 128, TABLE_SHIFT = 7, BLOCK_SHIFT = 12, AT_ONCE = 128, STILL_PITCH = 4 };

void x1010Load(struct X1010Rom* rom, const uint8_t* data, size_t size) {
	uint32_t whole = X1010_PART;
	while (whole < size && whole < X1010_PART * X1010_PARTS) {
		whole *= 2;
	}
	rom->data = data, rom->size = (uint32_t) size;
	for (unsigned i = 0; i < X1010_PARTS; i++) {
		rom->part[i] = i * X1010_PART & (whole - 1);
	}
}

void x1010Power(struct X1010* x) {
	memset(x, 0, sizeof(*x));
}

static int sampleAt(const struct X1010Rom* rom, uint32_t at) {
	uint32_t const place = rom->part[at / X1010_PART % X1010_PARTS] + at % X1010_PART;
	return place < rom->size ? (int8_t) rom->data[place] : 0;
}

static void sample(struct X1010* x, const struct X1010Rom* rom, unsigned v, int32_t* left, int32_t* right, int n) {
	uint8_t* const r = x->ram + v * REGISTERS;
	uint32_t const start = (uint32_t) r[START] << BLOCK_SHIFT, end = (0x100u - r[END]) << BLOCK_SHIFT;
	// (That a pitch of 0 plays all the same is MAME's: two early boards use it, and what the chip makes of it isn't known.)
	unsigned const pitch = r[PITCH] >> (r[STATUS] & HALVED ? 1 : 0), step = pitch ? pitch : STILL_PITCH;
	int const loudLeft = r[LOUD] >> 4, loudRight = r[LOUD] & 15;
	for (int i = 0; i < n; i++) {
		uint32_t const at = start + (x->place[v] >> 4);
		if (at >= end) {
			r[STATUS] &= (uint8_t) ~ON;
			return;
		}
		int const level = sampleAt(rom, at);
		left[i] += level * loudLeft, right[i] += level * loudRight;
		x->place[v] += step;
	}
}

static void wave(struct X1010* x, unsigned v, int32_t* left, int32_t* right, int n) {
	uint8_t* const r = x->ram + v * REGISTERS;
	const uint8_t* const dots = x->ram + (WAVES | (r[LOUD] << TABLE_SHIFT & (WAVES - 1)));
	const uint8_t* const table = x->ram + (r[END] << TABLE_SHIFT & (X1010_RAM - 1));
	unsigned const step = (unsigned) (r[PITCH_HIGH] << 8 | r[PITCH]) >> (r[STATUS] & HALVED ? 1 : 0);
	for (int i = 0; i < n; i++) {
		uint32_t const faded = x->fade[v] >> 10;
		if (r[STATUS] & ONCE && faded >= TABLE) {
			r[STATUS] &= (uint8_t) ~ON;
			return;
		}
		int const loud = table[faded % TABLE], level = (int8_t) dots[(x->place[v] >> 10) % TABLE];
		left[i] += level * (loud >> 4), right[i] += level * (loud & 15);
		x->place[v] += step, x->fade[v] += r[START];
	}
}

void x1010To(struct X1010* x, const struct X1010Rom* rom, int64_t samples, struct ArcStream* out) {
	while (x->at < samples) {
		int32_t left[AT_ONCE] = { 0 }, right[AT_ONCE] = { 0 };
		int const n = samples - x->at < AT_ONCE ? (int) (samples - x->at) : AT_ONCE;
		for (unsigned v = 0; v < X1010_VOICES; v++) {
			unsigned const status = x->ram[v * REGISTERS + STATUS];
			if (status & ON && status & WAVE) {
				wave(x, v, left, right, n);
			} else if (status & ON) {
				sample(x, rom, v, left, right, n);
			}
		}
		for (int i = 0; i < n; i++) {
			arcStreamAdd(out, left[i], right[i]);
		}
		x->at += n;
	}
}

void x1010Write(struct X1010* x, unsigned at, uint8_t data) {
	unsigned const v = (at %= X1010_RAM) / REGISTERS;
	if (v < X1010_VOICES && at % REGISTERS == STATUS && data & ~x->ram[at] & ON) {
		x->place[v] = x->fade[v] = 0;
	}
	x->ram[at] = data;
}

void x1010WriteWord(struct X1010* x, unsigned word, uint16_t data, uint16_t mask) {
	if (mask & 0xFF00) {
		x->high[word % X1010_RAM] = (uint8_t) (data >> 8);
	}
	if (mask & 0xFF) {
		x1010Write(x, word, (uint8_t) data);
	}
}

void x1010Loaded(struct X1010* x) {
	x->at = x->at < 0 || x->at > INT32_MAX ? 0 : x->at;
}
