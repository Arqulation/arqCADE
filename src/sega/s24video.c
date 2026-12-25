/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic24.cpp and sega/segas24.cpp (BSD-3-Clause). */

#include "s24video.h"

#include "../board.h"
#include "../simd.h"

#include <string.h>

enum { NOWHERE = 0x7000, HIGH = 0x8000, LAYERS = 4, PRIORITIES = 12, SPRITES = 0x2000, BLACK = 0xFFFF };

static uint8_t taken[S24_HEIGHT][S24_WIDTH];  // which of the priorities a dot has been drawn with, all of them for a sprite's

// --- Layers ---

// A map's row of 512 dots: bits 0-11 the color, 15 the tile's priority
static void mapRow(const struct S24Video* v, unsigned map, unsigned y, uint16_t* o) {
	const uint16_t* const row = v->tile + (map << 12) + ((y & 0x1FF) >> 3 << 6);
	for (unsigned n = 0; n < 64; n++) {
		uint16_t const word = row[n], look = (uint16_t) ((word & HIGH) | (word >> 7 & 0xFF) << 4);
		const uint16_t* const four = v->dots + ((word & 0xFFF) << 4 | (y & 7) << 1);
		dotsStore(o + 8 * n, dotsOf((uint32_t) four[0] << 16 | four[1], true) | look);
	}
}

static void place(const uint16_t* row, unsigned from, unsigned to, unsigned right, uint16_t* o) {
	while (from < to) {
		unsigned const at = (from + right) & 0x1FF, left = 0x200 - at, count = to - from < left ? to - from : left;
		memcpy(o + from, row + at, count * sizeof(*o));
		from += count;
	}
}

// A layer's dots of a line, NOWHERE for those it hasn't. Returns whether its register splits it between two maps, with an edge
// that scrolls, instead of by its window.
static bool layerLine(const struct S24Video* v, unsigned which, unsigned y, uint16_t* o) {
	uint16_t row[2][0x200];
	uint16_t const down = v->tile[0x5004 + which], mode = v->tile[0x5004 + (which & 2)] >> 13 & 3;
	uint16_t const across = v->tile[0x5000 + which] & 0x8000 ? v->tile[0x4000 + 0x200 * which + y] : v->tile[0x5000 + which];
	unsigned const right = (0u - across) & 0x1FF;
	if ((down & 0x8000) || (mode && (which & 1))) {
		for (unsigned x = 0; x < S24_WIDTH; x++) {
			o[x] = NOWHERE;
		}
	} else if (mode == 1) {  // one above the other
		unsigned const edge = (0u - down) & 0x3FF;
		mapRow(v, which ^ !(edge & 0x200) ^ (y >= (edge & 0x1FF)), y + down, row[0]);
		place(row[0], 0, S24_WIDTH, right, o);
	} else if (mode) {       // side by side
		unsigned const edge = across & 0x1FF, first = which ^ !(across & 0x200), middle = edge < S24_WIDTH ? edge : S24_WIDTH;
		mapRow(v, first, y + down, row[0]);
		mapRow(v, first ^ 1, y + down, row[1]);
		place(row[0], 0, middle, right, o);
		place(row[1], middle, S24_WIDTH, right, o);
	} else {
		const uint16_t* const window = v->tile + (which & 2 ? 0x6800 : 0x6000) + 4 * y;
		mapRow(v, which, y + down, row[0]);
		place(row[0], 0, S24_WIDTH, right, o);
		for (unsigned n = 0; n < S24_WIDTH / 8; n++) {
			if ((window[n >> 4] >> (15 - (n & 15)) & 1) != (which & 1)) {
				for (unsigned x = 8 * n; x < 8 * n + 8; x++) {
					o[x] = NOWHERE;
				}
			}
		}
	}
	return mode != 0;
}

// What is drawn from the back to the front: 0-7 the layers' tiles, those with priority having an odd number, and 8-11 the
// sprites of each priority. Among those with the same number in the mixer the layers' are behind, and the later in front.
static void order(const struct S24Video* v, uint8_t* o) {
	for (unsigned n = 0; n < PRIORITIES; n++) {
		unsigned const mine = (v->mixer[n] & 7u) << 4 | (n < 8 ? 7 - n : 19 - n);
		unsigned at = 0;
		for (unsigned k = 0; k < PRIORITIES; k++) {
			at += ((v->mixer[k] & 7u) << 4 | (k < 8 ? 7 - k : 19 - k)) < mine;
		}
		o[at] = (uint8_t) n;
	}
}

