/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053250.cpp (BSD-3-Clause). */

#include "k053250.h"

#include <string.h>

enum { SCROLL_X = 0, SCROLL_Y = 2, CONTROL = 4, ROM_HIGH = 6, ROM_LOW = 7 };
enum { ACROSS = 0x01, TAKE = 0x02, ENDLESS = 0x04, TURN_X = 0x08, TURN_Y = 0x10 };
enum { LINE_WORDS = 4, NOTHING = 0xFFFF, FIXED = 16, HALF = 1 << (FIXED - 1), FULL_SIZE = 6 };

bool k053250Load(struct K053250Wiring* w, const char* tag) {
	const struct ArcMemory* const rom = arcMemory(tag);
	w->rom = rom ? rom->data : NULL, w->size = rom ? (uint32_t) rom->size : 0;
	return w->size;
}

void k053250Power(struct K053250* k) {
	memset(k, 0, sizeof(*k));
}

void k053250Write(struct K053250* k, unsigned n, uint8_t data) {
	if (n == CONTROL && (k->registers[n] & TAKE) && !(data & TAKE) && !k->taken) {
		memcpy(k->lines[k->next], k->ram, sizeof(k->lines[0]));
		k->next ^= 1, k->taken = 1;
	}
	k->registers[n] = data;
}

uint8_t k053250Rom(const struct K053250* k, const struct K053250Wiring* w, unsigned n) {
	return w->rom[(0x80000u * k->registers[ROM_HIGH] + 0x800u * k->registers[ROM_LOW] + n / 2) % w->size];
}

// A strip, along the picture's lines or down its columns
struct Strip {
	const struct K053250Wiring* wiring;
	uint32_t from;                 // its first dot in the ROM
	unsigned color, zoom;          // 64 of a zoom leaves it as it is; more makes it shorter
	int scroll, first, last;       // the places at which it can be seen,
	int low, high;                 // and those that are drawn now
	unsigned dots;                 // how many it has, less one
	bool endless, turned;
	uint8_t mark;
	const struct KonamiPicture* picture;
	int origin, step;              // the place 0 among the picture's dots, and what is between two
};

static void stripDraw(const struct Strip* s) {
	int32_t const step = (int32_t) (s->zoom << (FIXED - FULL_SIZE)), next = s->turned ? -step : step;
	int start = s->first, count = s->last - s->first + 1;
	int64_t at = (int64_t) (s->scroll + (s->turned ? s->last : s->first)) * step + HALF - (s->turned ? 1 : 0);
	if (!s->endless) {
		int const length = s->zoom ? (int) (((s->dots + 1) << FULL_SIZE) / s->zoom) : (int) s->dots + 1;
		int const begin = -s->scroll, end = begin + length - 1 < s->last ? begin + length - 1 : s->last;
		start = begin > s->first ? begin : s->first, count = end - start + 1;
		if (count <= 0) {
			return;
		}
		at = (int64_t) (start - begin) * step + HALF;
		if (s->turned) {
			at += (int64_t) (count - 1) * step - 1, start = s->last + s->first - start - (count - 1);
		}
	}
	int const skipped = s->low > start ? s->low - start : 0;
	at += (int64_t) skipped * next, start += skipped, count -= skipped;
	count = count < s->high - start + 1 ? count : s->high - start + 1;
	unsigned const wrap = s->endless ? s->dots : ~0u;
	uint32_t const all = 2 * s->wiring->size;
	for (int i = 0; i < count; i++, at += next) {
		uint32_t const dot = (s->from + ((uint32_t) (at >> FIXED) & wrap)) % all;
		unsigned const byte = s->wiring->rom[dot >> 1], pen = dot & 1 ? byte & 15 : byte >> 4;
		if (pen) {
			int const place = s->origin + (start + i) * s->step;
			s->picture->dots[place] = (uint16_t) (s->color + pen), s->picture->marks[place] |= s->mark;
		}
	}
}

void k053250Draw(const struct K053250* k, const struct K053250Wiring* w, struct KonamiPicture* p, unsigned color, uint8_t mark) {
	const uint8_t* const r = k->registers;
	const uint16_t* const lines = k->lines[k->next];
	unsigned const control = r[CONTROL], size = control >> 5;
	int const scrollX = (int16_t) (r[SCROLL_X] << 8 | r[SCROLL_X + 1]) - w->right, scrollY = (int16_t) (r[SCROLL_Y] << 8 | r[SCROLL_Y + 1]) - w->down;
	bool const across = control & ACROSS, turnX = control & TURN_X, turnY = control & TURN_Y;
	int const lastX = p->left + p->width - 1, lastY = p->top + p->height - 1;
	struct Strip s = { .wiring = w, .picture = p, .mark = mark, .endless = control & ENDLESS, .turned = across ? turnX : turnY,
		.dots = size == 0 || size == 4 ? 0xFF : size == 1 ? 0x1FF : 0x3FF, .step = across ? 1 : p->width };
	s.first = across ? p->left : p->top, s.last = across ? lastX : lastY;
	s.low = across ? s.first : p->top + p->from, s.high = across ? s.last : p->top + p->to - 1;
	int scroll = across ? (turnX ? -scrollX : scrollX) : turnY ? 0x100 - scrollY - 2 : scrollY;
	int line = across ? scrollY : scrollX - (turnY ? 5 : 0), step = 1;
	if (across ? turnY : turnX) {
		step = -1, line += across ? lastY : lastX;
	}
	// A strip down the picture comes again after 256 or 512 dots.
	int const around = across || s.endless ? 0 : size == 0 ? 0x100 : 0x200;
	int const from = across ? p->top + p->from : p->left, to = across ? p->top + p->to : p->left + p->width;
	for (int place = from; place < to; place++) {
		const uint16_t* const l = &lines[((unsigned) (line + place * step) * LINE_WORDS) & (K053250_LINES - 1)];
		if (l[0] == NOTHING || (!(l[0] & 0xFF) && !l[1])) {
			continue;
		}
		s.from = (uint32_t) l[1] << 8, s.color = color * 16 + (l[0] & 0x1Fu) * 16, s.zoom = l[2];
		int own = (int16_t) l[3];
		own -= size == 4 && own >= 0x500 ? 0x800 : 0;  // (seen on xexex)
		s.scroll = own + scroll;
		s.scroll = around ? s.scroll & (around - 1) : s.scroll;
		s.origin = across ? (place - p->top) * p->width - p->left : place - p->left - p->top * p->width;
		stripDraw(&s);
		if (around) {
			s.scroll -= around;
			stripDraw(&s);
		}
	}
}
