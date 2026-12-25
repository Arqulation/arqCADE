/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarivad.cpp (BSD-3-Clause). */

#include "atarivad.h"

#include <string.h>

enum { ASKING = 0x03, OPTIONS = 0x0A, FIRST = 0x10, LAST = 0x1B, COLOR_HIGH = 0x1C, COLOR_LOW = 0x1D, DONE = 0x1E };  // registers
enum { STORES = 0x80, DARK = 0x400, BY_LINE = 0x2000 };  // the options that count here
enum { SCROLLS = 0x1FF, SEEN = 240, LINES = 262, LETTERS_ACROSS = 64, WORDS_AT = 48 };

void atariVadPower(struct AtariVad* v) {
	memset(v, 0, sizeof(*v));
	v->asking = ATARI_NEVER;
}

void atariVadLoaded(struct AtariVad* v) {
	v->asking = v->asking < 0 ? ATARI_NEVER : v->asking;
	v->row = v->row < 0 || v->row >= LINES ? 0 : v->row;
	for (unsigned i = 0; i < 2; i++) {
		v->x[i] &= SCROLLS, v->y[i] &= SCROLLS;
	}
	v->objectsX &= SCROLLS, v->objectsY &= SCROLLS;
}

uint16_t atariVadRead(const struct AtariVad* v, uint32_t at) {
	at = at >> 1 & (VAD_REGISTERS - 1);
	if (at) {
		return v->registers[at];
	}
	int const line = atariLine();
	return (uint16_t) ((line > 255 ? 255 : line) | (line >= SEEN ? 0x4000 : 0));
}

// A word that says itself which scroll it is
static void scroll(struct AtariVad* v, uint16_t word) {
	uint16_t const by = word >> 7 & SCROLLS;
	switch (word & 15) {
	case 9: v->objectsX = by; break;
	case 10: v->x[1] = by; break;
	case 11: v->x[0] = by; break;
	case 13: v->objectsY = by; break;
	case 14: v->y[1] = by; break;
	case 15: v->y[0] = by; break;
	default: break;
	}
}

static void store(struct AtariVad* v, unsigned at, uint16_t word) {
	uint16_t const before = v->registers[at];
	v->registers[at] = word;
	if (at == ASKING) {
		if (word != before || v->asking == ATARI_NEVER) {
			v->asking = atariNext(word & 0x1FF, 0);
			atariStop();
		}
	} else if (at == OPTIONS) {
		if ((word ^ before) & DARK) {         // (another half of the palette)
			atariDrawTo(atariLine() + 1);
		}
	} else if (at >= FIRST && at <= LAST) {
		scroll(v, word);
	} else if (at == DONE) {
		for (unsigned n = 0; n < ATARI_MAINS; n++) {
			atariAsk(n, 4, false);
		}
	}
}
void atariVadWrite(struct AtariVad* v, uint32_t at, uint16_t data, uint16_t mask) {
	at = at >> 1 & (VAD_REGISTERS - 1);
	uint16_t word = v->registers[at];
	atariPut(&word, data, mask);
	store(v, at, word);
}

void atariVadLine(struct AtariVad* v, const struct AtariVadWiring* w, int line) {
	if (!line) {
		for (unsigned i = 0; i < VAD_ENDS; i++) {
			if (w->ends[i]) {
				store(v, i, w->ends[i]);
			}
		}
	}
	if (line != v->row) {
		return;
	}
	bool const byLine = v->registers[OPTIONS] & BY_LINE;
	if (byLine && line < SEEN && w->letters) {
		const uint16_t* const words = w->letters + line / 8 * LETTERS_ACROSS + WORDS_AT + line % 8 * 2;
		if ((words[0] | words[1]) & 15) {
			atariDrawTo(line);
		}
		scroll(v, words[0]);
		scroll(v, words[1]);
	}
	v->row = (int16_t) (line + (byLine ? 1 : 8));
	v->row = v->row >= LINES ? 0 : v->row;
}

void atariVadAsked(struct AtariVad* v) {
	v->asking = ATARI_NEVER;
}

void atariVadFrame(struct AtariVad* v, int64_t frame) {
	v->asking -= v->asking == ATARI_NEVER ? 0 : frame;
}

int atariVadLeft(const struct AtariVad* v, const struct AtariVadWiring* w, unsigned map) {
	return map ? v->x[1] + w->second : v->x[0] + (v->x[1] & 7) + w->first;
}

void atariVadCell(const struct AtariVad* v, uint16_t* cell, uint16_t* color, bool isHigh, uint16_t data, uint16_t mask) {
	atariPut(cell, data, mask);
	if (v->registers[OPTIONS] & STORES) {
		atariPut(color, v->registers[isHigh ? COLOR_HIGH : COLOR_LOW], isHigh ? 0xFF00 : 0x00FF);
	}
}