// --- Sprites ---

struct Clip {
	int left, right, top, bottom;  // the dots they may be in, the edges included
	int hole, holeEnd;             // and the lines between these are left out
};

static struct Clip clipOf(const uint16_t* c, int from, int to) {
	struct Clip r = { 0, S24_WIDTH - 1, from, to - 1, S24_HEIGHT, 0 };
	if (c) {
		int const left = (c[3] & 511) - 8, right = (c[5] & 511) - 8, top = c[2] & 511, bottom = c[4] & 511;
		r.left = left > 0 ? left : 0, r.right = right < r.right ? right : r.right;
		if (c[1] & 0x2000) {  // outside of it
			r.hole = top - 1, r.holeEnd = bottom + 1;
		} else {
			r.top = top > r.top ? top : r.top, r.bottom = bottom < r.bottom ? bottom : r.bottom;
		}
	}
	return r;
}

static int signed12(uint16_t w) {
	return (w & 0x7FF) - (w & 0x800);
}

static void drawSprite(const struct S24Video* v, const uint16_t* s, const struct Clip* c, const uint8_t* before, uint16_t* out) {
	unsigned const growY = (s[1] & 0xFF ? s[1] & 0xFF : 0x3F) + 1u, both = s[0] & 0x2000 ? s[1] >> 8 : s[1] & 0xFF, growX = (both ? both : 0x3F) + 1u;
	unsigned const wide = 1u << (s[5] >> 12 & 7), high = 1u << (s[4] >> 12 & 7);
	bool const flipX = s[5] & 0x8000, flipY = s[4] & 0x8000;
	int const left = signed12(s[5]) - 8;
	uint32_t const data = (s[2] & 0x7FFFu) << 4;
	const uint16_t* const looks = v->sprite + ((s[3] & 0x3FFF) << 3);
	uint16_t color[16];
	uint8_t hidden[16];
	for (unsigned n = 0; n < 16; n++) {
		uint8_t const look = (uint8_t) (n & 1 ? looks[n >> 1] : looks[n >> 1] >> 8);
		hidden[n] = before[look >> 6];
		color[n] = look > 1 ? 0x1000 | look : look;
	}
	int y = signed12(s[4]);
	unsigned rest = 0x20;
	for (unsigned row = 0; row < 8 * high && y <= c->bottom; row++) {
		for (rest += growY; rest >= 0x40; rest -= 0x40, y++) {
			if (y < c->top || y > c->bottom || (y > c->hole && y < c->holeEnd)) {
				continue;
			}
			unsigned const line = flipY ? 8 * high - 1 - row : row;
			uint32_t const at = data + (line >> 3) * wide * 16 + (line & 7) * 2;
			uint16_t* const o = out + (size_t) y * S24_WIDTH;
			int x = left;
			unsigned restX = 0x20;
			for (unsigned column = 0; column < 8 * wide && x <= c->right; column++) {
				restX += growX;
				unsigned const dot = flipX ? 8 * wide - 1 - column : column;
				// (A list may ask for dots past the end of its RAM.)
				unsigned const n = v->sprite[(at + (dot >> 3) * 16 + (dot >> 2 & 1)) & 0x1FFFF] >> (12 - 4 * (dot & 3)) & 15;
				for (; restX >= 0x40; restX -= 0x40, x++) {
					if (x >= c->left && x <= c->right && color[n] && !(taken[y][x] & hidden[n])) {
						o[x] = color[n] == 1 ? o[x] | S24_COLORS : color[n];
						taken[y][x] = 0xFF;
					}
				}
			}
		}
	}
}

// Each entry of the list has the number of the next, and may be a sprite or a clip for those after it. The last is in front.
static void sprites(const struct S24Video* v, const uint8_t* before, int from, int to, uint16_t* out) {
	struct {
		uint16_t at, clip;
	} seen[SPRITES];
	unsigned count = 0, next = 0, clip = SPRITES;
	for (unsigned n = 0; n < SPRITES; n++) {
		uint16_t const word = v->sprite[next << 3];
		unsigned const at = next;
		if ((!next && !word) || word >> 14 == 3) {
			break;
		}
		next = word & 0x1FFF;
		if (word >> 14 == 1) {
			clip = at;
		} else if (word >> 14 == 0) {
			seen[count].at = (uint16_t) at, seen[count++].clip = (uint16_t) clip;
			if (!next) {
				break;
			}
		}
	}
	while (count--) {
		struct Clip const c = clipOf(seen[count].clip < SPRITES ? v->sprite + (seen[count].clip << 3) : NULL, from, to);
		drawSprite(v, v->sprite + (seen[count].at << 3), &c, before, out);
	}
}

