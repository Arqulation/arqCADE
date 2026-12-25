/* Copyright (c) David Haywood, Luca Elia, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cave/cv1k_v.cpp, cv1k_v_in.ipp and cv1k_v_pixel.ipp (BSD-3-Clause). */

#include "cv1kdraw.h"

#include <string.h>

enum { SOLID = 0x8000, MOST = 31, NO_TINT = 0x20, MARGIN = 32, WIDE = 320, HIGH = 240 };
enum { TRANSPARENT = 0x100, BLENDS = 0x200, FLIP_Y = 0x400, FLIP_X = 0x800 };
enum { DRAW_WORDS = 10, UPLOAD_WORDS = 8 };

// --- Dots ---

// What a color is multiplied with before two are added: the source's, the destination's or a fixed number, or 31 less one of these
struct Factor {
	uint16_t source, destination, fixed, turned;
};
struct Blend {
	struct Factor source, destination;
	uint16_t tint[3];
	uint16_t holes;               // 0 if dots without their highest bit are left out, else FFFF
};

static struct Factor factorOf(unsigned mode, unsigned alpha) {
	struct Factor f = { 0, 0, 0, (uint16_t) (mode >= 4 && mode < 7 ? MOST : 0) };
	switch (mode & 3) {
	case 0:
		f.fixed = (uint16_t) alpha;
		break;
	case 1:
		f.source = MOST;
		break;
	case 2:
		f.destination = MOST;
		break;
	default:
		f.fixed = MOST;
	}
	return f;
}

#define PART31(n) ((uint16_t) ((uint32_t) (uint16_t) (n) * 2115 >> 16))  // n / 31, for the n that come up here
#define LEAST(n) ((uint16_t) ((n) < MOST ? (n) : MOST))
#define FACTOR(f, s, d) ((uint16_t) ((((s) & f##Source) | ((d) & f##Destination) | f##Fixed) ^ f##Turned))

// All in 16 bits, so that the compiler makes it work on eight dots at a time. slip: MAME adds the red of the source to all three colors in one of the modes.
static inline __attribute__((always_inline)) void dotsDraw(uint16_t* to, const uint16_t* from, int step, int count, const struct Blend* blend,
		bool tinted, bool blended, bool slip) {
	uint16_t const tintR = blend->tint[0], tintG = blend->tint[1], tintB = blend->tint[2], holes = blend->holes;
	uint16_t const sSource = blend->source.source, sDestination = blend->source.destination, sFixed = blend->source.fixed, sTurned = blend->source.turned;
	uint16_t const dSource = blend->destination.source, dDestination = blend->destination.destination, dFixed = blend->destination.fixed, dTurned = blend->destination.turned;
	for (int i = 0; i < count; i++) {
		uint16_t const s = from[step * i], d = to[i];
		uint16_t r = s >> 10 & MOST, g = s >> 5 & MOST, b = s & MOST;
		if (tinted) {
			r = PART31(r * tintR), g = PART31(g * tintG), b = PART31(b * tintB);
			r = LEAST(r), g = LEAST(g), b = LEAST(b);
		}
		if (blended) {
			uint16_t const dr = d >> 10 & MOST, dg = d >> 5 & MOST, db = d & MOST;
			uint16_t const sr = PART31(r * FACTOR(s, r, dr)), sg = slip ? sr : PART31(g * FACTOR(s, g, dg)), sb = slip ? sr : PART31(b * FACTOR(s, b, db));
			r = (uint16_t) (sr + PART31(dr * FACTOR(d, r, dr))), g = (uint16_t) (sg + PART31(dg * FACTOR(d, g, dg)));
			b = (uint16_t) (sb + PART31(db * FACTOR(d, b, db)));
			r = LEAST(r), g = LEAST(g), b = LEAST(b);
		}
		uint16_t const mask = (uint16_t) ((uint16_t) ((int16_t) s >> 15) | holes), out = (uint16_t) ((s & SOLID) | r << 10 | g << 5 | b);
		to[i] = (uint16_t) ((out & mask) | (d & ~mask));
	}
}

enum { WITH_TINT = 1, WITH_BLEND = 2, WITH_FLIP = 4, WITH_SLIP = 8 };

