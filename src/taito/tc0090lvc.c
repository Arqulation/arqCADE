/* Copyright (c) Angelo Salese, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/tc009xlvc.cpp (LGPL-2.1-or-later). */

#include "tc0090lvc.h"

#include <string.h>

enum { BACK_0 = 0x8000, BACK_1 = 0x9000, TEXT = 0xA000, SPRITES = 0xB000, SCROLL = 0x3F4, SPRITE_BYTES = 125 * 8 };
enum { REG_LOOK = 4, LOOK_ON = 0x20, LOOK_TURNED = 0x10, LOOK_SPRITES_OVER = 0x08, LOOK_DOTS = 0x07 };
enum { FRONT = 1, TAKEN = 2 };  // a dot of the first background that some sprites are behind; one that a sprite has had

// A byte has two bits of four dots: the lower ones' in its lower half, the left dot first.
static uint32_t line(const uint8_t* p) {
	uint32_t dots = 0;
	for (unsigned x = 0; x < 8; x++) {
		const uint8_t* const at = p + (x >> 2) * 2;
		unsigned const bit = x & 3;
		dots |= (uint32_t) ((at[0] >> bit & 1u) | (at[0] >> (bit + 4) & 1u) << 1 | (at[1] >> bit & 1u) << 2 | (at[1] >> (bit + 4) & 1u) << 3) << (4 * x);
	}
	return dots;
}

void tc0090Rom(struct Tc0090Rom* rom, uint8_t* data, uint32_t size) {
	for (uint32_t at = 0; at + 4 <= size; at += 4) {
		uint32_t const dots = line(data + at);
		memcpy(data + at, &dots, sizeof(dots));
	}
	rom->tiles = (const uint32_t*) (const void*) data, rom->count = size / 32;
}

void tc0090Power(struct Tc0090* t) {
	memset(t, 0, sizeof(*t));
	memset(t->window, 0x80, sizeof(t->window));
}

void tc0090Windows(struct Tc0090* t, struct ArcZ80Bus* bus) {
	for (unsigned i = 0; i < 4; i++) {
		uint16_t const from = (uint16_t) (0xC000 + i * 0x1000), to = i == 3 ? 0xFDFF : from + 0xFFF;
		unsigned const page = t->window[i];
		if (page >= 0x10 && page < 0x20) {
			uint8_t* const at = t->video + (page & 15) * 0x1000;
			arcZ80Map(bus, from, to, at, page >= 0x14 ? at : NULL);
		} else if (page >= 0x40 && page < 0x60) {
			uint8_t* const at = t->dots + (page & 31) * 0x1000;
			arcZ80Map(bus, from, to, at, at);
		} else if (page == 0x80) {
			for (unsigned p = from; p < to; p += sizeof(t->color)) {
				arcZ80Map(bus, (uint16_t) p, (uint16_t) (p + sizeof(t->color) - 1), t->color, t->color);
			}
		} else {
			arcZ80Map(bus, from, to, NULL, NULL);
		}
	}
}

static const uint8_t* entry(const struct Tc0090* t, unsigned map, unsigned x, unsigned y) {
	return t->video + map + ((y >> 3) * 64 + (x >> 3)) * 2;
}

// One line of a background. A layer turned over isn't quite the mirror of itself: each has a place of its own.
static void back(const struct Tc0090* t, const struct Tc0090Rom* rom, unsigned more, unsigned n, unsigned y, bool turned, uint16_t* to, uint8_t* front) {
	const uint8_t* const scroll = t->video + SPRITES + SCROLL + n * 8;
	unsigned across = scroll[0] | (unsigned) scroll[1] << 8;
	if (turned) {
		across = ((across & 0xFFFC) | ((across - 3) & 3)) ^ 15;
	}
	unsigned const row = (turned ? 255 - scroll[2] - y : y - scroll[2]) & 255;
	unsigned from = (turned ? (n ? 340 : 330) - across : 0u - (n ? 38 : 28) - across) & 511;
	unsigned const step = turned ? 511 : 1;
	for (unsigned x = 0; x < TC0090_WIDTH;) {
		const uint8_t* const e = entry(t, n ? BACK_1 : BACK_0, from, row);
		unsigned const code = (e[0] | (e[1] & 3u) << 8 | (unsigned) t->regs[e[1] >> 2 & 3] << 10) | more;
		uint32_t const dots = rom->tiles[(size_t) (code % rom->count) * 8 + (row & 7)];
		uint16_t const color = (e[1] >> 4) << 4;
		unsigned const column = from >> 3;
		for (; x < TC0090_WIDTH && from >> 3 == column; x++, from = (from + step) & 511) {
			unsigned const dot = dots >> (4 * (from & 7)) & 15;
			if (n || dot) {
				to[x] = color | (uint16_t) dot;
				front[x] = !n && !(t->regs[REG_LOOK] & LOOK_SPRITES_OVER) ? FRONT : front[x];
			}
		}
	}
}

