/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's kaneko/kaneko_rlespr.cpp (BSD-3-Clause). */

#include "rlespr.h"
#include "../simd.h"

#include <string.h>

enum {
	GROUPS_ON = 0x40,                                // of register 0
	TURN_DOWN = 1, TURN_ACROSS = 2, KEEP = 4, OFF = 8,  // of register 1. KEEP: the picture isn't cleared before the sprites are drawn into it
	SCROLL_DOWN = 2, SCROLL_ACROSS = 4, GROUP = 6,   // the registers
	JOIN_PLACE = 0x2000, JOIN_COLOR = 0x4000, JOIN_ROM = 0x8000,  // a sprite's: these are the one's before it, or go on from there
	FINE = 0x00800000,
	SIDE = 64,
};

struct Sprite {
	const uint8_t* dots;
	int32_t x, y;                                    // in 64ths of a dot
	int32_t wide, high;
	uint32_t from[2], to[2];                         // across and down: how far a step goes in the sprite, and on the screen, of 10000h
	bool turned[2];
	uint16_t color;
};

static inline uint32_t wordOf(const uint16_t* words, unsigned n, unsigned low) {
	return (uint32_t) words[2 * n + (low ^ 1)] << 16 | words[2 * n + low];
}

// Each run is a byte and what it says: with bit 7, as many bytes as they are; without, one that is repeated. Gives where the next sprite begins
static uint32_t unpack(const struct RleWiring* w, uint32_t at, int size, uint8_t* out) {
	uint32_t const mask = w->size - 1;
	for (int n = 0; n < size;) {
		uint8_t const code = w->rom[at++ & mask];
		int const end = n + (code & 0x7F) + 1;
		if (code & 0x80) {
			while (n < end) {
				out[n++] = w->rom[at++ & mask];
			}
		} else {
			memset(out + n, w->rom[at++ & mask], (size_t) (end - n));
			n = end;
		}
	}
	return at;
}

// Where the dots of a row or column that are in the picture come from and go to, one after the other
static int stretch(int32_t place, int32_t dots, uint32_t from, uint32_t to, bool turned, int end, uint8_t* source, int16_t* target) {
	uint32_t const size = (uint32_t) dots << 16;
	int32_t const last = (int32_t) end << 16;
	int64_t at = (int64_t) place * 1024;
	uint32_t in = 0;
	int n = 0;
	if (turned ? at >= last : at < 0) {
		int64_t const steps = turned ? (at - last) / to + 1 : (-at + to - 1) / to;
		in += (uint32_t) steps * from;
		at += turned ? -steps * to : steps * to;
	}
	while (in < size && (turned ? at >= 0 : at < last) && n < end) {
		uint32_t const part = (uint32_t) at & 0xFFFF, steps = turned ? part / to + 1 : (0x10000 - part + to - 1) / to;
		source[n] = (uint8_t) (in >> 16);
		target[n++] = (int16_t) (at >> 16);
		in += steps * from;
		at += turned ? -(int64_t) steps * to : (int64_t) steps * to;
	}
	return n;
}

static void drawStretched(uint16_t (*dots)[RLE_WIDTH], const struct Sprite* s) {
	uint8_t column[RLE_WIDTH], row[RLE_WIDTH];
	int16_t x[RLE_WIDTH], y[RLE_WIDTH];
	int const across = stretch(s->x, s->wide, s->from[0], s->to[0], s->turned[0], RLE_WIDTH, column, x);
	int const down = stretch(s->y, s->high, s->from[1], s->to[1], s->turned[1], RLE_HEIGHT, row, y);
	for (int j = 0; j < down; j++) {
		const uint8_t* const from = s->dots + row[j] * s->wide;
		uint16_t* const to = dots[y[j]];
		for (int i = 0; i < across; i++) {
			uint8_t const dot = from[column[i]];
			to[x[i]] = dot ? s->color + dot : to[x[i]];
		}
	}
}