// ---

void s24Lines(const struct S24Video* v, unsigned from, unsigned to, uint16_t* out) {
	if (v->mixer[13] & 1) {
		memset(out + (size_t) from * S24_WIDTH, 0xFF, (size_t) (to - from) * S24_WIDTH * sizeof(*out));
		return;
	}
	uint8_t turn[PRIORITIES], before[4] = { 0 };
	order(v, turn);
	unsigned level = 0;
	for (unsigned n = 0; n < PRIORITIES; n++) {
		if (turn[n] >= 8) {
			before[11 - turn[n]] = (uint8_t) (0xFF << (level++ + 1));
		}
	}
	for (unsigned y = from; y < to; y++) {
		uint16_t dots[LAYERS][S24_WIDTH];
		uint16_t* const o = out + (size_t) y * S24_WIDTH;
		bool split[LAYERS];
		for (unsigned n = 0; n < LAYERS; n++) {
			split[n] = layerLine(v, n, y, dots[n]);
		}
		memset(o, 0, S24_WIDTH * sizeof(*o));
		memset(taken[y], 0, S24_WIDTH);
		// Where nothing else is, the hindmost layer has its tiles' first color
		for (unsigned n = PRIORITIES; n--;) {
			if (turn[n] < 8 && !(turn[n] & 1)) {
				const uint16_t* const d = dots[turn[n] >> 1];
				uint16_t const but = split[turn[n] >> 1] ? HIGH : 0;
				for (unsigned x = 0; x < S24_WIDTH; x += 8) {
					Dots const dot = dotsLoad(d + x), there = (Dots) (dot != NOWHERE) & (Dots) ((dot & but) == 0);
					dotsStore(o + x, dotsPick(there, dot & 0xFFF, dotsLoad(o + x)));
				}
			}
		}
		level = 0;
		for (unsigned n = 0; n < PRIORITIES; n++) {
			if (turn[n] >= 8) {
				level++;
				continue;
			}
			const uint16_t* const d = dots[turn[n] >> 1];
			uint16_t const high = turn[n] & 1 ? HIGH : 0;
			uint8_t const mark = (uint8_t) (1 << level);
			for (unsigned x = 0; x < S24_WIDTH; x += 8) {
				Dots const dot = dotsLoad(d + x), there = (Dots) ((dot & 15) != 0) & (Dots) ((dot & HIGH) == high);
				dotsStore(o + x, dotsPick(there, dot & 0xFFF, dotsLoad(o + x)));
				dotsMark(&taken[y][x], there & mark);
			}
		}
	}
	sprites(v, before, (int) from, (int) to, out);
}

void s24Show(const struct S24Video* v, const uint16_t* picture) {
	static uint32_t rgb[2 * S24_COLORS];
	static uint8_t dim[256], lit[256];
	if (!lit[255]) {
		for (int i = 0; i < 256; i++) {
			dim[i] = (uint8_t) (0.6 * i), lit[i] = (uint8_t) (255 - 0.6 * (255 - i));
		}
	}
	for (unsigned i = 0; i < S24_COLORS; i++) {
		uint16_t const w = v->color[i];
		unsigned r = (w & 0x00Fu) << 4 | (w >> 9 & 8), g = (w & 0x0F0u) | (w >> 10 & 8), b = (w & 0xF00u) >> 4 | (w >> 11 & 8);
		r |= r >> 5, g |= g >> 5, b |= b >> 5;
		const uint8_t* const shade = w & 0x8000 ? lit : dim;
		rgb[i] = r << 16 | g << 8 | b;
		rgb[S24_COLORS + i] = (uint32_t) shade[r] << 16 | (uint32_t) shade[g] << 8 | shade[b];
	}
	for (unsigned i = 0; i < S24_WIDTH * S24_HEIGHT; i++) {
		arcPicture[i] = picture[i] == BLACK ? 0 : rgb[picture[i] & (2 * S24_COLORS - 1)];
	}
}
