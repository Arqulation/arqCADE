/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "picture.h"
#include "../simd.h"

#include <stdlib.h>
#include <string.h>

bool konamiPictureLoad(struct KonamiPicture* p, int left, int top, int width, int height) {
	size_t const dots = (size_t) width * (size_t) height;
	p->left = left, p->top = top, p->width = width, p->height = height;
	p->from = 0, p->to = height;
	p->dots = calloc(dots, sizeof(p->dots[0]));
	p->marks = calloc(dots, 1);
	return p->dots && p->marks;
}

bool konamiPictureMixes(struct KonamiPicture* p) {
	p->beneath = calloc((size_t) p->width * (size_t) p->height, sizeof(p->beneath[0]));
	return p->beneath;
}

void konamiPictureFree(struct KonamiPicture* p) {
	free(p->dots);
	free(p->marks);
	free(p->beneath);
	p->dots = NULL, p->marks = NULL, p->beneath = NULL;
}

void konamiPictureUnmark(struct KonamiPicture* p) {
	size_t const first = (size_t) p->width * (size_t) p->from;
	memset(p->marks + first, 0, (size_t) p->width * (size_t) p->to - first);
}

void konamiPictureFill(struct KonamiPicture* p, unsigned color) {
	size_t const first = (size_t) p->width * (size_t) p->from, end = (size_t) p->width * (size_t) p->to;
	for (size_t i = first; i < end; i++) {
		p->dots[i] = (uint16_t) color;
	}
	konamiPictureUnmark(p);
}

void konamiPictureShow(const struct KonamiPicture* p, const uint32_t* colors, const uint32_t* dark, const uint32_t* bright) {
	for (int line = p->from; line < p->to; line++) {
		const uint16_t* dot = p->dots + (size_t) line * (size_t) p->width;
		uint32_t* to = arcPicture + (size_t) (p->turnY ? p->height - 1 - line : line) * (size_t) p->width + (p->turnX ? p->width - 1 : 0);
		int const step = p->turnX ? -1 : 1;
		for (int x = 0; x < p->width; x++, dot++, to += step) {
			const uint32_t* const from = *dot < KONAMI_COLORS ? colors : *dot & KONAMI_DARK ? dark : bright;
			*to = from[*dot & (KONAMI_COLORS - 1)];
		}
	}
}

struct KonamiClip konamiClip(const struct KonamiPicture* p) {
	return (struct KonamiClip) { p->left, p->top + p->from, p->left + p->width, p->top + p->to };
}

static inline void dotDraw(const struct KonamiStamp* s, unsigned dot, uint16_t* to, uint8_t* mark) {
	if (dot == 0) {
		return;
	}
	unsigned const kind = s->all || dot == s->last ? s->kind : KONAMI_OPAQUE;
	bool const hidden = (s->under | 1u << KONAMI_SPRITE) >> (*mark & KONAMI_MARKS) & 1;  // (by a sprite in front of it, whatever else)
	if (s->plain) {
		*to = (uint16_t) (kind != KONAMI_OPAQUE ? *to | s->shade : s->color + dot);
	} else if (kind != KONAMI_OPAQUE) {
		if (!(*mark & KONAMI_SHADED) && !hidden) {
			*to |= *to & (KONAMI_DARK | KONAMI_BRIGHT) ? 0 : s->shade;
			*mark = (uint8_t) (*mark | kind << 6);
		}
	} else {
		if (!hidden) {
			unsigned const shaded = (*mark & KONAMI_SHADED_FAR) == KONAMI_SHADED_FAR ? *to & (KONAMI_DARK | KONAMI_BRIGHT) : 0;
			*to = (uint16_t) ((s->color + dot) | shaded);
		}
		*mark = KONAMI_SPRITE;
	}
}

