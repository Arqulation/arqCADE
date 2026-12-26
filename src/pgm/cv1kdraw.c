/* Copyright (c) David Haywood, Luca Elia, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cave/cv1k_v.cpp, cv1k_v_in.ipp and cv1k_v_pixel.ipp (BSD-3-Clause). */

#include "cv1kdraw.h"

#include "../simd.h"

#include <string.h>

#ifdef __aarch64__
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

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
#define FACTOR(f, s, d) ((((s) & f##Source) | ((d) & f##Destination) | f##Fixed) ^ f##Turned)

// One dot after the other. slip: MAME adds the red of the source to all three colors in one of the modes.
static void dotsPlain(uint16_t* to, const uint16_t* from, int step, int count, const struct Blend* blend, bool tinted, bool blended, bool slip) {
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

enum { EIGHT = 8 };
typedef int16_t Signed __attribute__((vector_size(16)));

// n / 31: with 2116 / 65536 it's the same up to 961, the most that a color and a factor make, and past the limit for the most with a tint, 1953
static inline Dots parts31(Dots n) {
#ifdef __aarch64__
	return (Dots) vqdmulhq_n_s16((int16x8_t) n, 2116 / 2);
#elif defined(__SSE2__)
	return (Dots) _mm_mulhi_epu16((__m128i) n, _mm_set1_epi16(2116));
#else
	for (unsigned i = 0; i < EIGHT; i++) {
		n[i] = PART31(n[i]);
	}
	return n;
#endif
}

static inline Dots least(Dots n) {
#ifdef __aarch64__
	return (Dots) vminq_u16((uint16x8_t) n, vdupq_n_u16(MOST));
#elif defined(__SSE2__)
	return (Dots) _mm_min_epi16((__m128i) n, _mm_set1_epi16(MOST));
#else
	Dots const less = (Dots) (n < MOST);
	return (n & less) | (MOST & ~less);
#endif
}

static inline Dots turned(Dots d) {
#ifdef __clang__
	return __builtin_shufflevector(d, d, 7, 6, 5, 4, 3, 2, 1, 0);
#else
	return __builtin_shuffle(d, (Dots) { 7, 6, 5, 4, 3, 2, 1, 0 });
#endif
}

enum Mix { REPLACES, FIXED, SOURCE_FIXED, ANY };  // what the colors are multiplied with: nothing is added; fixed numbers; for the source only; or by the dot

// Eight at once, and the last ones as eight of which only some count. from: the first dot, with those to its left next if it's flipped
static inline __attribute__((always_inline)) void dotsDraw(uint16_t* to, const uint16_t* from, int count, const struct Blend* blend, bool flip, bool tinted, enum Mix mix) {
	static const uint16_t some[2 * EIGHT] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
	Dots const none = { 0 }, tintR = none + blend->tint[0], tintG = none + blend->tint[1], tintB = none + blend->tint[2], holes = none + blend->holes;
	Dots const sSource = none + blend->source.source, sDestination = none + blend->source.destination, sTurned = none + blend->source.turned;
	Dots const dSource = none + blend->destination.source, dDestination = none + blend->destination.destination, dTurned = none + blend->destination.turned;
	Dots const sFixed = none + (uint16_t) (mix == ANY ? blend->source.fixed : blend->source.fixed ^ blend->source.turned);
	Dots const dFixed = none + (uint16_t) (mix != FIXED ? blend->destination.fixed : blend->destination.fixed ^ blend->destination.turned);
	for (int i = 0; i < count; i += EIGHT) {
		Dots const s = flip ? turned(dotsLoad(from - i - (EIGHT - 1))) : dotsLoad(from + i), d = dotsLoad(to + i);
		Dots r = s >> 10 & MOST, g = s >> 5 & MOST, b = s & MOST;
		if (tinted) {
			r = least(parts31(r * tintR)), g = least(parts31(g * tintG)), b = least(parts31(b * tintB));
		}
		if (mix != REPLACES) {
			Dots const dr = d >> 10 & MOST, dg = d >> 5 & MOST, db = d & MOST;
			Dots const sr = parts31(r * (mix == ANY ? FACTOR(s, r, dr) : sFixed)), sg = parts31(g * (mix == ANY ? FACTOR(s, g, dg) : sFixed));
			Dots const sb = parts31(b * (mix == ANY ? FACTOR(s, b, db) : sFixed));
			r = least(sr + parts31(dr * (mix == FIXED ? dFixed : FACTOR(d, r, dr)))), g = least(sg + parts31(dg * (mix == FIXED ? dFixed : FACTOR(d, g, dg))));
			b = least(sb + parts31(db * (mix == FIXED ? dFixed : FACTOR(d, b, db))));
		}
		Dots mask = (Dots) ((Signed) s >> 15) | holes;
		if (count - i < EIGHT) {
			mask &= dotsLoad(some + EIGHT - (count - i));
		}
		dotsStore(to + i, dotsPick(mask, (s & SOLID) | r << 10 | g << 5 | b, d));
	}
}

enum { WITH_TINT = 1, WITH_BLEND = 2, WITH_FLIP = 4, WITH_SLIP = 8 };

static bool isFixed(const struct Factor* f) {
	return !(f->source | f->destination);
}

// near: the dots next to the row, on either side, may not be there
static void rowDraw(uint16_t* to, const uint16_t* from, int count, const struct Blend* b, unsigned kind, bool near) {
	bool const flip = kind & WITH_FLIP;
	intptr_t const apart = ((intptr_t) to - (intptr_t) from) / (intptr_t) sizeof(*to);
	// Where it draws what it reads a little later, each dot has to be done by itself
	if (kind & WITH_SLIP || near || (flip ? apart < 0 && apart > -2 * (count + EIGHT) : apart > 0 && apart < EIGHT)) {
		dotsPlain(to, from, flip ? -1 : 1, count, b, kind & (WITH_TINT | WITH_SLIP), kind & WITH_BLEND, kind & WITH_SLIP);
		return;
	}
	enum Mix const mix = !(kind & WITH_BLEND) ? REPLACES : !isFixed(&b->source) ? ANY : isFixed(&b->destination) ? FIXED : SOURCE_FIXED;
#define ROW(m) case m: \
		flip ? kind & WITH_TINT ? dotsDraw(to, from, count, b, true, true, m) : dotsDraw(to, from, count, b, true, false, m) \
			: kind & WITH_TINT ? dotsDraw(to, from, count, b, false, true, m) : dotsDraw(to, from, count, b, false, false, m); \
		break;
	switch (mix) {
	ROW(REPLACES)
	ROW(FIXED)
	ROW(SOURCE_FIXED)
	ROW(ANY)
	}
#undef ROW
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

enum { AHEAD = 4, LINE_DOTS = 32, MOST_DOTS = 4 * LINE_DOTS };  // rows are far apart in memory: how many of them early they're asked for, and how much of each

static inline void rowAsk(const uint16_t* from, const uint16_t* to, int count) {
	for (int i = 0; i < count + LINE_DOTS - 1 && i < MOST_DOTS; i += LINE_DOTS) {
		__builtin_prefetch(from + i);
		__builtin_prefetch(to + i, 1);
	}
}

static void rectangleDraw(uint16_t* dots, const struct Rectangle* q, const struct Clip* clip, const struct Blend* b) {
	int const left = larger(clip->left - q->x, 0), right = smaller(clip->right + 1 - q->x, q->width);
	int const top = larger(clip->top - q->y, 0), bottom = smaller(clip->bottom + 1 - q->y, q->height);
	if (arcMameLike && q->fromX + (unsigned) q->width > CV1K_WIDE) {
		return;  // (one that goes over the memory's right edge isn't drawn by MAME)
	}
	unsigned const firstX = (q->fromX + (unsigned) (q->flipX ? q->width - right : left)) & (CV1K_WIDE - 1), firstTo = (unsigned) (q->x + left) & (CV1K_WIDE - 1);
	for (int y = top; y < bottom; y++) {
		if (y + AHEAD < bottom) {
			int const later = y + AHEAD;
			rowAsk(dots + ((q->fromY + (unsigned) (q->flipY ? q->height - 1 - later : later)) & (CV1K_HIGH - 1)) * CV1K_WIDE + firstX,
				dots + ((unsigned) (q->y + later) & (CV1K_HIGH - 1)) * CV1K_WIDE + firstTo, right - left);
		}
		unsigned const fromY = (q->fromY + (unsigned) (q->flipY ? q->height - 1 - y : y)) & (CV1K_HIGH - 1), toY = (unsigned) (q->y + y) & (CV1K_HIGH - 1);
		const uint16_t* const from = dots + fromY * CV1K_WIDE;
		uint16_t* const to = dots + toY * CV1K_WIDE;
		bool const near = fromY == 0 || fromY == CV1K_HIGH - 1 || toY == CV1K_HIGH - 1;  // (at the memory's ends)
		for (int x = left; x < right;) {
			int const fromX = (int) ((q->fromX + (unsigned) (q->flipX ? q->width - 1 - x : x)) & (CV1K_WIDE - 1)), toX = (q->x + x) & (CV1K_WIDE - 1);
			int const count = smaller(right - x, smaller(CV1K_WIDE - toX, q->flipX ? fromX + 1 : CV1K_WIDE - fromX));
			rowDraw(to + toX, from + fromX, count, b, q->kind, near);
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

// The next dots of the list, as many as lie in one piece there and in the dots' memory. Returns how many.
static unsigned dotsCopy(struct List* l, uint16_t* restrict to, unsigned count) {
	unsigned const at = l->at & (l->m->ramSize - 1);
	if (at & 2 || count < 2) {
		*to = wordNext(l);
		return 1;
	}
	unsigned const left = (l->m->ramSize - (at & ~3u)) / 4, pairs = count / 2 < left ? count / 2 : left;
	const uint32_t* restrict const from = l->m->ram + (at >> 2);
	for (unsigned i = 0; i < pairs; i++) {
		to[2 * i] = (uint16_t) (from[i] >> 16), to[2 * i + 1] = (uint16_t) from[i];
	}
	l->at += 4 * pairs;
	return 2 * pairs;
}

static void upload(struct List* l) {
	uint16_t w[UPLOAD_WORDS];
	for (unsigned i = 1; i < UPLOAD_WORDS; i++) {
		w[i] = wordNext(l);
	}
	unsigned const width = (w[6] & (CV1K_WIDE - 1)) + 1u, height = (w[7] & (CV1K_HIGH - 1)) + 1u;
	for (unsigned y = 0; y < height; y++) {
		uint16_t* const to = l->m->dots + ((w[5] + y) & (CV1K_HIGH - 1)) * CV1K_WIDE;
		for (unsigned x = 0; x < width;) {
			unsigned const toX = (w[4] + x) & (CV1K_WIDE - 1), most = CV1K_WIDE - toX;
			x += dotsCopy(l, to + toX, width - x < most ? width - x : most);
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
