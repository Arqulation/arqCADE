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

// Eight dots' marks, a byte for each
static inline void dotsNarrow(uint8_t to[8], Dots marks) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	Bytes const b = __builtin_convertvector(marks, Bytes);
	memcpy(to, &b, sizeof(b));
}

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

static bool isOff(const struct S24Video* v, unsigned which) {
	return v->tile[0x5004 + which] & 0x8000 || (v->tile[0x5004 + (which & 2)] >> 13 & 3 && which & 1);
}

// A layer's dots of a line, NOWHERE for those it hasn't. Returns whether its register splits it between two maps, with an edge
// that scrolls, instead of by its window.
static bool layerLine(const struct S24Video* v, unsigned which, unsigned y, uint16_t* o) {
	uint16_t row[2][0x200];
	uint16_t const down = v->tile[0x5004 + which], mode = v->tile[0x5004 + (which & 2)] >> 13 & 3;
	uint16_t const across = v->tile[0x5000 + which] & 0x8000 ? v->tile[0x4000 + 0x200 * which + y] : v->tile[0x5000 + which];
	unsigned const right = (0u - across) & 0x1FF;
	if (mode == 1) {  // one above the other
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

// Sixteen bytes picked from sixteen
typedef uint8_t Sixteen __attribute__((vector_size(16)));
static inline Sixteen pickOf(Sixteen from, Sixteen which) {
#ifdef __clang__
	Sixteen to;
	for (unsigned i = 0; i < 16; i++) {
		to[i] = from[which[i] & 15];
	}
	return to;
#else
	return __builtin_shuffle(from, which);
#endif
}

// Eight dots of a sprite in its own size: looks and hidden are those of its sixteen colors
static inline void eightDots(Dots dots, Sixteen looks, Sixteen hidden, uint16_t* o, uint8_t* mine) {
	uint64_t two[2] = { 0, 0 };
	dotsNarrow((uint8_t*) two, dots);
	Sixteen which;
	memcpy(&which, two, sizeof(which));
	Sixteen const look = pickOf(looks, which), hide = pickOf(hidden, which);
	Dots const its = dotsWide((const uint8_t*) &look), but = dotsWide((const uint8_t*) &hide), there = dotsWide(mine), below = dotsLoad(o);
	Dots const seen = (Dots) (its != 0) & (Dots) ((there & but) == 0);
	dotsStore(o, dotsPick(seen, dotsPick((Dots) (its == 1), below | S24_COLORS, its | 0x1000), below));
	dotsNarrow(mine, there | (seen & 0xFF));
}

static void drawSprite(const struct S24Video* v, const uint16_t* s, const struct Clip* c, const uint8_t* before, uint16_t* out) {
	unsigned const growY = (s[1] & 0xFF ? s[1] & 0xFF : 0x3F) + 1u, both = s[0] & 0x2000 ? s[1] >> 8 : s[1] & 0xFF, growX = (both ? both : 0x3F) + 1u;
	unsigned const wide = 1u << (s[5] >> 12 & 7), high = 1u << (s[4] >> 12 & 7);
	bool const flipX = s[5] & 0x8000, flipY = s[4] & 0x8000;
	int const left = signed12(s[5]) - 8;
	int y = signed12(s[4]);
	if (y > c->bottom || y + (int) ((0x20 + 8 * high * growY) >> 6) <= c->top) {
		return;
	}
	uint32_t const data = (s[2] & 0x7FFFu) << 4;
	const uint16_t* const looks = v->sprite + ((s[3] & 0x3FFF) << 3);
	uint16_t color[16];
	uint8_t hidden[16];
	Sixteen allLooks, allHidden;
	bool const own = growX == 0x40;
	for (unsigned n = 0; n < 16; n++) {
		uint8_t const look = (uint8_t) (n & 1 ? looks[n >> 1] : looks[n >> 1] >> 8);
		hidden[n] = before[look >> 6];
		allLooks[n] = look, allHidden[n] = hidden[n];
		color[n] = look > 1 ? 0x1000 | look : look;
	}
	// Where each of its columns is, which is the same on all lines, and those that are seen at all
	int16_t begin[8 * 128 + 1];
	unsigned const columns = 8 * wide;
	unsigned first = 0, end = 0, restX = 0x20;
	int x = left;
	for (unsigned column = 0; column < columns && x <= c->right; column++) {
		begin[column] = (int16_t) x;
		restX += growX, x += (int) (restX >> 6), restX &= 0x3F;
		first += x <= c->left && first == column;
		end = column + 1;
	}
	begin[end] = (int16_t) (x <= c->right ? x : c->right + 1);
	if (first >= end) {
		return;
	}
	begin[first] = begin[first] < c->left ? (int16_t) c->left : begin[first];
	unsigned rest = 0x20;
	for (unsigned row = 0; row < 8 * high && y <= c->bottom; row++) {
		unsigned const line = flipY ? 8 * high - 1 - row : row;
		uint32_t const at = data + (line >> 3) * wide * 16 + (line & 7) * 2;
		for (rest += growY; rest >= 0x40; rest -= 0x40, y++) {
			if (y < c->top || y > c->bottom || (y > c->hole && y < c->holeEnd)) {
				continue;
			}
			uint16_t* const o = out + (size_t) y * S24_WIDTH;
			uint8_t* const mine = taken[y];
			for (unsigned column = first; column < end;) {
				unsigned const next = (column | 7) + 1 < end ? (column | 7) + 1 : end, piece = at + ((flipX ? columns - 1 - column : column) >> 3) * 16;
				// (A list may ask for dots past the end of its RAM.)
				uint32_t const eight = (uint32_t) v->sprite[piece & 0x1FFFF] << 16 | v->sprite[(piece + 1) & 0x1FFFF];
				if (eight == (eight >> 28) * 0x11111111u && !color[eight >> 28]) {
					column = next;
					continue;
				}
				if (own && next - column == 8) {
					eightDots(dotsOf(eight, !flipX), allLooks, allHidden, o + begin[column], mine + begin[column]);
					column = next;
					continue;
				}
				for (; column < next; column++) {
					unsigned const n = eight >> 4 * (flipX ? column & 7 : 7 - (column & 7)) & 15;
					if (!color[n]) {
						continue;
					}
					for (int k = begin[column]; k < begin[column + 1]; k++) {
						if (!(mine[k] & hidden[n])) {
							o[k] = color[n] == 1 ? o[k] | S24_COLORS : color[n];
							mine[k] = 0xFF;
						}
					}
				}
			}
		}
	}
}

// Each entry of the list has the number of the next, and may be a sprite or a clip for those after it. The last is in front.
static struct {
	uint16_t at, clip;
} seen[SPRITES];
static unsigned count;

void s24List(const struct S24Video* v) {
	unsigned next = 0, clip = SPRITES;
	count = 0;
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
}

static void sprites(const struct S24Video* v, const uint8_t* before, int from, int to, uint16_t* out) {
	for (unsigned n = count; n--;) {
		struct Clip const c = clipOf(seen[n].clip < SPRITES ? v->sprite + (seen[n].clip << 3) : NULL, from, to);
		drawSprite(v, v->sprite + (seen[n].at << 3), &c, before, out);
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
		struct {
			const uint16_t* dots;
			uint16_t but, high, mark;
		} under[LAYERS], over[2 * LAYERS];       // the layers' first colors, and their tiles, from the back to the front
		unsigned unders = 0, overs = 0;
		bool split[LAYERS], has[LAYERS][2];      // (has: tiles without the priority and with it, that aren't clear all over)
		for (unsigned n = 0; n < LAYERS; n++) {
			has[n][0] = has[n][1] = false;
			if (isOff(v, n)) {
				continue;
			}
			split[n] = layerLine(v, n, y, dots[n]);
			Dots low = { 0 }, high = { 0 };
			for (unsigned x = 0; x < S24_WIDTH; x += 8) {
				Dots const dot = dotsLoad(dots[n] + x), sure = (Dots) (dot >= HIGH);
				low |= dot & ~sure, high |= dot & sure;
			}
			uint64_t two[2][2];
			memcpy(two[0], &low, sizeof(two[0])), memcpy(two[1], &high, sizeof(two[1]));
			for (unsigned k = 0; k < 2; k++) {
				has[n][k] = (two[k][0] | two[k][1]) & UINT64_C(0x000F000F000F000F);
			}
		}
		// Where nothing else is, the hindmost layer has its tiles' first color
		for (unsigned n = PRIORITIES; n--;) {
			if (turn[n] < 8 && !(turn[n] & 1) && !isOff(v, turn[n] >> 1)) {
				under[unders].dots = dots[turn[n] >> 1], under[unders++].but = split[turn[n] >> 1] ? HIGH : 0;
			}
		}
		level = 0;
		for (unsigned n = 0; n < PRIORITIES; n++) {
			if (turn[n] >= 8) {
				level++;
			} else if (has[turn[n] >> 1][turn[n] & 1]) {
				over[overs].dots = dots[turn[n] >> 1], over[overs].high = turn[n] & 1 ? HIGH : 0, over[overs++].mark = (uint16_t) (1 << level);
			}
		}
		for (unsigned x = 0; x < S24_WIDTH; x += 8) {
			Dots all = { 0 }, marks = { 0 };
			for (unsigned n = 0; n < unders; n++) {
				Dots const dot = dotsLoad(under[n].dots + x);
				all = dotsPick((Dots) (dot != NOWHERE) & (Dots) ((dot & under[n].but) == 0), dot, all);
			}
			for (unsigned n = 0; n < overs; n++) {
				Dots const dot = dotsLoad(over[n].dots + x), there = (Dots) ((dot & 15) != 0) & (Dots) ((dot & HIGH) == over[n].high);
				all = dotsPick(there, dot, all), marks |= there & over[n].mark;
			}
			dotsStore(o + x, all & 0xFFF);
			dotsNarrow(&taken[y][x], marks);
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
