/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's itech/itech32_v.cpp (BSD-3-Clause). */

#include "it42.h"
#include "../board.h"
#include "../simd.h"

#include <string.h>

enum { CLEAR = 0xFF };                                       // a dot that isn't there
enum { TRANSPARENT = 0x0001, X_FLIP = 0x0002, Y_FLIP = 0x0004, SCALED = 0x0008, RISES = 0x0010, SLANTS_BACK = 0x0020, CUT = 0x0400, BY_DOTS = 0x8000 };
enum { ONE = 0x100 };                                        // steps are in 256ths
enum { MOST = 0x10000 };                                     // dots a row, whatever a program says

struct Cut { int left, right, top, bottom; };                // in 256ths

void it42Power(struct It42* v, const struct It42Wiring* w) {
	memset(v, 0, sizeof(*v));
	for (unsigned i = 0; i < IT42_WIDTH * (IT42_ROWS + 1); i++) {
		v->plane[0][i] = v->plane[1][i] = CLEAR;
	}
	v->enabled[0] = 1, v->enabled[1] = w->planes > 1;
}

static uint32_t placeOf(const struct It42Wiring* w, int x, int y) {
	return (uint32_t) (y & (w->rows - 1)) * IT42_WIDTH + (uint32_t) (x & (IT42_WIDTH - 1));
}

static int heightOf(const struct It42* v) {
	return (v->registers[IT42_HEIGHT] >> 1 & 0x100) | (v->registers[IT42_HEIGHT] & 0xFF);
}

static uint32_t sourceOf(const struct It42* v, const struct It42Wiring* w) {
	return (v->bank | (v->registers[IT42_FROM_HIGH] & 0xFFu) << 16 | v->registers[IT42_FROM]) % w->size;
}

static struct Cut cutOf(const struct It42* v) {
	const uint16_t* const r = v->registers;
	return r[IT42_FLAGS] & CUT ? (struct Cut) { r[IT42_LEFT] << 8, r[IT42_RIGHT] << 8, r[IT42_TOP] << 8, r[IT42_BOTTOM] << 8 }
		: (struct Cut) { 0, 0xFFF << 8, 0, 0xFFF << 8 };
}

// Dots side by side, eight at once: from `to` on, or to the left from there. Those that are `clear` (-1 for none) are left out
static void put(uint16_t* to, const uint8_t* from, int count, bool leftward, int clear, uint16_t color) {
	for (; count >= 8; count -= 8, from += 8) {
		Dots dots = dotsTurned(from, leftward);
		uint16_t* const at = leftward ? to - 7 : to;
		if (clear >= 0) {
			dots = dotsPick((Dots) (dots == CLEAR), dotsLoad(at), dots | color);
		} else {
			dots |= color;
		}
		dotsStore(at, dots);
		to += leftward ? -8 : 8;
	}
	for (; count > 0; count--, from++, to += leftward ? -1 : 1) {
		if (*from != clear) {
			*to = (uint16_t) (*from | color);
		}
	}
}

static void fill(uint16_t* to, int count, uint16_t dot) {
	Dots const eight = (Dots) { 0 } + dot;
	for (; count >= 8; count -= 8, to += 8) {
		dotsStore(to, eight);
	}
	while (count-- > 0) {
		*to++ = dot;
	}
}

static int least(int a, int b) {
	return a < b ? a : b;
}

// --- Plain pictures ---

