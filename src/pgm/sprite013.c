/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/sprite013.cpp (BSD-3-Clause). */

#include "sprite013.h"

#include <string.h>

enum { BLOCKS_MOST = 31, DOTS_MOST = BLOCKS_MOST * 16, WHOLE = 0x100, EACH_CLOCKS = 32, ENTRY = 8 };
enum { TURN = 0x8000, FRACTIONS = 0x3000 };  // bits of registers 0 (across) and 1 (down), and of 5

struct Sprite {
	uint32_t from;            // its first dot in the ROM
	uint16_t looks;           // its color and priority
	int x, y;
	int width, height;        // in the ROM
	int zoomX, zoomY;         // of 256
	bool turnX, turnY;
};

static int place10(int v) {  // ten bits, signed
	return ((v & 0x3FF) ^ 0x200) - 0x200;
}

// Where each of its columns or lines is drawn: which of them is the first that is seen, and how many follow it with that
static unsigned spread(int start, int zoom, int count, int low, int high, bool turned, int16_t* to, int16_t* which) {
	unsigned n = 0;
	int at = start * 256;
	for (int i = 0; i < count && at < high * 256; i++, at += zoom) {
		if (at >= low * 256) {
			to[n] = (int16_t) (at >> 8), which[n++] = (int16_t) (turned ? count - 1 - i : i);
		}
	}
	return n;
}

static void drawOne(uint16_t picture[SPRITE013_HIGH][SPRITE013_WIDE], const struct Sprite013Of* of, const struct Sprite* s) {
	int16_t toX[DOTS_MOST], toY[DOTS_MOST], column[DOTS_MOST], line[DOTS_MOST];
	unsigned const columns = spread(s->x, s->zoomX, s->width, of->left, of->left + of->width, s->turnX, toX, column);
	unsigned const lines = spread(s->y, s->zoomY, s->height, 0, of->height, s->turnY, toY, line);
	bool const whole = s->zoomX == WHOLE;
	for (unsigned l = 0; l < lines; l++) {
		uint8_t row[DOTS_MOST];
		uint32_t const at = (s->from + (uint32_t) (line[l] * s->width)) & of->mask;
		const uint8_t* from = of->dots + at;
		if (at + (uint32_t) s->width > of->size) {
			for (int i = 0; i < s->width; i++) {
				uint32_t const one = (at + (uint32_t) i) & of->mask;
				row[i] = one < of->size ? of->dots[one] : 0;
			}
			from = row;
		}
		uint16_t* const out = picture[toY[l]];
		if (whole && columns) {
			uint16_t* const to = out + toX[0];
			int const step = s->turnX ? -1 : 1;
			const uint8_t* dot = from + column[0];
			for (unsigned i = 0; i < columns; i++, dot += step) {
				to[i] = *dot ? (uint16_t) (s->looks | *dot) : to[i];
			}
			continue;
		}
		for (unsigned i = 0; i < columns; i++) {
			unsigned const dot = from[column[i]];
			if (dot) {
				out[toX[i]] = (uint16_t) (s->looks | dot);
			}
		}
	}
}

void sprite013Draw(uint16_t picture[SPRITE013_HIGH][SPRITE013_WIDE], const struct Sprite013Of* of, const uint16_t* list, const uint16_t* regs) {
	bool const turnX = regs[0] & TURN, turnY = regs[1] & TURN, fractions = regs[5] & FRACTIONS;
	uint32_t clocks = 0;
	for (int y = 0; y < of->height; y++) {
		memset(picture[y] + of->left, 0, (size_t) of->width * sizeof(picture[y][0]));
	}
	for (const uint16_t* e = list; e < list + SPRITE013_LIST; e += ENTRY) {
		clocks += EACH_CLOCKS;
		if (clocks > of->clocks) {
			break;
		}
		unsigned const looks = of->plain ? e[0] : e[2], size = of->plain ? e[4] : e[6];
		struct Sprite s = { .width = (size >> 8 & 31) * 16, .height = (size & 31) * 16, .turnX = looks & 8, .turnY = looks & 4 };
		s.from = ((looks & 3u) << 16 | (of->plain ? e[1] : e[3])) << 8;
		s.looks = (uint16_t) ((looks & 0x30) << 10 | (looks & 0x3F00));
		if (!s.width || !s.height) {
			continue;
		}
		uint32_t const drawing = (uint32_t) (s.width * s.height);
		int width, height;  // as it is drawn
		if (of->plain) {
			s.zoomX = s.zoomY = WHOLE;
			width = s.width, height = s.height;
			s.x = e[2], s.y = e[3];
		} else {
			clocks += drawing;
			if (clocks > of->clocks) {
				break;
			}
			s.zoomX = e[4], s.zoomY = e[5];
			int const wide = s.width * s.zoomX, high = s.height * s.zoomY;
			width = wide / 256, height = high / 256;
			// Places are whole numbers, or have six bits after the point.
			int x = fractions ? e[0] << 2 : (e[0] & 0x3FF) << 8, y = fractions ? e[1] << 2 : (e[1] & 0x3FF) << 8;
			x -= width <= 1 ? 0x80 : 0, y -= height <= 1 ? 0x80 : 0;
			if (fractions) {
				x += s.turnX && s.zoomX != WHOLE ? (s.width << 8) - wide - 0x80 : 0, y += s.turnY && s.zoomY != WHOLE ? (s.height << 8) - high - 0x80 : 0;
				s.x = x >> 8, s.y = y >> 8;
			} else {
				s.x = (x >> 8) + (s.turnX && s.zoomX != WHOLE ? s.width - width : 0), s.y = (y >> 8) + (s.turnY && s.zoomY != WHOLE ? s.height - height : 0);
			}
		}
		s.x = place10(s.x), s.y = place10(s.y + of->y);
		if (s.x + width <= 0 || s.x >= of->wide || s.y + height <= 0 || s.y >= of->high) {
			continue;
		}
		if (of->plain) {
			clocks += drawing;
			if (clocks > of->clocks) {
				break;
			}
		}
		if (turnX) {
			s.x = of->wide - s.x - width, s.turnX ^= 1;
		}
		if (turnY) {
			s.y = of->high - s.y - height, s.turnY ^= 1;
		}
		drawOne(picture, of, &s);
	}
}