static void drawPlain(uint16_t (*dots)[RLE_WIDTH], const struct Sprite* s) {
	int const x = s->x >> 6, y = s->y >> 6, across = s->turned[0] ? -1 : 1, down = s->turned[1] ? -1 : 1;
	int const first = s->turned[0] ? x - 1 : x, top = s->turned[1] ? y - 1 : y;
	for (int j = 0; j < s->high; j++) {
		int const line = top + j * down;
		if (line < 0 || line >= RLE_HEIGHT) {
			continue;
		}
		const uint8_t* const from = s->dots + j * s->wide;
		uint16_t* const to = dots[line];
		for (int i = 0; i < s->wide; i++) {
			int const at = first + i * across, left = s->turned[0] ? at - 7 : at;
			if (!(i & 7) && left >= 0 && left + 8 <= RLE_WIDTH) {
				Dots const eight = dotsTurned(from + i, s->turned[0]);
				dotsStore(to + left, dotsPick((Dots) (eight != 0), eight + s->color, dotsLoad(to + left)));
				i += 7;
				continue;
			}
			if (from[i] && at >= 0 && at < RLE_WIDTH) {
				to[at] = s->color + from[i];
			}
		}
	}
}

void rleDraw(struct RleSprites* s, const struct RleWiring* w, const uint16_t* list, unsigned sprites, const uint16_t* registers) {
	static uint8_t dots[SIDE * SIDE + 0x80];
	unsigned const low = w->low;
	uint32_t const mode = wordOf(registers, 1, low);
	s->shown = (s->shown & 1) ^ 1;
	if (!(mode & KEEP)) {
		memset(s->dots[s->shown], 0, sizeof(s->dots[0]));
	}
	if (mode & OFF) {
		return;
	}
	bool const groups = wordOf(registers, 0, low) & GROUPS_ON;
	// (15 bits with a sign, in 64ths of a dot)
	int16_t const scrollX = (int16_t) ((int16_t) (uint16_t) (wordOf(registers, SCROLL_ACROSS, low) << 1) / 2 + w->right * 64);
	int16_t const scrollY = (int16_t) ((int16_t) (uint16_t) (wordOf(registers, SCROLL_DOWN, low) << 1) / 2 + w->down * 64);
	struct Sprite sprite = { .dots = dots };
	int16_t x = 0, y = 0;
	uint16_t color = 0, front = 0;
	uint32_t next = 0;
	for (unsigned i = 0; i < sprites; i++, list += RLE_SPRITE_WORDS) {
		uint32_t const how = wordOf(list, 0, low), across = wordOf(list, 2, low), down = wordOf(list, 3, low);
		if (how & JOIN_PLACE) {
			x = (int16_t) (x + (int32_t) (across & 0xFFFF)), y = (int16_t) (y + (int32_t) (down & 0xFFFF));
		} else {
			unsigned const group = GROUP + 2 * (how >> 11 & 3);
			x = (int16_t) ((across & 0xFFFF) + (uint32_t) scrollX + (groups ? wordOf(registers, group, low) & 0xFFFF : 0));
			y = (int16_t) ((down & 0xFFFF) + (uint32_t) scrollY + (groups ? wordOf(registers, group + 1, low) & 0xFFFF : 0));
		}
		color = how & JOIN_COLOR ? color : (uint16_t) ((how & 0x3F) << 8);
		front = how & JOIN_ROM ? front : (uint16_t) ((how & 0xC0) << 8);
		sprite.turned[0] = how >> 9 & 1, sprite.turned[1] = how >> 8 & 1;
		sprite.wide = 16 * (int32_t) ((how >> 24 & 3) + 1), sprite.high = 16 * (int32_t) ((how >> 28 & 3) + 1);
		sprite.x = x, sprite.y = y;
		sprite.color = color | front;
		if (mode & TURN_ACROSS) {
			sprite.turned[0] = !sprite.turned[0], sprite.x = RLE_WIDTH * 64 - x;
		}
		if (mode & TURN_DOWN) {
			sprite.turned[1] = !sprite.turned[1], sprite.y = RLE_HEIGHT * 64 - y;
		}
		next = unpack(w, how & JOIN_ROM ? next : wordOf(list, 1, low) & 0x7FFFFFF, sprite.wide * sprite.high, dots);

		// Two numbers of 8 bits for each direction: how much is left out of the sprite, and off the screen. Or one of 16, for the screen.
		uint32_t const sizes[2] = { across >> 16, down >> 16 };
		for (unsigned n = 0; n < 2; n++) {
			sprite.from[n] = 0x10000 - (how & FINE ? 0 : sizes[n] & 0xFF00);
			sprite.to[n] = 0x10000 - (how & FINE ? sizes[n] : (sizes[n] & 0xFF) << 8);
		}
		if (sizes[0] | sizes[1]) {
			drawStretched(s->dots[s->shown], &sprite);
		} else {
			drawPlain(s->dots[s->shown], &sprite);
		}
	}
}
