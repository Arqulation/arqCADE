/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarimo.cpp (BSD-3-Clause). */

#include "atarimo.h"

#include <string.h>

enum { WORDS = 4, MOST = 1024, NOWHERE = 123456, PENS = 16 };

static struct AtariMoPart part(const uint16_t bits[WORDS]) {
	struct AtariMoPart p = { 0, 0, 0 };
	for (unsigned i = 0; i < WORDS; i++) {
		if (bits[i]) {
			p.word = (uint8_t) i, p.shift = (uint8_t) __builtin_ctz(bits[i]), p.mask = (uint16_t) (bits[i] >> p.shift);
		}
	}
	return p;
}

static unsigned width(unsigned mask) {  // how many bits it has
	return mask ? 32 - (unsigned) __builtin_clz(mask) : 0;
}

void atariMoLoad(struct AtariMo* m, const struct AtariMoWiring* w, const struct ArcTiles* tiles) {
	memset(m, 0, sizeof(*m));
	m->w = w, m->tiles = tiles;
	m->link = part(w->link), m->tile = part(w->tile), m->tileHigh = part(w->tileHigh), m->color = part(w->color), m->colorHigh = part(w->colorHigh);
	m->x = part(w->x), m->y = part(w->y), m->width = part(w->width), m->height = part(w->height);
	m->flipX = part(w->flipX), m->flipY = part(w->flipY), m->priority = part(w->priority);
	m->beside = part(w->beside), m->still = part(w->still), m->isSpecial = part(w->isSpecial);
	m->tileBits = (uint8_t) width(m->tile.mask), m->colorBits = (uint8_t) width(m->color.mask);
	m->entries = (uint16_t) (1u << width(m->link.mask));
	m->across = (uint16_t) ((1u << width(m->x.mask)) - 1), m->down = (uint16_t) ((1u << width(m->y.mask)) - 1);
	m->bandShift = w->band ? (uint8_t) __builtin_ctz(w->band) : 0;
}

static inline unsigned take(const uint16_t* entry, struct AtariMoPart p) {
	return entry[p.word] >> p.shift & p.mask;
}

struct Clip {
	int left, right, top, bottom;          // the first that is seen and the one after the last, in the objects' places
};

static void tileDraw(struct ArcCanvas* c, const struct AtariMoView* v, const struct ArcTiles* t, const struct Clip* clip, uint32_t tile, unsigned color,
	bool flipX, bool flipY, int x, int y) {
	int const width = t->width, height = t->height;
	int const from = x < clip->left ? clip->left : x, to = x + width > clip->right ? clip->right : x + width;
	int const first = y < clip->top ? clip->top : y, last = y + height > clip->bottom ? clip->bottom : y + height;
	const uint8_t* const dots = t->dots + (size_t) (tile % t->count) * (unsigned) (width * height);
	for (int line = first; line < last && from < to; line++) {
		const uint8_t* const row = dots + (flipY ? height - 1 - (line - y) : line - y) * width;
		uint16_t* const out = c->dots + (line - v->top) * c->width - v->left;
		if (flipX) {
			for (int at = from; at < to; at++) {
				unsigned const dot = row[width - 1 - (at - x)];
				out[at] = dot ? (uint16_t) (color + dot) : out[at];
			}
		} else {
			for (int at = from; at < to; at++) {
				unsigned const dot = row[at - x];
				out[at] = dot ? (uint16_t) (color + dot) : out[at];
			}
		}
	}
}

struct Place {
	int last, next;                        // where the object before was, and where this one has to be
};