// The same for eight dots
static inline void dotsDraw(const struct KonamiStamp* s, Dots dots, uint16_t* to, uint8_t* mark) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	uint64_t some[2];
	memcpy(some, &dots, sizeof(some));
	if (!(some[0] | some[1])) {
		return;
	}
	Dots const none = { 0 }, there = (Dots) (dots != 0), now = dotsLoad(to), drawn = dots + (uint16_t) s->color;
	Dots const casts = s->kind == KONAMI_OPAQUE ? none : s->all ? there : there & (Dots) (dots == s->last), solid = there & ~casts;
	if (s->plain) {
		dotsStore(to, dotsPick(solid, drawn, now | (casts & s->shade)));
		return;
	}
	uint32_t const under = s->under | 1u << KONAMI_SPRITE;
	uint16_t const either = KONAMI_DARK | KONAMI_BRIGHT;
	Dots const marks = dotsTurned(mark, false), by = marks & 15;
	Dots const sums = dotsPick((Dots) ((marks & 16) != 0), (none + (uint16_t) (under >> 16)) >> by, (none + (uint16_t) under) >> by);
	Dots const seen = (Dots) ((sums & 1) == 0), shades = now & either;
	Dots const shaded = shades & (Dots) ((marks & KONAMI_SHADED_FAR) == KONAMI_SHADED_FAR);
	Dots const falls = casts & seen & (Dots) ((marks & KONAMI_SHADED) == 0);
	Dots const result = dotsPick(solid & seen, drawn | shaded, now | (falls & (Dots) (shades == 0) & s->shade));
	dotsStore(to, result);
	Bytes const after = __builtin_convertvector(dotsPick(solid, none + KONAMI_SPRITE, marks | (falls & (uint16_t) (s->kind << 6))), Bytes);
	memcpy(mark, &after, sizeof(after));
}

void konamiStamp(struct KonamiPicture* p, const struct KonamiClip* c, const struct KonamiStamp* s, int x, int y, int width, int height) {
	if (width < 1 || height < 1 || x >= c->right || y >= c->bottom || x + width <= c->left || y + height <= c->top) {
		return;
	}
	int const columns = s->columns ? s->columns : 16, rows = s->rows ? s->rows : 16;
	int32_t const stepX = (columns << 16) / width, stepY = (rows << 16) / height;
	int const fromX = x < c->left ? c->left - x : 0, fromY = y < c->top ? c->top - y : 0;
	int const toX = x + width > c->right ? c->right - x : width, toY = y + height > c->bottom ? c->bottom - y : height;
	for (int row = fromY; row < toY; row++) {
		int const line = (s->turnY ? height - 1 - row : row) * stepY >> 16;
		size_t const at = (size_t) (y + row - p->top) * (size_t) p->width + (size_t) (x + fromX - p->left);
		uint16_t* to = p->dots + at;
		uint8_t* mark = p->marks + at;
		const uint8_t* const from = s->dots + columns * line;
		int column = fromX;
		if (width == columns) {
			for (; column + 8 <= toX; column += 8, to += 8, mark += 8) {
				dotsDraw(s, dotsTurned(from + (s->turnX ? columns - 8 - column : column), s->turnX), to, mark);
			}
		}
		int32_t place = (s->turnX ? width - 1 - column : column) * stepX;
		int32_t const step = s->turnX ? -stepX : stepX;
		for (; column < toX; column++, place += step) {
			dotDraw(s, from[place >> 16], to++, mark++);
		}
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

void konamiColors(const uint8_t* words, unsigned count, uint32_t* colors) {
	for (unsigned i = 0; i < count; i++) {
		unsigned const word = (unsigned) (words[2 * i] << 8 | words[2 * i + 1]);
		colors[i] = five(word) << 16 | five(word >> 5) << 8 | five(word >> 10);
	}
}

void konamiColorsBgr(const uint16_t* words, unsigned count, uint32_t* colors) {
	for (unsigned i = 0; i < count; i++) {
		colors[i] = five(words[i]) << 16 | five(words[i] >> 5) << 8 | five(words[i] >> 10);
	}
}

void konamiColorsRgb(const uint16_t* words, unsigned count, uint32_t* colors) {
	for (unsigned i = 0; i < count; i++) {
		colors[i] = five(words[i] >> 10) << 16 | five(words[i] >> 5) << 8 | five(words[i]);
	}
}

void konamiColorsWide(const uint16_t* words, unsigned count, uint32_t* colors) {
	for (unsigned i = 0; i < count; i++) {
		colors[i] = (words[2 * i] & 0xFFu) << 16 | words[2 * i + 1];
	}
}

void konamiColorsWideBgr(const uint16_t* words, unsigned count, uint32_t* colors) {
	for (unsigned i = 0; i < count; i++) {
		colors[i] = (words[2 * i + 1] & 0xFFu) << 16 | (words[2 * i + 1] & 0xFF00u) | (words[2 * i] & 0xFFu);
	}
}

void konamiShade(const uint32_t* colors, unsigned count, float factor, uint32_t* shaded) {
	for (unsigned i = 0; i < count; i++) {
		uint32_t sum = 0;
		for (unsigned shift = 0; shift < 24; shift += 8) {
			uint32_t const part = (uint32_t) ((float) (colors[i] >> shift & 0xFF) * factor);
			sum |= (part > 255 ? 255 : part) << shift;
		}
		shaded[i] = sum;
	}
}