static void drawPlain(struct It42* v, const struct It42Wiring* w, unsigned plane) {
	const uint16_t* const r = v->registers;
	uint16_t* const to = v->plane[plane];
	uint16_t const flags = r[IT42_FLAGS], color = v->color[plane];
	uint32_t const base = sourceOf(v, w), all = (uint32_t) w->rows * IT42_WIDTH - 1;
	struct Cut const cut = cutOf(v);
	int const width = r[IT42_ACROSS] << 8, height = heightOf(v) << 8, clear = flags & TRANSPARENT ? CLEAR : -1;
	int const across = r[IT42_FROM_ACROSS], down = r[IT42_FROM_DOWN], counted = flags & BY_DOTS ? ONE : across;
	int const right = flags & SCALED ? r[IT42_TO_ACROSS] : ONE, stepX = flags & X_FLIP ? -right : right;
	int const stepY = flags & Y_FLIP ? -r[IT42_TO_DOWN] : r[IT42_TO_DOWN], slope = flags & RISES ? -r[IT42_SLOPE] : r[IT42_SLOPE];
	int sy = (r[IT42_Y] & 0xFFF) << 8, begin = (r[IT42_X] & 0xFFF) << 8;
	for (int y = 0; y < height && down; y += down, sy += stepY) {
		uint32_t const row = (uint32_t) (((uint64_t) base + (uint32_t) (y >> 8) * (uint32_t) (width >> 8)) % w->size);
		int x = 0, gone = 0, sx = begin, most = MOST;
#define NEXT x += across, gone += counted, sx += stepX, most--
#define PUT(at) do { \
			uint32_t const from = row + (uint32_t) (x >> 8); \
			int const dot = w->pictures[from < w->size ? from : from % w->size]; \
			if (dot != clear) { \
				to[at] = (uint16_t) (dot | color); \
			} \
		} while (0)
		if (r[IT42_SLOPE]) {
			for (int ty = sy; gone < width && sx < cut.right && most; ty += slope) {
				if (sx >= cut.left && sx <= cut.right && ty >= cut.top && ty <= cut.bottom) {
					PUT(placeOf(w, sx >> 8, ty >> 8));
				}
				NEXT;
			}
		} else if (sy >= cut.top && sy < cut.bottom) {
			while (gone < width && most && (stepX > 0 ? sx < cut.left : sx >= cut.right)) {
				NEXT;
			}
			uint32_t const place = placeOf(w, sx >> 8, sy >> 8) - (uint32_t) (sx >> 8);
			if (across == ONE && (stepX == ONE || stepX == -ONE)) {      // as large as it is
				bool const leftward = stepX < 0;
				int const inside = leftward ? sx >= cut.left ? ((sx - cut.left) >> 8) + 1 : 0 : (cut.right - sx + ONE - 1) >> 8;
				int const count = least(least((width - gone) >> 8, most), inside);
				uint32_t const at = (place + (uint32_t) (sx >> 8)) & all, from = row + (uint32_t) (x >> 8);
				if (count > 0 && (uint64_t) from + (uint32_t) count <= w->size && (leftward ? at + 1 >= (uint32_t) count : at + (uint32_t) count <= all + 1)) {
					put(to + at, w->pictures + from, count, leftward, clear, color);
					gone = width;
				}
			}
			while (gone < width && most && (stepX > 0 ? sx < cut.right : sx >= cut.left)) {
				PUT((place + (uint32_t) (sx >> 8)) & all);
				NEXT;
			}
		}
#undef PUT
#undef NEXT
		begin += flags & SLANTS_BACK ? r[IT42_SLANT] : -r[IT42_SLANT];
	}
}

// --- Packed pictures ---

struct Run {
	const uint8_t* data;
	uint32_t size, at;
	int count, same;                                         // how many dots are left, and which one they all are; -1 if each is there
};

static uint8_t taken(struct Run* s) {
	uint8_t const data = s->data[s->at];
	s->at = s->at + 1 < s->size ? s->at + 1 : 0;
	return data;
}

static int bite(struct Run* s, int most) {
	if (!s->count) {
		uint8_t const head = taken(s);
		s->same = head & 0x80 ? -1 : taken(s);
		s->count = head & 0x7F;
	}
	int const now = most > s->count ? s->count : most;
	s->count -= now;
	return now;
}

static void pass(struct Run* s, int dots) {
	while (dots > 0) {
		int const now = bite(s, dots);
		dots -= now;
		s->at = s->same < 0 ? (s->at + (uint32_t) now) % s->size : s->at;
	}
}