static void objectDraw(const struct AtariMo* m, const struct AtariMoView* v, struct ArcCanvas* c, const struct Clip* clip, const uint16_t* entry,
	struct Place* place) {
	uint32_t tile = take(entry, m->tile) | take(entry, m->tileHigh) << m->tileBits;
	unsigned color = take(entry, m->color) | take(entry, m->colorHigh) << m->colorBits;
	const struct ArcTiles* t = m->tiles;
	if (m->look) {
		m->look(&tile, &color, &t);
	}
	int x = (int) take(entry, m->x) + v->moved, y = -(int) take(entry, m->y);
	unsigned const across = take(entry, m->width) + 1, down = take(entry, m->height) + 1;
	bool const flipX = take(entry, m->flipX), flipY = take(entry, m->flipY);
	color = ((color * PENS) | take(entry, m->priority) << ATARI_PRIORITY) + m->w->colors;
	if (!take(entry, m->still)) {
		x -= v->x, y -= v->y;
	}
	y -= (int) down * t->height;

	if (place->next != NOWHERE) {
		x = place->next;
	}
	place->next = NOWHERE;
	if (take(entry, m->beside)) {
		if (m->w->movesNext) {
			place->next = x + t->width;
		} else {
			x = place->last + t->width;
		}
	}
	place->last = x;
	x &= m->across, y &= m->down;
	x -= x >= v->left + c->width ? m->across + 1 : 0;
	y -= y >= v->top + c->height ? m->down + 1 : 0;
	if (m->isSpecial.mask && take(entry, m->isSpecial) == m->w->special) {
		return;
	}

	int const right = flipX ? -t->width : t->width, below = flipY ? -t->height : t->height;
	x += flipX ? (int) (across - 1) * t->width : 0;
	y += flipY ? (int) (down - 1) * t->height : 0;
	for (unsigned i = 0; i < across * down; i++) {
		unsigned const column = m->w->byColumns ? i / down : i % across, row = m->w->byColumns ? i % down : i / across;
		int const atX = x + (int) column * right, atY = y + (int) row * below;
		if (atX > clip->left - t->width && atX < clip->right && atY > clip->top - t->height && atY < clip->bottom) {
			tileDraw(c, v, t, clip, tile + i, color, flipX, flipY, atX, atY);
		}
	}
}

static void listDraw(const struct AtariMo* m, const struct AtariMoView* v, struct ArcCanvas* c, const struct Clip* clip, unsigned first) {
	static uint16_t found[MOST][WORDS];
	bool seen[MOST] = { false };
	unsigned const most = m->w->most && m->w->most < MOST ? m->w->most : MOST;
	unsigned count = 0;
	for (unsigned at = first; count < most && at < MOST && !seen[at]; count++) {
		for (unsigned i = 0; i < WORDS; i++) {
			found[count][i] = v->list[m->w->split ? at + i * m->entries : at * WORDS + i];
		}
		seen[at] = true;
		at = m->w->linked ? take(found[count], m->link) : (at + 1) & m->link.mask;
	}
	struct Place place = { 0, NOWHERE };
	for (unsigned i = 0; i < count; i++) {
		objectDraw(m, v, c, clip, found[m->w->reversed ? count - 1 - i : i], &place);
	}
}

void atariMoDraw(const struct AtariMo* m, const struct AtariMoView* v, struct ArcCanvas* to) {
	for (int y = to->top; y < to->bottom; y++) {
		memset(to->dots + y * to->width, 0xFF, (size_t) to->width * sizeof(to->dots[0]));
	}
	struct Clip clip = { v->left, v->left + to->width, v->top + to->top, v->top + to->bottom };
	if (!m->w->band) {
		listDraw(m, v, to, &clip, 0);
		return;
	}
	unsigned const bands = (unsigned) (m->down + 1) >> m->bandShift;
	for (int y = v->top + to->top; y < v->top + to->bottom; y = clip.bottom) {
		int const along = (y + v->y - m->w->first) & m->down;
		clip.top = y;
		clip.bottom = y + m->w->band - (along & (m->w->band - 1));
		clip.bottom = clip.bottom > v->top + to->bottom ? v->top + to->bottom : clip.bottom;
		listDraw(m, v, to, &clip, v->bands[bands ? (unsigned) along >> m->bandShift & (bands - 1) : 0] >> m->link.shift & m->link.mask);
	}
}

void atariMoStain(uint16_t* line, const uint16_t* objects, int x, int width) {
	enum { START = 4 << ATARI_PRIORITY | 2, END = 4 << ATARI_PRIORITY | 4 };
	bool ends = false;
	for (; x < width; x++) {
		line[x] |= 0x400;
		if (ends && (objects[x] == ATARI_NO_OBJECT || (objects[x] & START) != START)) {
			break;
		}
		ends = objects[x] != ATARI_NO_OBJECT && (objects[x] & END) == END;
	}
}