static void rowDraw(uint16_t* to, const uint16_t* from, int count, const struct Blend* b, unsigned kind) {
	switch (kind) {
	case 0: dotsDraw(to, from, 1, count, b, false, false, false); break;
	case WITH_TINT: dotsDraw(to, from, 1, count, b, true, false, false); break;
	case WITH_BLEND: dotsDraw(to, from, 1, count, b, false, true, false); break;
	case WITH_BLEND | WITH_TINT: dotsDraw(to, from, 1, count, b, true, true, false); break;
	case WITH_FLIP: dotsDraw(to, from, -1, count, b, false, false, false); break;
	case WITH_FLIP | WITH_TINT: dotsDraw(to, from, -1, count, b, true, false, false); break;
	case WITH_FLIP | WITH_BLEND: dotsDraw(to, from, -1, count, b, false, true, false); break;
	case WITH_FLIP | WITH_BLEND | WITH_TINT: dotsDraw(to, from, -1, count, b, true, true, false); break;
	case WITH_SLIP | WITH_BLEND: case WITH_SLIP | WITH_BLEND | WITH_TINT: dotsDraw(to, from, 1, count, b, true, true, true); break;
	default: dotsDraw(to, from, -1, count, b, true, true, true); break;
	}
}

// --- Rectangles ---

struct Clip {
	int left, right, top, bottom;  // the first and the last that are inside
};
struct Rectangle {
	int x, y, width, height;       // where it goes
	unsigned fromX, fromY;
	unsigned kind;
	bool flipX, flipY;
};

static int smaller(int a, int b) {
	return a < b ? a : b;
}

static int larger(int a, int b) {
	return a > b ? a : b;
}

static void rectangleDraw(uint16_t* dots, const struct Rectangle* q, const struct Clip* clip, const struct Blend* b) {
	int const left = larger(clip->left - q->x, 0), right = smaller(clip->right + 1 - q->x, q->width);
	int const top = larger(clip->top - q->y, 0), bottom = smaller(clip->bottom + 1 - q->y, q->height);
	if (arcMameLike && q->fromX + (unsigned) q->width > CV1K_WIDE) {
		return;  // (one that goes over the memory's right edge isn't drawn by MAME)
	}
	for (int y = top; y < bottom; y++) {
		const uint16_t* const from = dots + ((q->fromY + (unsigned) (q->flipY ? q->height - 1 - y : y)) & (CV1K_HIGH - 1)) * CV1K_WIDE;
		uint16_t* const to = dots + ((unsigned) (q->y + y) & (CV1K_HIGH - 1)) * CV1K_WIDE;
		for (int x = left; x < right;) {
			int const fromX = (int) ((q->fromX + (unsigned) (q->flipX ? q->width - 1 - x : x)) & (CV1K_WIDE - 1)), toX = (q->x + x) & (CV1K_WIDE - 1);
			int const count = smaller(right - x, smaller(CV1K_WIDE - toX, q->flipX ? fromX + 1 : CV1K_WIDE - fromX));
			rowDraw(to + toX, from + fromX, count, b, q->kind);
			x += count;
		}
	}
}

// --- The list, and the time it takes ---

enum { DOT_CLOCK = 13, WORD_CLOCK = 20, IDLE_BYTES = 64, IDLE_TIME = 700, LINE = 63600, LINE_LOST = 2160 };  // in nanoseconds
enum { OPEN_SOURCE = 6, OPEN_DESTINATION = 31, BEGIN = 12, PIECE = 32 };  // clocks for the dots' memory: to open one of its rows, which hold 32 by 32 dots

struct List {
	struct Cv1kDraw* chip;
	const struct Cv1kMemory* m;
	struct Clip clip;
	uint32_t at;
	int64_t time;
};

static uint16_t wordNext(struct List* l) {
	uint32_t const word = l->m->ram[(l->at & (l->m->ramSize - 1)) >> 2];
	unsigned const shift = l->at & 2 ? 0 : 16;
	l->at += 2;
	return (uint16_t) (word >> shift);
}

static void clipSet(struct List* l, bool window) {
	int const x = (int) l->chip->clipX, y = (int) l->chip->clipY;
	l->clip = window ? (struct Clip) { x - MARGIN, x + WIDE - 1 + MARGIN, y - MARGIN, y + HIGH - 1 + MARGIN } : (struct Clip) { 0, CV1K_WIDE - 1, 0, CV1K_HIGH - 1 };
}

static void nothingDrawn(struct List* l, unsigned bytes) {
	l->chip->idle += bytes;
	if (l->chip->idle >= IDLE_BYTES) {
		l->chip->idle -= IDLE_BYTES;
		l->time += IDLE_TIME;
	}
}

static int rowsOpened(int start, int size) {  // in one direction
	int const rest = size % PIECE, apart = start & (PIECE - 1);
	return size / PIECE * (apart ? 2 : 1) + (rest ? 1 + (apart + rest > PIECE) : 0);
}