static void drawPacked(struct It42* v, const struct It42Wiring* w, unsigned plane) {
	const uint16_t* const r = v->registers;
	uint16_t* const to = v->plane[plane];
	uint16_t const flags = r[IT42_FLAGS], color = v->color[plane];
	uint32_t const all = (uint32_t) w->rows * IT42_WIDTH - 1;
	struct Cut const cut = cutOf(v);
	struct Run run = { w->pictures, w->size, sourceOf(v, w), 0, 0 };
	int const clear = flags & TRANSPARENT ? CLEAR : -1, height = heightOf(v), stepY = flags & Y_FLIP ? -r[IT42_TO_DOWN] : r[IT42_TO_DOWN];
	int const x = r[IT42_X] & 0xFFF;
	int width = r[IT42_ACROSS], sy = (r[IT42_Y] & 0xFFF) << 8;
	if (((flags & SCALED) && r[IT42_TO_ACROSS] != ONE) || r[IT42_SLANT]) {
		int const right = flags & SCALED ? r[IT42_TO_ACROSS] : ONE, stepX = flags & X_FLIP ? -right : right;
		int begin = x << 8;
		for (int y = 0; y < height; y++, sy += stepY) {
			if (sy < cut.top || sy >= cut.bottom) {
				pass(&run, width);
				continue;                                    // (and isn't slanted)
			}
			uint32_t const place = placeOf(w, cut.left >> 8, sy >> 8) - (uint32_t) (cut.left >> 8);
			int sx = begin;
			for (int left = width; left > 0;) {
				int now = bite(&run, left);
				left -= now;
				for (; now--; sx += stepX) {
					int const dot = run.same < 0 ? taken(&run) : run.same;
					if (dot != clear && sx >= cut.left && sx < cut.right) {
						to[(place + (uint32_t) (sx >> 8)) & all] = (uint16_t) (color | dot);
					}
				}
			}
			begin += flags & SLANTS_BACK ? r[IT42_SLANT] : -r[IT42_SLANT];
		}
		return;
	}
	bool const turned = flags & X_FLIP;
	int before = turned ? x - (cut.right >> 8) : (cut.left >> 8) - x, after = turned ? (cut.left >> 8) - (x - width) : x + width - (cut.right >> 8);
	before = before < 0 ? 0 : before, after = after < 0 ? 0 : after;
	width -= before + after;
	for (int y = 0; y < height; y++, sy += stepY) {
		if (sy < cut.top || sy >= cut.bottom) {
			pass(&run, width + before + after);
			continue;
		}
		uint32_t place = placeOf(w, turned ? x - before : x + before, sy >> 8);
		pass(&run, before);
		for (int left = width; left > 0;) {
			int now = bite(&run, left);
			left -= now;
			uint32_t const at = place & all;
			if (turned ? at + 1 >= (uint32_t) now : at + (uint32_t) now <= all + 1) {
				if (run.same >= 0) {
					if (run.same != clear) {
						fill(to + at - (turned && now ? now - 1 : 0), now, (uint16_t) (color | run.same));
					}
					place += turned ? 0u - (uint32_t) now : (uint32_t) now;
					continue;
				}
				if ((uint64_t) run.at + (uint32_t) now <= run.size) {
					put(to + at, run.data + run.at, now, turned, clear, color);
					run.at = run.at + (uint32_t) now < run.size ? run.at + (uint32_t) now : 0;
					place += turned ? 0u - (uint32_t) now : (uint32_t) now;
					continue;
				}
			}
			while (now--) {
				int const dot = run.same < 0 ? taken(&run) : run.same;
				if (dot != clear) {
					to[place & all] = (uint16_t) (color | dot);
				}
				place += turned ? ~0u : 1u;
			}
		}
		pass(&run, after);
	}
}

// --- The commands ---

static void copyRows(struct It42* v, const struct It42Wiring* w, unsigned plane) {  // the first one into the others, through the memories' shift registers
	const uint16_t* const r = v->registers;
	int const x = r[IT42_X] & 0xFFF, height = heightOf(v), way = r[IT42_FLAGS] & Y_FLIP ? -1 : 1;
	int y = r[IT42_Y] & 0xFFF;
	const uint16_t* const from = v->plane[plane] + placeOf(w, x, y);
	for (int n = 1; n < height; n++) {
		y += way;
		memmove(v->plane[plane] + placeOf(w, x, y), from, IT42_WIDTH * sizeof(*from));
	}
}

static void command(struct It42* v, const struct It42Wiring* w) {
	uint16_t* const r = v->registers;
	for (unsigned plane = 0; plane < 2; plane++) {
		if (v->enabled[plane]) {
			switch (r[IT42_COMMAND]) {
			case 1: drawPlain(v, w, plane); break;
			case 2: drawPacked(v, w, plane); break;
			case 6: copyRows(v, w, plane); break;
			default: break;
			}
		}
	}
	if (r[IT42_COMMAND] == 3) {
		v->left = r[IT42_ACROSS], v->rows = (uint16_t) heightOf(v), v->x = r[IT42_X] & 0xFFF, v->y = r[IT42_Y] & 0xFFF;
	}
	r[IT42_ACKNOWLEDGE] |= IT42_ASKS_DONE;                   // (how long it takes nobody knows: it is done at once, as in MAME)
}

