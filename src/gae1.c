/* Copyright (c) Manuel Abadia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/gaelco.cpp (BSD-3-Clause). */

#include "gae1.h"

#include <string.h>

enum { HOW, END, LENGTH };            // of a piece's registers, from its second on
enum { ONE_SIDED = 8, TWO_SIDED = 12 };

void gae1Power(struct Gae1* g) {
	memset(g, 0, sizeof(*g));
}

static int romRead(const struct Gae1Rom* rom, uint32_t at) {
	uint32_t size = rom->size - 1;    // (as many lines of the address count as the ROM needs)
	size |= size >> 1, size |= size >> 2, size |= size >> 4, size |= size >> 8, size |= size >> 16;
	at &= size;
	return at < rom->size ? rom->data[at] : 0;
}

static void voiceNext(struct Gae1* g, const struct Gae1Rom* rom, unsigned n, int32_t* left, int32_t* right) {
	struct Gae1Voice* const v = &g->voice[n];
	uint16_t* const piece = &g->regs[n * 8 + (v->loops ? v->piece * 4u : 0) + 1];
	uint32_t const from = rom->bank[piece[HOW] & 3] + ((uint32_t) piece[END] << 8) - 1;
	unsigned const kind = piece[HOW] >> 4 & 15;
	int const first = kind == ONE_SIDED || kind == TWO_SIDED ? romRead(rom, from + piece[LENGTH]) - 0x80 : 0;
	*left += first * (piece[HOW] >> 12) * 256 / 15;
	piece[LENGTH]--;
	if (kind == ONE_SIDED) {
		*right += first * (piece[HOW] >> 8 & 15) * 256 / 15;
	} else if (kind == TWO_SIDED && piece[LENGTH]) {
		*right += (romRead(rom, from + piece[LENGTH]) - 0x80) * (piece[HOW] >> 8 & 15) * 256 / 15;
		piece[LENGTH]--;
	}
	if (!piece[LENGTH]) {
		v->piece ^= v->loops;
		v->on = v->loops && g->regs[n * 8 + v->piece * 4u + 1 + LENGTH];
	}
}

static int32_t held(int32_t sum) {
	return sum < -32768 ? -32768 : sum > 32767 ? 32767 : sum;
}

void gae1To(struct Gae1* g, const struct Gae1Rom* rom, int64_t samples, struct ArcStream* s) {
	for (; g->at < samples; g->at++) {
		int32_t left = 0, right = 0;
		for (unsigned n = 0; n < GAE1_VOICES; n++) {
			if (g->voice[n].on) {
				voiceNext(g, rom, n, &left, &right);
			}
		}
		arcStreamAdd(s, held(left), held(right));
	}
}

void gae1Write(struct Gae1* g, unsigned n, uint16_t data, uint16_t mask) {
	if (n >= GAE1_REGS) {
		return;
	}
	g->regs[n] = (uint16_t) ((g->regs[n] & ~mask) | (data & mask));
	if ((n & 3) != 1 + LENGTH) {
		return;
	}
	struct Gae1Voice* const v = &g->voice[n >> 3];
	uint8_t const piece = n >> 2 & 1;
	if (g->regs[n - 1] && data & mask) {
		v->piece = v->on ? v->piece : piece;
		v->loops = v->on = 1;
	} else if (piece) {                // no second piece: it ends with the first
		v->loops = 0;
	} else {
		v->on = 0;
	}
}

void gae1Frame(struct Gae1* g, int64_t samples) {
	g->at -= samples;
}

void gae1Loaded(struct Gae1* g) {
	g->at = 0;
	for (unsigned n = 0; n < GAE1_VOICES; n++) {
		g->voice[n].on &= 1, g->voice[n].loops &= 1, g->voice[n].piece &= 1;
	}
}