static void text(const struct Tc0090* t, unsigned y, bool turned, uint16_t* to) {
	unsigned const row = turned ? 255 - y : y;
	unsigned from = turned ? 327 : 8;
	unsigned const step = turned ? 511 : 1;
	for (unsigned x = 0; x < TC0090_WIDTH;) {
		const uint8_t* const e = entry(t, TEXT, from, row);
		uint32_t const dots = line(t->video + (e[0] | (e[1] & 7u) << 8) * 32 + (row & 7) * 4);
		uint16_t const color = (e[1] >> 4) << 4;
		unsigned const column = from >> 3;
		for (; x < TC0090_WIDTH && from >> 3 == column; x++, from = (from + step) & 511) {
			unsigned const dot = dots >> (4 * (from & 7)) & 15;
			if (dot) {
				to[x] = color | (uint16_t) dot;
			}
		}
	}
}

// The first in the list are in front.
static void sprites(const struct Tc0090* t, const struct Tc0090Rom* rom, unsigned more, bool turned, uint16_t picture[TC0090_HEIGHT][TC0090_WIDTH],
	uint8_t front[TC0090_HEIGHT][TC0090_WIDTH]) {
	for (unsigned at = 0; at < SPRITE_BYTES; at += 8) {
		const uint8_t* const s = t->sprites + at;
		unsigned const code = (s[0] | (unsigned) s[1] << 8) << 2 | more;
		uint16_t const color = (s[2] & 15) << 4;
		bool const behind = s[2] & 8;
		int x = s[4] | (s[5] & 1) << 8, y = s[6];
		x -= x >= TC0090_WIDTH - 1 ? 512 : 0;
		y -= y >= TC0090_TOP + TC0090_HEIGHT - 1 ? 256 : 0;
		unsigned flip = s[3] & 3;
		if (turned) {
			x = 304 - x, y = 240 - y, flip ^= 3;
		}
		for (int j = 0; j < 16; j++) {
			int const row = y + j - TC0090_TOP;
			if (row < 0 || row >= TC0090_HEIGHT) {
				continue;
			}
			unsigned const v = flip & 2 ? 15 - (unsigned) j : (unsigned) j;
			for (int i = 0; i < 16; i++) {
				unsigned const u = flip & 1 ? 15 - (unsigned) i : (unsigned) i;
				if (x + i < 0 || x + i >= TC0090_WIDTH) {
					continue;
				}
				unsigned const piece = (code + (v >> 3) * 2 + (u >> 3)) % rom->count;
				unsigned const dot = rom->tiles[(size_t) piece * 8 + (v & 7)] >> (4 * (u & 7)) & 15;
				uint8_t* const f = &front[row][x + i];
				if (dot && !(*f & TAKEN)) {
					if (!behind || !(*f & FRONT)) {
						picture[row][x + i] = color | (uint16_t) dot;
					}
					*f |= TAKEN;  // (also where it isn't seen)
				}
			}
		}
	}
}

void tc0090Draw(const struct Tc0090* t, const struct Tc0090Rom* rom, unsigned more, uint16_t picture[TC0090_HEIGHT][TC0090_WIDTH]) {
	static uint8_t front[TC0090_HEIGHT][TC0090_WIDTH];
	uint8_t const look = t->regs[REG_LOOK];
	bool const turned = look & LOOK_TURNED;
	bool const dots = (look & LOOK_DOTS) == LOOK_DOTS;
	if (!(look & LOOK_ON) || dots) {
		for (unsigned y = 0; y < TC0090_HEIGHT; y++) {
			unsigned const row = turned ? 256 - (y + TC0090_TOP) : y + TC0090_TOP;
			for (unsigned x = 0; x < TC0090_WIDTH; x++) {
				picture[y][x] = look & LOOK_ON ? t->dots[(row & 255) * 512 + ((turned ? TC0090_WIDTH - x : x) & 511)] : TC0090_BLACK;
			}
		}
		return;
	}
	memset(front, 0, sizeof(front));
	for (unsigned y = 0; y < TC0090_HEIGHT; y++) {
		back(t, rom, more, 1, y + TC0090_TOP, turned, picture[y], front[y]);
		back(t, rom, more, 0, y + TC0090_TOP, turned, picture[y], front[y]);
	}
	sprites(t, rom, more, turned, picture, front);
	for (unsigned y = 0; y < TC0090_HEIGHT; y++) {
		text(t, y + TC0090_TOP, turned, picture[y]);
	}
}

void tc0090Blank(struct Tc0090* t) {
	memcpy(t->sprites, t->video + SPRITES, sizeof(t->sprites));
}