static void dotWrite(struct It42* v, const struct It42Wiring* w, uint16_t data) {
	uint16_t* const r = v->registers;
	if (r[IT42_COMMAND] != 3 || !v->rows) {
		return;
	}
	uint32_t const at = placeOf(w, v->x, v->y);
	for (unsigned plane = 0; plane < 2; plane++) {
		if (v->enabled[plane]) {
			r[IT42_DATA] = v->plane[plane][at];
			v->plane[plane][at] = (uint16_t) ((data & 0xFF) | v->color[plane]);
		}
	}
	if (--v->left) {
		v->x++;
	} else if (--v->rows) {
		v->x = r[IT42_X], v->left = r[IT42_ACROSS], v->y++;
	}
}

uint16_t it42Read(const struct It42* v, unsigned at) {
	at &= IT42_REGISTERS - 1;
	return at == IT42_STATUS ? (uint16_t) ((v->registers[0] & ~8) | 5) : at == IT42_FLAGS ? 0xEF : v->registers[at];
}

void it42Write(struct It42* v, const struct It42Wiring* w, unsigned at, uint16_t data, uint16_t mask) {
	at &= IT42_REGISTERS - 1;
	uint16_t* const r = v->registers;
	uint16_t const was = r[at];
	r[at] = (uint16_t) ((was & ~mask) | (data & mask));
	switch (at) {
	case IT42_ACKNOWLEDGE: r[at] = (uint16_t) (was & ~data); break;
	case IT42_DATA: dotWrite(v, w, data); break;
	case IT42_COMMAND: command(v, w); break;
	default: break;
	}
}

bool it42Shaped(const struct It42* v) {
	const uint16_t* const r = v->registers;
	return r[IT42_DOTS] && r[IT42_LINES] && r[IT42_BLANK] != r[IT42_BLANK_END] && r[IT42_ACROSS_BLANK] != r[IT42_ACROSS_BLANK_END] && r[IT42_ACROSS_BLANK] < r[IT42_DOTS]
		&& r[IT42_ACROSS_BLANK_END] < r[IT42_DOTS] && r[IT42_BLANK] < r[IT42_LINES] && r[IT42_BLANK_END] < r[IT42_LINES];
}

// --- The picture ---

void it42Line(const struct It42* v, const struct It42Wiring* w, unsigned line, uint16_t* dots, unsigned width) {
	const uint16_t* const r = v->registers;
	uint32_t const first = placeOf(w, r[IT42_SHOW_X], r[IT42_SHOW_Y] + (int) line);
	uint32_t const second = placeOf(w, r[IT42_SHOW_X_2] + r[IT42_SCROLL_X_2], r[IT42_SHOW_Y_2] + r[IT42_SCROLL_Y_2] + (int) line);
	bool const two = w->planes > 1;
	for (unsigned x = 0, count; x < width; x += count) {
		uint32_t a = first + x, b = second + x;
		count = width - x;
		if (!arcMameLike) {                                  // (MAME goes on in the next row where a row ends)
			a = (first & ~(IT42_WIDTH - 1u)) | (a & (IT42_WIDTH - 1)), b = (second & ~(IT42_WIDTH - 1u)) | (b & (IT42_WIDTH - 1));
			unsigned const ends = IT42_WIDTH - (((a & (IT42_WIDTH - 1)) > (b & (IT42_WIDTH - 1)) ? a : b) & (IT42_WIDTH - 1));
			count = count < ends ? count : ends;
		}
		const uint16_t *const front = v->plane[0] + a, *const back = v->plane[1] + b;
		if (!two) {
			memcpy(dots + x, front, count * sizeof(*dots));
			continue;
		}
		unsigned i = 0;
		for (; i + 8 <= count; i += 8) {
			Dots const one = dotsLoad(front + i);
			dotsStore(dots + x + i, dotsPick((Dots) ((one & CLEAR) == CLEAR), dotsLoad(back + i), one));
		}
		for (; i < count; i++) {
			dots[x + i] = (front[i] & CLEAR) == CLEAR ? back[i] : front[i];
		}
	}
}

void it42Loaded(struct It42* v) {
	v->enabled[0] &= 1, v->enabled[1] &= 1;
}