static void timeAdd(struct List* l, const struct Rectangle* q) {
	int const x = arcMameLike ? (uint16_t) q->x : q->x, y = arcMameLike ? (uint16_t) q->y : q->y;  // (MAME takes what begins left of 0 for something far to the right)
	int left = x, right = x + q->width - 1, top = y, bottom = y + q->height - 1;
	if (left > l->clip.right || right < l->clip.left || top > l->clip.bottom || bottom < l->clip.top) {
		nothingDrawn(l, 2 * DRAW_WORDS);
		return;
	}
	left = larger(left, l->clip.left), right = smaller(right, l->clip.right), top = larger(top, l->clip.top), bottom = smaller(bottom, l->clip.bottom);
	if (arcMameLike) {  // (and has everything begin at the window's edge where that lies left of 0 or above it)
		left = l->clip.left < 0 ? l->clip.left : left, top = l->clip.top < 0 ? l->clip.top : top;
	}
	int const width = right - left + 1, height = bottom - top + 1;
	int const opened = rowsOpened((int) q->fromX, width) * rowsOpened((int) q->fromY, height) * OPEN_SOURCE + rowsOpened(left, width) * rowsOpened(top, height) * OPEN_DESTINATION;
	int const written = ((right | 3) - (left & ~3) + 1) * height;
	l->chip->idle = 0;
	l->time += (int64_t) (width * height / 4 + written / 2 + opened + BEGIN) * DOT_CLOCK;
}

static void draw(struct List* l, unsigned mode) {
	uint16_t w[DRAW_WORDS] = { (uint16_t) mode };
	for (unsigned i = 1; i < DRAW_WORDS; i++) {
		w[i] = wordNext(l);
	}
	unsigned const sourceMode = mode >> 4 & 7, destinationMode = mode & 7, sourceAlpha = w[1] >> 11, destinationAlpha = w[1] >> 3 & MOST;
	struct Blend const b = {
		factorOf(sourceMode, sourceAlpha), factorOf(destinationMode, destinationAlpha),
		{ w[8] >> 2 & 0x3F, w[9] >> 10, w[9] >> 2 & 0x3F }, (uint16_t) (mode & TRANSPARENT ? 0 : 0xFFFF)
	};
	struct Rectangle q = {
		.x = (int16_t) w[4], .y = (int16_t) w[5], .width = (w[6] & (CV1K_WIDE - 1)) + 1, .height = (w[7] & (CV1K_HIGH - 1)) + 1,
		.fromX = w[2] & (CV1K_WIDE - 1), .fromY = w[3] & (CV1K_HIGH - 1), .flipX = mode & FLIP_X, .flipY = mode & FLIP_Y
	};
	bool const replaces = sourceMode == 0 && sourceAlpha == MOST && destinationMode == 4 && destinationAlpha == MOST;  // (all of the source, nothing of the other)
	q.kind = (b.tint[0] != NO_TINT || b.tint[1] != NO_TINT || b.tint[2] != NO_TINT ? WITH_TINT : 0) | (q.flipX ? WITH_FLIP : 0);
	q.kind |= mode & BLENDS && !replaces ? WITH_BLEND | (arcMameLike && destinationMode == 2 ? WITH_SLIP : 0) : 0;
	timeAdd(l, &q);
	rectangleDraw(l->m->dots, &q, &l->clip, &b);
}

static void upload(struct List* l) {
	uint16_t w[UPLOAD_WORDS];
	for (unsigned i = 1; i < UPLOAD_WORDS; i++) {
		w[i] = wordNext(l);
	}
	unsigned const width = (w[6] & (CV1K_WIDE - 1)) + 1u, height = (w[7] & (CV1K_HIGH - 1)) + 1u;
	for (unsigned y = 0; y < height; y++) {
		uint16_t* const to = l->m->dots + ((w[5] + y) & (CV1K_HIGH - 1)) * CV1K_WIDE;
		for (unsigned x = 0; x < width; x++) {
			to[(w[4] + x) & (CV1K_WIDE - 1)] = wordNext(l);
		}
	}
	l->chip->idle = 0;
	l->time += (int64_t) ((2 * UPLOAD_WORDS + width * height * 2) / 4) * WORD_CLOCK;
}

int64_t cv1kDrawList(struct Cv1kDraw* d, const struct Cv1kMemory* m) {
	struct List l = { .chip = d, .m = m, .at = d->list };
	uint64_t const end = (uint64_t) l.at + m->ramSize;  // (a list without an end would go around)
	clipSet(&l, true);
	while (l.at < end) {
		uint16_t const word = wordNext(&l);
		if (word >> 12 == 1) {
			draw(&l, word);
		} else if (word >> 12 == 2) {
			upload(&l);
		} else if (word >> 12 == 0xC) {
			clipSet(&l, wordNext(&l));
			nothingDrawn(&l, 2);
		} else {
			break;
		}
	}
	return l.time + l.time / LINE * LINE_LOST;  // (part of each line's time goes to the screen)
}
