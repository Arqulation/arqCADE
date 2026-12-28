/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas32_v.cpp (BSD-3-Clause). */

#include "s32video.h"
#include "../simd.h"
#include "../strips.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef __aarch64__
#include <arm_neon.h>
#endif

enum { TEXT, ZOOM0, ZOOM1, ROWS2, ROWS3, DOTS, SPRITES, BACKGROUND, LAYERS };
enum { RECTS = 5, WRAP = 1024 };

#define REG(address) (v->ram[(address) / 2])

static inline int signedBits(unsigned value, unsigned bits) {
	unsigned const top = 1u << (bits - 1);
	return (int) ((value & (2 * top - 1)) ^ top) - (int) top;
}

// --- Loading and registers ---

bool s32Tiles(struct S32Graphics* g, const uint8_t* data, uint32_t size) {
	static const uint8_t across[16] = { 0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15 };  // which half byte each dot is
	g->tileCount = size / 128;
	g->tiles = g->tileCount ? malloc((size_t) g->tileCount * 256) : NULL;
	if (!g->tiles) {
		return false;
	}
	for (size_t row = 0; row < (size_t) g->tileCount * 16; row++) {
		for (unsigned x = 0; x < 16; x++) {
			uint8_t const both = data[row * 8 + across[x] / 2];
			g->tiles[row * 16 + x] = across[x] & 1 ? both & 15 : both >> 4;
		}
	}
	return true;
}

void s32VideoPower(struct S32Video* v, unsigned screens) {
	memset(v, 0, s32VideoSize(screens));
	REG(0x1FF00) = 0x8000;
	memset(v->mixer, 0xFF, sizeof(v->mixer));
}

void s32VideoLoaded(struct S32Video* v) {
	v->front &= 1;
	v->wait &= 1;
}

uint8_t s32ControlRead(const struct S32Video* v, unsigned n) {
	switch (n & 7) {
	case 0: return (uint8_t) (0xFC | !v->front);
	case 1: return 0xFC | 1;  // drawn in time
	case 6: return (uint8_t) (0xFC | (v->latched[6] & 1));
	case 7: return 0xFC;
	default: return (uint8_t) (0xFC | v->latched[n & 7]);
	}
}

// --- Sprites ---

struct Rect {
	int left, right, top, bottom;  // all inside it
};

static inline uint32_t word32(const uint8_t* p) {
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

// One dot of a sprite. The first and the last of a word may be the "nothing" of an unmarked sprite; the others only 0.
struct Pen {
	uint16_t table[16];  // the colors, for one that brings its own
	uint16_t color, seeThrough;
	bool indirect, shadow, deep;
};
static int larger(int a, int b) {
	return a > b ? a : b;
}

static int smaller(int a, int b) {
	return a < b ? a : b;
}

// How many entries of the list it takes besides its own
// --- A sprite's rows of 4-bit dots ---

enum { EIGHT = 8, ROW = 1024 + 2 * EIGHT };
struct Dots16 {                  // what each of the 16 dots gives
	uint16_t colors[16];
	uint8_t inner[16], outer[16];  // FF for one that is seen: of a longword's inner six, and of its first and last
};
struct Row {
	uint16_t dots[ROW], seen[ROW];  // seen: FFFF or 0
};

static void eightDecode(uint32_t word, const struct Dots16* t, uint16_t* dots, uint16_t* seen) {  // (the first is the word's highest)
#ifdef __aarch64__
	static const uint8_t ends[8] = { 0xFF, 0, 0, 0, 0, 0, 0, 0xFF };
	uint8x8_t const pairs = vrev32_u8(vreinterpret_u8_u32(vdup_n_u32(word)));
	uint8x8_t const which = vzip1_u8(vshr_n_u8(pairs, 4), vand_u8(pairs, vdup_n_u8(15)));
	uint8x16x2_t const colors = vld2q_u8((const uint8_t*) t->colors);
	uint8x8_t const shown = vbsl_u8(vld1_u8(ends), vqtbl1_u8(vld1q_u8(t->outer), which), vqtbl1_u8(vld1q_u8(t->inner), which));
	uint8x8x2_t const color = { { vqtbl1_u8(colors.val[0], which), vqtbl1_u8(colors.val[1], which) } };
	vst2_u8((uint8_t*) dots, color);
	vst1q_u16(seen, vreinterpretq_u16_s16(vmovl_s8(vreinterpret_s8_u8(shown))));
#else
	for (unsigned i = 0; i < EIGHT; i++) {
		unsigned const dot = word >> (28 - 4 * i) & 15;
		dots[i] = t->colors[dot];
		seen[i] = (uint16_t) ((i == 0 || i == EIGHT - 1 ? t->outer[dot] : t->inner[dot]) * 0x101);
	}
#endif
}

// The same for a longword of four dots with 8 bits each
static inline void fourDecode(uint32_t word, const struct Pen* p, unsigned nothing, uint16_t* dots, uint16_t* seen) {
	for (unsigned i = 0; i < 4; i++) {
		unsigned const dot = word >> (24 - 8 * i) & 0xFF;
		uint16_t const color = p->indirect ? (uint16_t) (p->table[dot >> 4] | (dot & 15)) : (uint16_t) (p->color | dot);
		bool const shown = p->indirect ? (color & p->seeThrough) != p->seeThrough : dot != 0;
		dots[i] = color;
		seen[i] = shown & (dot != (i == 0 || i == 3 ? nothing : 0)) ? 0xFFFF : 0;
	}
}

// Dots `at` to end-1 of a sized row: from says which of the stored row's each of them is, and never goes back
static void rowSized(struct Row* sized, const struct Row* row, const int16_t* from, int at, int end) {
	int k = at;
#ifdef __aarch64__
	while (k + EIGHT <= end) {
		int const base = from[k];
		if (from[k + EIGHT - 1] - base >= 2 * EIGHT) {      // (made less than half as wide)
			for (int const next = k + EIGHT; k < next; k++) {
				sized->dots[k] = row->dots[from[k]], sized->seen[k] = row->seen[from[k]];
			}
			continue;
		}
		uint16x8_t const which = vreinterpretq_u16_s16(vsubq_s16(vld1q_s16(from + k), vdupq_n_s16((int16_t) base)));
		uint8x16_t const bytes = vreinterpretq_u8_u16(vmlaq_n_u16(vdupq_n_u16(0x0100), which, 0x0202));  // both of each dot
		const uint8_t *const dots = (const uint8_t*) (row->dots + base), *const seen = (const uint8_t*) (row->seen + base);
		vst1q_u16(sized->dots + k, vreinterpretq_u16_u8(vqtbl2q_u8((uint8x16x2_t) { { vld1q_u8(dots), vld1q_u8(dots + 16) } }, bytes)));
		vst1q_u16(sized->seen + k, vreinterpretq_u16_u8(vqtbl2q_u8((uint8x16x2_t) { { vld1q_u8(seen), vld1q_u8(seen + 16) } }, bytes)));
		k += EIGHT;
	}
#endif
	for (; k < end; k++) {
		sized->dots[k] = row->dots[from[k]], sized->seen[k] = row->seen[from[k]];
	}
}

// count dots of a row onto a line, to the right from to on or to the left
static void rowPlace(uint16_t* to, const uint16_t* dots, const uint16_t* seen, int count, bool left, bool shadow) {
	int i = 0;
	for (; i + EIGHT <= count; i += EIGHT) {
		uint16_t* const at = left ? to - i - (EIGHT - 1) : to + i;
		Dots const mask = left ? dotsReversed(dotsLoad(seen + i)) : dotsLoad(seen + i), old = dotsLoad(at);
		dotsStore(at, dotsPick(mask, shadow ? old & 0x7FFF : left ? dotsReversed(dotsLoad(dots + i)) : dotsLoad(dots + i), old));
	}
	for (; i < count; i++) {
		uint16_t* const at = left ? to - i : to + i;
		*at = seen[i] ? shadow ? *at & 0x7FFF : dots[i] : *at;
	}
}

static unsigned sprite(struct S32Video* v, const struct S32Graphics* g, const uint16_t* data, const int offset[2], const struct Rect* in, const struct Rect* out) {
	static const uint16_t masks[4][4] = {
		{ 0x7FFF, 0x3FFF, 0x1FFF, 0x0FFF }, { 0x3FFF, 0x1FFF, 0x0FFF, 0x07FF }, { 0x3FFF, 0x1FFF, 0x0FFF, 0x07FF }, { 0x1FFF, 0x0FFF, 0x07FF, 0x03FF },
	};
	unsigned const how = data[0];
	bool const indirect = how & 0x2000, inside = how & 0x1000, fromRam = how & 0x400, deep = how & 0x200;
	unsigned const more = indirect && inside ? 2 : 0;
	unsigned const nothing = how & 0x100 ? 0 : deep ? 0xFF : 0x0F;
	int const sourceHeight = data[1] >> 8, sourceWidth = deep ? data[1] & 0x3F : data[1] >> 1 & 0x3F;
	int const height = data[2] & 0x3FF, width = data[3] & 0x3FF;
	if (!sourceWidth || !sourceHeight || !width || !height) {
		return more;
	}
	bool const second = g->multi && (data[3] & 0x800);
	uint16_t (*const buffer)[S32_WIDTH] = v->dots[second][!v->front];
	struct Pen pen = { .indirect = indirect, .shadow = (how & 0x800) && (v->latched[5] & 1), .deep = deep };
	pen.color = (uint16_t) (0x8000 | (data[7] & (deep ? 0x7F00 : 0x7FF0)));
	pen.seeThrough = (uint16_t) (masks[v->latched[4] & 3][v->latched[5] & 3] & (deep ? 0xFFF0 : 0xFFFF));
	if (indirect) {
		const uint16_t* const table = inside ? &data[8] : &v->sprites[8 * (data[7] & 0x1FFF)];
		uint16_t const mark = v->latched[5] & 1 ? 0x8000 : 0;
		for (unsigned i = 0; i < 16; i++) {
			unsigned const n = (unsigned) (table - v->sprites) + i;  // (one at the RAM's end goes on at its start)
			pen.table[i] = (uint16_t) ((v->sprites[n & 0xFFFF] & (deep ? 0xFFF0 : 0xFFFF)) | mark);
		}
	}
	unsigned bank = g->multi ? (data[3] >> 13 & 1) | (data[3] >> 14 & 2) : (data[3] >> 11 & 1) | (data[3] >> 13 & 2);
	const uint8_t* source = (const uint8_t*) v->sprites;
	uint32_t mask = sizeof(v->sprites) / 4 - 1;
	if (!fromRam) {
		if (!g->spriteBanks) {
			return more;
		}
		source = g->sprites + ((size_t) (bank % g->spriteBanks) << 22);
		mask = 0xFFFFF;
	}
	uint32_t address = data[6] | (uint32_t) (data[2] & 0xF000) << 4;
	int const across = (((deep ? 4 : 8) * sourceWidth) << 16) / width, down = (sourceHeight << 16) / height;

	int x0 = signedBits(data[5], 12) + (how & 0x10 ? offset[0] : 0), y0 = signedBits(data[4], 12) + (how & 0x20 ? offset[1] : 0);
	unsigned const placeX = how & 3, placeY = how >> 2 & 3;
	x0 -= placeX == 1 ? width - 1 : placeX == 2 ? 0 : (width - 1) / 2;
	y0 -= placeY == 1 ? height - 1 : placeY == 2 ? 0 : (height - 1) / 2;
	int const stepX = how & 0x40 ? -1 : 1, stepY = how & 0x80 ? -1 : 1;
	x0 += stepX < 0 ? width - 1 : 0;
	y0 += stepY < 0 ? height - 1 : 0;
	int endX = x0 + stepX * width;
	int const endY = y0 + stepY * height;
	if (stepX > 0 && endX > in->right) {
		endX = in->right + 1;
		if (x0 >= endX) {
			return more;
		}
	}
	if (stepX < 0 && endX < in->left) {
		endX = in->left - 1;
		if (x0 <= endX) {
			return more;
		}
	}

	// Where each of its columns begins, counted in dots from x0 on: the same on all lines
	unsigned const dots = deep ? 4 : 8, bits = deep ? 8 : 4, last = (1u << bits) - 1;
	int const count = (endX - x0) * stepX;
	int16_t begin[1024 + 8], from[ROW];  // from: which of the row's dots each of the line's is
	unsigned columns = 0;
	for (int k = 0, past = 0; k < count && columns < 1024; past -= 0x10000) {
		begin[columns++] = (int16_t) k;
		for (; past < 0x10000 && k < count; k++) {
			from[k] = (int16_t) (columns - 1), past += across;
		}
	}
	for (unsigned i = 0; i < 8; i++) {
		begin[columns + i] = (int16_t) count;
	}
	int const low = larger(stepX > 0 ? in->left - x0 : x0 - in->right, 0), high = smaller(stepX > 0 ? in->right - x0 + 1 : x0 - in->left + 1, count);
	bool const clear = !indirect || !nothing;   // eight dots of 0 are nothing at all
	uint16_t colors[16];
	uint8_t shown[16] = { 0 };
	for (unsigned dot = 0; dot < 16 && !deep; dot++) {
		colors[dot] = indirect ? pen.table[dot] : (uint16_t) (pen.color | dot);
		shown[dot] = indirect ? (pen.table[dot] & pen.seeThrough) != pen.seeThrough : dot != 0;
	}
	struct Dots16 table;
	bool const same = across == 0x10000;
	if (!deep) {
		for (unsigned dot = 0; dot < 16; dot++) {
			table.colors[dot] = colors[dot];
			table.inner[dot] = shown[dot] && dot ? 0xFF : 0, table.outer[dot] = shown[dot] && dot != nothing ? 0xFF : 0;
		}
	}
	struct Row row, scaled;         // the last line's, which an enlarged sprite has again
	uint32_t rowAt = 0;
	bool rowKept = false;
	int seenFrom = 0, seenTo = 0;   // (of the line's dots)
	int part = 0;
	for (int y = y0; y != endY && (stepY > 0 ? y <= in->bottom : y >= in->top); y += stepY) {
		if (y >= in->top && y <= in->bottom) {
			bool const hole = y >= out->top && y <= out->bottom;
			uint16_t* const line = buffer[y];
			uint32_t at = address;
			if (!rowKept || rowAt != address) {
				rowKept = true, rowAt = address;
				seenFrom = INT_MAX, seenTo = 0;
				for (unsigned n = 0; n < columns && begin[n] < high; n += dots, at++) {
					if (begin[n + dots] <= low && !nothing) {
						continue;
					}
					uint32_t const word = word32(source + 4 * (size_t) (at & mask));
					if (!word && clear) {
						memset(row.seen + n, 0, dots * sizeof(row.seen[0]));
					} else {
						if (deep) {
							fourDecode(word, &pen, nothing, row.dots + n, row.seen + n);
						} else {
							eightDecode(word, &table, row.dots + n, row.seen + n);
						}
						seenFrom = smaller(seenFrom, begin[n]), seenTo = begin[n + dots];
					}
					if (nothing && (word & last) == nothing) {
						break;  // the last dot says that the line ends here
					}
				}
				seenFrom = larger(seenFrom, low), seenTo = smaller(seenTo, high);
				if (!same && seenFrom < seenTo) {
					rowSized(&scaled, &row, from, seenFrom, seenTo);
				}
			}
			const struct Row* const seen = same ? &row : &scaled;
			// The hole's part of it is left out
			int holeFrom = seenTo, holeTo = seenTo;
			if (hole && seenFrom < seenTo) {
				holeFrom = larger(stepX > 0 ? out->left - x0 : x0 - out->right, seenFrom), holeTo = smaller(stepX > 0 ? out->right - x0 + 1 : x0 - out->left + 1, seenTo);
				if (holeFrom >= holeTo) {
					holeFrom = holeTo = seenTo;
				}
			}
			if (seenFrom < holeFrom) {
				rowPlace(&line[x0 + stepX * seenFrom], seen->dots + seenFrom, seen->seen + seenFrom, holeFrom - seenFrom, stepX < 0, pen.shadow);
			}
			if (holeTo < seenTo) {
				rowPlace(&line[x0 + stepX * holeTo], seen->dots + holeTo, seen->seen + holeTo, seenTo - holeTo, stepX < 0, pen.shadow);
			}
		}
		part += down;
		address += (uint32_t) (sourceWidth * (part >> 16));
		part &= 0xFFFF;
	}
	return more;
}

static void drawList(struct S32Video* v, const struct S32Graphics* g) {
	struct Rect const all = { 0, v->latched[6] & 1 ? S32_WIDTH - 1 : S32_NARROW - 1, 0, S32_HEIGHT - 1 };
	struct Rect in = all, out = { 0, -1, 0, -1 };
	int offset[2] = { 0, 0 };
	unsigned n = 0;
	for (unsigned count = 0; count < sizeof(v->sprites) / 16; count++) {
		const uint16_t* const s = &v->sprites[8 * (n & 0x1FFF)];
		switch (s[0] >> 14) {
		case 0:
			n += 1 + sprite(v, g, s, offset, &in, &out);
			break;
		case 1:
			if (s[0] & 0x1000) {
				in.top = larger(signedBits(s[0], 12), all.top), in.bottom = smaller(signedBits(s[1], 12), all.bottom);
				in.left = larger(signedBits(s[2], 12), all.left), in.right = smaller(signedBits(s[3], 12), all.right);
			}
			if (s[0] & 0x2000) {
				out.top = signedBits(s[4], 12), out.bottom = signedBits(s[5], 12);
				out.left = signedBits(s[6], 12), out.right = signedBits(s[7], 12);
			}
			n++;
			break;
		case 2:
			if (s[0] & 0x2000) {
				offset[1] = signedBits(s[1], 12), offset[0] = signedBits(s[2], 12);
			}
			n = s[0] & 0x1FFF;
			break;
		default:
			return;
		}
	}
}

void s32Sprites(struct S32Video* v, const struct S32Graphics* g) {
	if (!(v->control[3] & 2)) {  // by itself, every picture or every other one
		if (!v->wait) {
			v->control[0] = 3;
			v->wait = v->control[3] & 1;
		} else {
			v->wait--;
		}
	}
	if (v->control[0] & 2) {
		for (unsigned i = 0; i < (g->multi ? 2u : 1u); i++) {
			memset(v->dots[i][v->front], 0xFF, sizeof(v->dots[i][0]));
		}
	}
	if (v->control[0] & 1) {
		v->front ^= 1;
		memcpy(v->latched, v->control, sizeof(v->latched));
		drawList(v, g);
	}
	v->control[0] = 0;
}

// --- The layers ---

// Where a layer is to be seen on each line: from the first number to the second, not from there to the third, and so on; or the
// other way round. Which of the rectangles a line crosses says which row of numbers it has.
struct Windows {
	uint8_t row[S32_HEIGHT];
	int16_t edge[1 << RECTS][2 * RECTS + 2];
	bool first;  // whether it is seen from the first number on
};

static void windows(const struct S32Video* v, bool on, bool outside, unsigned mask, int width, struct Windows* w) {
	memset(w->row, 0, sizeof(w->row));
	w->edge[0][0] = 0, w->edge[0][1] = (int16_t) width;
	w->first = true;
	if (!on) {
		return;
	}
	bool const flip = REG(0x1FF00) & 0x200;
	struct Rect r[RECTS];  // (here right and bottom are just outside)
	unsigned order[RECTS];
	for (unsigned i = 0; i < RECTS; i++) {
		int const left = REG(0x1FF60 + i * 8) & 0x1FF, top = REG(0x1FF62 + i * 8) & 0xFF;
		int const right = (REG(0x1FF64 + i * 8) & 0x1FF) + 1, bottom = (REG(0x1FF66 + i * 8) & 0xFF) + 1;
		r[i] = flip ? (struct Rect) { width - right, width - left, S32_HEIGHT - bottom, S32_HEIGHT - top } : (struct Rect) { left, right, top, bottom };
		r[i].left = larger(r[i].left, 0), r[i].top = larger(r[i].top, 0);
		r[i].right = larger(smaller(r[i].right, width), 0), r[i].bottom = smaller(r[i].bottom, S32_HEIGHT);
		order[i] = i;
	}
	for (unsigned i = 0; i < RECTS; i++) {
		for (unsigned k = i + 1; k < RECTS; k++) {
			if (r[order[i]].left > r[order[k]].left) {
				unsigned const n = order[i];
				order[i] = order[k], order[k] = n;
			}
		}
	}
	for (unsigned set = 1; set < 1u << RECTS; set++) {
		if (!(set & mask)) {
			continue;
		}
		int16_t* const edge = w->edge[set];
		unsigned n = 0;
		edge[n++] = 0;
		for (unsigned i = 0; i < RECTS; i++) {
			const struct Rect* const c = &r[order[i]];
			if (!(set >> order[i] & 1)) {
				continue;
			}
			if (n > 1 && c->left <= edge[n - 1]) {
				edge[n - 1] = (int16_t) larger(edge[n - 1], c->right);
			} else {
				edge[n++] = (int16_t) c->left;
				edge[n++] = (int16_t) c->right;
			}
		}
		edge[n] = (int16_t) width;
	}
	for (int y = 0; y < S32_HEIGHT; y++) {
		for (unsigned i = 0; i < RECTS; i++) {
			if ((mask >> i & 1) && y >= r[i].top && y < r[i].bottom) {
				w->row[y] |= (uint8_t) (1u << i);
			}
		}
	}
	w->first = outside;
}

static inline bool hidden(const struct Windows* w, unsigned y, int width) {
	return !w->first && w->edge[w->row[y]][1] >= width;
}

static void cut(const struct Windows* w, unsigned y, int width, uint16_t* line) {
	const int16_t* edge = w->edge[w->row[y]];
	for (bool seen = w->first;; seen = !seen, edge++) {
		int const from = edge[0], to = smaller(edge[1], width);
		if (!seen && to > from) {
			memset(line + from, 0, (size_t) (to - from) * sizeof(*line));
		}
		if (edge[1] >= width) {
			return;
		}
	}
}

struct Layer {
	const uint16_t* page[4];
	uint32_t bank;
	bool flipX, flipY;
	struct Windows windows;
	// The two that grow and shrink, in 2^-20 of a dot
	uint32_t x, y, stepX, stepY;
	// The two that move by lines
	const uint16_t* table;
	int scrollX, scrollY;
	bool rowScroll, rowSelect;
};

static void layerSet(const struct S32Video* v, const struct S32Graphics* g, unsigned n, int width, struct Layer* l) {
	unsigned const mode = REG(0x1FF00);
	for (unsigned i = 0; i < 4; i++) {
		l->page[i] = &v->ram[(uint32_t) (REG(0x1FF40 + 4 * n + (i & 2)) >> (i & 1 ? 8 : 0) & 0x7F) << 9];
	}
	l->bank = (g->multi ? v->bank >> 2 * n & 3 : (v->bank & 1) << 1 | (mode >> 10 & 1)) << 13;
	bool const all = mode & 0x200, own = mode >> n & 1;
	l->flipX = own != all;
	l->flipY = (own && !(mode & 0x100)) != all;
	windows(v, REG(0x1FF02) >> (11 + n) & 1, REG(0x1FF02) >> (6 + n) & 1, REG(0x1FF06) >> 4 * n & 15, width, &l->windows);
	if (n < 2) {
		unsigned sizeX = REG(0x1FF50 + 4 * n) & 0xFFF, sizeY = mode & 0x4000 ? REG(0x1FF52 + 4 * n) & 0xFFF : sizeX;
		sizeX = sizeX < 0x80 ? 0x80 : sizeX, sizeY = sizeY < 0x80 ? 0x80 : sizeY;
		l->stepX = (0x200u << 20) / sizeX, l->stepY = (0x200u << 20) / sizeY;
		l->x = (uint32_t) (REG(0x1FF12 + 8 * n) & 0x3FF) << 20;
		l->x += (uint32_t) (REG(0x1FF10 + 8 * n) & 0xFF00) << 4;
		l->y = (uint32_t) (REG(0x1FF16 + 8 * n) & 0x1FF) << 20;
		l->y += (uint32_t) (REG(0x1FF14 + 8 * n) & 0xFE00) << 4;
		// (The middle has a bit more when the size isn't the tiles' own, which MAME notes nobody has measured.)
		l->x -= (uint32_t) signedBits(REG(0x1FF30 + 4 * n), sizeX != 0x200 ? 10 : 9) * l->stepX;
		l->y -= (uint32_t) signedBits(REG(0x1FF32 + 4 * n), sizeY != 0x200 ? 10 : 9) * l->stepY;
		if (l->flipY) {
			l->y += (S32_HEIGHT - 1) * l->stepY, l->stepY = 0 - l->stepY;
		}
		if (l->flipX) {
			l->x += (uint32_t) (width - 1) * l->stepX, l->stepX = 0 - l->stepX;
		}
	} else {
		unsigned const rows = REG(0x1FF04);
		bool const off = rows >> (n + 2) & 1;
		l->rowScroll = !off && (rows >> (n - 2) & 1), l->rowSelect = !off && (rows >> n & 1);
		l->table = &v->ram[(rows >> 10) * 0x400 + 0x100 * (n - 2)];
		l->scrollX = (REG(0x1FF12 + 8 * n) & 0x3FF) - (REG(0x1FF30 + 4 * n) & 0x1FF);
		l->scrollY = REG(0x1FF16 + 8 * n) & 0x1FF;
	}
}

// Dots x to x+count-1 of a layer's line y, whole tiles at a time, 1024 to a round: line has room for 16 more on both sides. False
// when there is nothing on them.
static bool tiles(const struct Layer* l, const struct S32Graphics* g, unsigned x, unsigned y, unsigned count, uint16_t** line) {
	const uint16_t* const maps[2] = { l->page[y >> 7 & 2] + (y >> 4 & 15) * 32, l->page[(y >> 7 & 2) + 1] + (y >> 4 & 15) * 32 };
	uint16_t* to = *line;
	bool any = false;
	unsigned const last = x + count - 1;
	for (unsigned column = x >> 4; column <= last >> 4; column++, to += 16) {
		uint16_t const data = maps[column >> 5 & 1][column & 31];
		uint32_t code = l->bank | (data & 0x1FFF);
		code = code < g->tileCount ? code : code % g->tileCount;
		const uint8_t* const from = g->tiles + (size_t) code * 256 + (data & 0x8000 ? 15 - (y & 15) : y & 15) * 16;
		uint64_t half[2];
		memcpy(half, from, 16);
		if (!(half[0] | half[1])) {
			memset(to, 0, 16 * sizeof(*to));
			continue;
		}
		any = true;
		uint16_t const color = (uint16_t) ((data >> 4 & 0x1FF) << 4);
		bool const flip = data & 0x4000;
		for (unsigned part = 0; part < 2; part++) {
			Dots const dots = dotsTurned(from + 8 * (part ^ flip), flip);
			dotsStore(to + 8 * part, (dots | color) & (Dots) (dots != 0));
		}
	}
	*line += x & 15;
	return any;
}

static bool zoomLine(const struct Layer* l, const struct S32Graphics* g, unsigned line, int width, uint16_t* out) {
	if (hidden(&l->windows, line, width)) {
		return false;
	}
	uint16_t room[WRAP + 32];
	uint16_t* from = room;
	uint32_t const y = l->y + line * l->stepY;
	bool const back = (int32_t) l->stepX < 0;
	uint32_t const step = back ? 0 - l->stepX : l->stepX, length = (uint32_t) (width - 1) * step;
	uint32_t const lowest = back ? l->x - length : l->x;  // (it wraps where the layer does, at 1024 dots, or a multiple of it)
	unsigned const count = ((lowest & 0xFFFFF) + length) / (1u << 20) + 1;
	bool const whole = count >= WRAP;
	unsigned const first = whole ? 0 : lowest >> 20 & (WRAP - 1);
	if (!tiles(l, g, first, y >> 20 & 0x1FF, whole ? WRAP : count, &from)) {
		return false;
	}
	if (l->stepX == 1u << 20) {
		memcpy(out, from, (size_t) width * sizeof(*out));
	} else {
		uint32_t x = l->x - ((uint32_t) first << 20);
		for (int i = 0; i < width; i++, x += l->stepX) {
			out[i] = from[x >> 20 & (WRAP - 1)];
		}
	}
	cut(&l->windows, line, width, out);
	return true;
}

static bool rowsLine(const struct Layer* l, const struct S32Graphics* g, unsigned line, int width, uint16_t* out) {
	if (hidden(&l->windows, line, width)) {
		return false;
	}
	uint16_t room[S32_WIDTH + 32];
	uint16_t* from = room;
	unsigned const row = l->flipY ? S32_HEIGHT - 1 - line : line;
	int x = l->scrollX, y = l->scrollY + (int) row;
	if (l->rowScroll) {
		x += l->table[row] & 0x3FF;
	}
	if (l->rowSelect) {
		y = l->scrollY + l->table[0x200 + row];
	}
	if (!tiles(l, g, (unsigned) x & (WRAP - 1), (unsigned) y & 0x1FF, (unsigned) width, &from)) {
		return false;
	}
	if (l->flipX) {
		for (int i = 0; i < width; i++) {
			out[i] = from[width - 1 - i];
		}
	} else {
		memcpy(out, from, (size_t) width * sizeof(*out));
	}
	cut(&l->windows, line, width, out);
	return true;
}

static bool textLine(const struct S32Video* v, unsigned line, int width, uint16_t* out) {
	unsigned const place = REG(0x1FF5C);
	bool const flip = REG(0x1FF00) & 0x200;
	unsigned const y = flip ? S32_HEIGHT - 1 - line : line;
	const uint16_t* const map = &v->ram[((place >> 4 & 31) << 11) + (y >> 3) * 64];
	bool any = false;
	for (int column = 0; column < width / 8; column++) {
		uint16_t const data = map[column];
		const uint16_t* const from = &v->ram[((place & 7) << 9 | (data & 0x1FF)) * 16 + (y & 7) * 2];
		uint16_t* const to = out + (flip ? width - 8 - 8 * column : 8 * column);
		if (!(from[0] | from[1])) {
			memset(to, 0, 8 * sizeof(*to));
			continue;
		}
		any = true;
		uint16_t const color = (uint16_t) ((data >> 9) << 4);
		uint32_t const pairs = from[0] | (uint32_t) from[1] << 16;  // (of each two, the left one is the upper)
		Dots const dots = dotsOf((pairs >> 4 & 0x0F0F0F0F) | (pairs & 0x0F0F0F0F) << 4, flip);
		dotsStore(to, (dots | color) & (Dots) (dots != 0));
	}
	return any;
}

static bool dotsLine(const struct S32Video* v, const struct Windows* w, unsigned line, int width, uint16_t* out) {
	if (hidden(w, line, width)) {
		return false;
	}
	bool const deep = REG(0x1FF00) & 0x800;
	unsigned const scroll = REG(0x1FF88) & 0x1FF, y = line + (REG(0x1FF8A) & 0x1FF);
	unsigned const color = (unsigned) REG(0x1FF8C) << 4 & (deep ? 0x1FF00 : 0x1FFF0);
	const uint16_t* const from = &v->ram[deep ? 256 * (y & 0xFF) : 128 * (y & 0x1FF)];
	uint16_t room[S32_WIDTH + 8];  // from the eight on in which the line starts
	uint64_t any = 0;
	unsigned const count = (unsigned) width + (scroll & 7);
	for (unsigned i = 0; i < count; i += 8) {
		unsigned const x = (i + (scroll & ~7u)) & 0x1FF;
		uint64_t eight = 0;
		if (deep) {
			const uint16_t* const p = from + (x >> 1);
			eight = p[0] | (uint64_t) p[1] << 16 | (uint64_t) p[2] << 32 | (uint64_t) p[3] << 48;
		} else {
			eight = from[x >> 2] | (uint64_t) from[(x >> 2) + 1] << 16;
		}
		any |= eight;
		if (!eight) {
			memset(room + i, 0, 8 * sizeof(*room));
			continue;
		}
		Dots const dots = deep ? dotsBytes(eight) : dotsOf((uint32_t) eight, false);
		dotsStore(room + i, (dots + (uint16_t) color) & (Dots) (dots != 0));
	}
	if (!any) {
		return false;
	}
	memcpy(out, room + (scroll & 7), (size_t) width * sizeof(*out));
	cut(w, line, width, out);
	return true;
}

// --- The mixer ---

struct Mixed {              // a layer as the mixer has it
	uint16_t colors;        // where its colors start
	uint16_t overSprites;   // the sprites' groups it blends with
	uint8_t over;           // the layers it blends with
	uint8_t layer, place, shift, offset;
};
struct Mixer {
	struct Mixed order[LAYERS];      // from the front to the back, without the sprites
	struct Mixed sprites[16];        // each of their groups
	uint16_t looks[16], colors[16];  // the same for eight dots at once: how far to the front it is with what is added, and where its colors start
	int16_t shifts[16];              // (to the left)
	int offsets[3][3];               // what is added to red, green and blue
	unsigned groups, groupShift, groupMask;
	unsigned spriteMask, shadowDot, shadowBit;
	int blend;
};

static uint8_t offsetOf(const uint16_t* m, bool layerBit, bool flag) {
	bool const gray = m[0x3E / 2] & 0x8000;
	return gray ? (layerBit ? !flag : flag ? 0 : 2) : layerBit ? 2 : !flag;
}

static uint16_t groupsOver(unsigned how) {
	unsigned const one = 1u << (how & 15);
	switch (how >> 4 & 3) {
	case 0: return (uint16_t) one;
	case 1: return (uint16_t) (one | (one - 1));
	case 2: return (uint16_t) ~(one - 1);
	default: return 0xFFFF;
	}
}

static void mixerSet(const uint16_t* m, unsigned enabled, struct Mixer* x) {
	static const struct {
		uint8_t shift, mask, more;
	} grouping[16] = {
		{ 14, 0, 1 }, { 14, 1, 2 }, { 13, 3, 4 }, { 12, 7, 8 }, { 14, 1, 0 }, { 13, 3, 0 }, { 12, 7, 0 }, { 11, 15, 0 },
		{ 14, 1, 0 }, { 13, 3, 0 }, { 12, 7, 0 }, { 11, 15, 0 }, { 13, 1, 0 }, { 12, 3, 0 }, { 11, 7, 0 }, { 10, 15, 0 },
	};
	unsigned const sprites = m[0x4C / 2], blending = m[0x4E / 2], flags = m[0x3E / 2];
	for (unsigned i = 0; i < 6; i++) {
		x->offsets[i / 3][i % 3] = signedBits(m[0x40 / 2 + i], 6);
	}
	memset(x->offsets[2], 0, sizeof(x->offsets[2]));
	x->groupShift = grouping[sprites & 15].shift, x->groupMask = grouping[sprites & 15].mask;
	x->groups = x->groupMask + 1;
	x->spriteMask = ((1u << x->groupShift) - 1) & 0x3FFF;
	x->shadowDot = 0x7FFE & x->spriteMask;
	x->shadowBit = sprites & 4 ? 0x8000 : 0;
	x->blend = blending >> 8 & 7;

	struct Mixed* const sorted = x->order;
	unsigned count = 0;
	for (unsigned i = TEXT; i <= DOTS; i++) {
		unsigned const place = m[0x20 / 2 + i], how = m[0x30 / 2 + i];
		if ((enabled >> i & 1) && (place & 15)) {
			sorted[count++] = (struct Mixed) {
				.layer = (uint8_t) i, .place = (uint8_t) ((place & 15) << 3 | (6 - i)), .colors = (uint16_t) ((place & 0xF0) << 6), .shift = place >> 8 & 3,
				.over = blending & 0x800 ? how >> 6 & 0xFF : 0, .overSprites = groupsOver(how & 0x3F), .offset = offsetOf(m, flags >> i & 1, how >> 14 & 1),
			};
		}
	}
	unsigned const back = m[0x2C / 2];
	sorted[count++] = (struct Mixed) {
		.layer = BACKGROUND, .place = 1 << 3, .colors = (uint16_t) ((back & 0xF0) << 6), .shift = back >> 8 & 3, .offset = offsetOf(m, flags >> 8 & 1, flags >> 14 & 1),
	};
	for (unsigned i = 0; i < count; i++) {
		for (unsigned k = i + 1; k < count; k++) {
			if (sorted[k].place > sorted[i].place) {
				struct Mixed const one = sorted[k];
				sorted[k] = sorted[i], sorted[i] = one;
			}
		}
	}
	for (unsigned group = 0; group < x->groups; group++) {
		unsigned const own = m[grouping[sprites & 15].more | group];
		x->sprites[group] = (struct Mixed) {
			.layer = SPRITES, .place = (uint8_t) ((own & 15) << 3 | 7), .colors = (uint16_t) (((sprites & 3) == 3 ? sprites : own) & 0xF0) << 6, .shift = own >> 8 & 3,
			.offset = offsetOf(m, flags >> 6 & 1, sprites >> 15 & 1),
		};
		const struct Mixed* const one = &x->sprites[group];
		x->looks[group] = (uint16_t) (one->place << 2 | one->offset), x->colors[group] = one->colors, x->shifts[group] = (int16_t) -one->shift;
	}
}

typedef int16_t Signed __attribute__((vector_size(16)));

static inline Dots places(const struct Mixed* m, Dots dots) {
	return (m->colors + (dots >> m->shift & 0xFFF0) + (dots & 15)) & (S32_COLORS - 1);
}

static inline Dots all(unsigned value) {
	return (Dots) { 0 } + (uint16_t) value;
}

// Where one number is greater than the other; none is above 32767
static inline Dots above(Dots a, Dots b) {
	return (Dots) ((Signed) a > (Signed) b);
}

// The colors as the picture has them, for lines that nothing is added to and no layer blends on
static void shownSet(const uint16_t* colors, uint32_t* shown) {
	for (unsigned i = 0; i < S32_COLORS; i += 8) {
		Dots const c = dotsLoad(colors + i), green = c >> 5 & 31;
		dotsPixels(shown + i, green << 11 | (c >> 10 & 31) << 3, (c & 31) << 3);
	}
}

typedef uint32_t Pixels __attribute__((vector_size(16)));

static inline Pixels fourShown(const uint32_t* shown, uint64_t four) {
	uint64_t const pairs[2] = { shown[four & 0xFFFF] | (uint64_t) shown[four >> 16 & 0xFFFF] << 32, shown[four >> 32 & 0xFFFF] | (uint64_t) shown[four >> 48] << 32 };
	Pixels p;
	memcpy(&p, pairs, sizeof(p));
	return p;
}

static inline void eightShown(const uint32_t* shown, Dots at, uint32_t* out) {
	uint64_t half[2];
	memcpy(half, &at, sizeof(half));
	Pixels const one = fourShown(shown, half[0]), two = fourShown(shown, half[1]);
	memcpy(out, &one, sizeof(one)), memcpy(out + 4, &two, sizeof(two));
}

static inline Dots looked(const uint16_t* colors, Dots at) {
#ifdef __aarch64__
	uint64_t const low = vgetq_lane_u64((uint64x2_t) at, 0), high = vgetq_lane_u64((uint64x2_t) at, 1);
	uint64_t const one = colors[low & 0xFFFF] | (uint64_t) colors[low >> 16 & 0xFFFF] << 16 | (uint64_t) colors[low >> 32 & 0xFFFF] << 32 | (uint64_t) colors[low >> 48] << 48;
	uint64_t const two = colors[high & 0xFFFF] | (uint64_t) colors[high >> 16 & 0xFFFF] << 16 | (uint64_t) colors[high >> 32 & 0xFFFF] << 32 | (uint64_t) colors[high >> 48] << 48;
	return (Dots) vcombine_u64(vcreate_u64(one), vcreate_u64(two));
#else
	uint16_t n[8], c[8];
	dotsStore(n, at);
	for (unsigned i = 0; i < 8; i++) {
		c[i] = colors[n[i]];
	}
	return dotsLoad(c);
#endif
}

// What is seen at each dot of eight, or what is behind it
struct Seen {
	Dots color;          // the number of its color
	Dots look;           // how far to the front it is, above the two bits that say which of the numbers are added to its colors
	Dots over;           // the layers that it blends with, and above them its own bit
	Dots overSprites;    // the sprites' groups that it blends with
};

static inline void seenPut(struct Seen* to, Dots where, const struct Seen* one, bool blending) {
	to->color = dotsPick(where, one->color, to->color), to->look = dotsPick(where, one->look, to->look);
	if (blending) {
		to->over = dotsPick(where, one->over, to->over), to->overSprites = dotsPick(where, one->overSprites, to->overSprites);
	}
}

static inline struct Seen seenOf(const struct Mixed* m) {
	return (struct Seen) { all(0), all((unsigned) m->place << 2 | m->offset), all(1u << (m->layer + 8) | m->over), all(m->overSprites) };
}

// Red, green or blue of a color, with what is added to it
static inline Signed part(const struct Mixer* x, Dots color, Dots look, unsigned n) {
	Dots const first = (Dots) ((look & 3) == 0) & all((unsigned) x->offsets[0][n]), second = (Dots) ((look & 3) == 1) & all((unsigned) x->offsets[1][n]);
	return (Signed) ((color >> (uint16_t) (5 * n) & 31) + (first | second));
}

static inline Dots bright(Signed c) {
	Dots const some = (Dots) c & (Dots) (c > 0);
	return dotsPick(above(some, all(31)), all(31), some);
}

struct Line {  // a layer's
	const uint16_t* dots;
	const struct Mixed* layer;
	struct Seen seen;
};

static inline __attribute__((always_inline)) void mixDots(const struct Mixer* x, const uint16_t* colors, const uint32_t* ready, const struct Line* lines, unsigned count,
	const uint16_t* sprites, bool blending, bool adding, int width, uint32_t* out) {
	for (int i = 0; i < width; i += 8) {
		struct Seen first = lines[count - 1].seen, second = first;
		for (unsigned n = count - 1; n-- > 0;) {
			Dots const dots = dotsLoad(lines[n].dots + i) & 0x1FFF, where = (Dots) (dots != 0);
			struct Seen one = lines[n].seen;
			one.color = places(lines[n].layer, dots);
			if (blending) {
				seenPut(&second, where, &first, true);
			}
			seenPut(&first, where, &one, blending);
		}
		Dots shadow = all(0), group = all(0);
		uint64_t look[2];
		memcpy(look, sprites + i, sizeof(look));
		bool const some = (look[0] & look[1]) != UINT64_MAX;
		if (some) {
			Dots const seen = dotsLoad(sprites + i), dots = seen & (uint16_t) x->spriteMask;
			struct Seen one = { .over = all(1u << (SPRITES + 8)), .overSprites = all(0) };
			Dots const which = seen >> (uint16_t) x->groupShift & (uint16_t) x->groupMask;
#ifdef __aarch64__
			uint8x16_t const at = (uint8x16_t) (which * 0x0202 + 0x0100);  // both bytes of a table's entry
			one.look = (Dots) vqtbl2q_u8((uint8x16x2_t) { { (uint8x16_t) dotsLoad(x->looks), (uint8x16_t) dotsLoad(x->looks + 8) } }, at);
			Dots const start = (Dots) vqtbl2q_u8((uint8x16x2_t) { { (uint8x16_t) dotsLoad(x->colors), (uint8x16_t) dotsLoad(x->colors + 8) } }, at);
			int16x8_t const shift = (int16x8_t) vqtbl2q_u8((uint8x16x2_t) { { (uint8x16_t) vld1q_s16(x->shifts), (uint8x16_t) vld1q_s16(x->shifts + 8) } }, at);
			one.color = (start + ((Dots) vshlq_u16((uint16x8_t) dots, shift) & 0xFFF0) + (dots & 15)) & (S32_COLORS - 1);
			group = (Dots) vshlq_u16(vdupq_n_u16(1), (int16x8_t) which);
#else
			// Mostly they are all of the same group, but for those that are nothing at all: FFFF
			uint64_t const half = look[look[0] == UINT64_MAX];
			unsigned const common = (unsigned) (half >> (__builtin_ctzll(~half) & 48) & 0xFFFF) >> x->groupShift & x->groupMask;
			Dots const others = (Dots) (which != (uint16_t) common) & (Dots) (seen != 0xFFFF);
			uint64_t other[2];
			memcpy(other, &others, sizeof(other));
			if (!(other[0] | other[1])) {
				const struct Mixed* const m = &x->sprites[common];
				one.look = all((unsigned) m->place << 2 | m->offset), one.color = places(m, dots), group = all(1u << common);
			} else {
				uint16_t groups[8], place[8], color[8], bit[8];
				dotsStore(groups, which);
				dotsStore(color, dots);
				for (unsigned k = 0; k < 8; k++) {
					const struct Mixed* const m = &x->sprites[groups[k]];
					place[k] = (uint16_t) (m->place << 2 | m->offset), bit[k] = (uint16_t) (1u << groups[k]);
					color[k] = (uint16_t) ((m->colors + (color[k] >> m->shift & 0xFFF0) + (color[k] & 15)) & (S32_COLORS - 1));
				}
				one.look = dotsLoad(place), one.color = dotsLoad(color), group = dotsLoad(bit);
			}
#endif
			Dots const there = (Dots) ((seen & 0x7FFF) != 0x7FFF), dark = there & (Dots) ((dots & 0x7FFE) == (uint16_t) x->shadowDot);
			Dots const front = there & ~dark & above(one.look, first.look);
			if (blending) {
				Dots const behind = there & ~dark & ~front & above(one.look, second.look);
				seenPut(&second, behind, &one, true);
				seenPut(&second, front, &first, true);
			}
			seenPut(&first, front, &one, blending);
			// (what the mixer comes past, or stops at, on its way back)
			Dots const last = blending ? dotsPick((Dots) ((first.over & 0xFF) != 0), second.look, first.look) : first.look;
			shadow = ~above(last, one.look) & dotsPick(dark, all(1), ~seen & (uint16_t) x->shadowBit);
			shadow = (Dots) (shadow != 0);
		}
		if (!blending && !adding) {
			eightShown(ready, first.color, out + i);
			uint64_t dark[2];
			memcpy(dark, &shadow, sizeof(dark));
			if (dark[0] | dark[1]) {
				for (unsigned k = 0; k < 8; k++) {
					out[i + (int) k] = shadow[k] ? out[i + (int) k] >> 1 & 0x787878 : out[i + (int) k];
				}
			}
			continue;
		}
		Dots const color = looked(colors, first.color);
		Signed c[3];
		for (unsigned n = 0; n < 3; n++) {
			c[n] = part(x, color, adding ? first.look : all(2), n);
		}
		if (blending) {
			Dots const both = (Dots) ((first.over & second.over >> 8) != 0) & ((Dots) (second.over >> 8 != 1u << SPRITES) | (Dots) ((first.overSprites & group) != 0));
			memcpy(look, &both, sizeof(look));
			if (look[0] | look[1]) {
				Dots const under = looked(colors, second.color);
				int16_t const most = (int16_t) (7 - x->blend), rest = (int16_t) (x->blend + 1);
				for (unsigned n = 0; n < 3; n++) {
					Signed const sum = (c[n] * most + part(x, under, adding ? second.look : all(2), n) * rest) >> 3;
					c[n] = (Signed) dotsPick(both, (Dots) sum, (Dots) c[n]);
				}
			}
		}
		Dots shown[3];
		for (unsigned n = 0; n < 3; n++) {
			Signed const one = some ? (Signed) dotsPick(shadow, (Dots) (c[n] >> 1), (Dots) c[n]) : c[n];
			shown[n] = adding ? bright(one) : (Dots) one;
		}
		dotsPixels(out + i, shown[1] << 11 | shown[2] << 3, shown[0] << 3 | shown[1] >> 5);
	}
}

static bool isAdding(const struct Mixer* x) {
	bool adding = false;
	for (unsigned n = 0; n < 6; n++) {
		adding |= x->offsets[n / 3][n % 3] != 0;
	}
	return adding;
}

static void mixLine(const struct Mixer* x, const uint16_t* colors, const uint32_t* ready, const uint16_t* const lines[LAYERS], unsigned there, bool flip, int width, uint32_t* out) {
	// Without the layers that have nothing on this line
	struct Line own[LAYERS];
	unsigned count = 0;
	bool blending = false;
	for (const struct Mixed* m = x->order;; m++) {
		if (there >> m->layer & 1) {
			own[count++] = (struct Line) { lines[m->layer], m, seenOf(m) };
			blending |= m->over != 0;
		}
		if (m->layer == BACKGROUND) {
			break;
		}
	}
	own[count - 1].seen.color = places(own[count - 1].layer, dotsLoad(lines[BACKGROUND]) & 0x1FFF);  // (which has one color in the whole line)
	bool const adding = isAdding(x);
	uint16_t turned[S32_WIDTH];
	const uint16_t* sprites = lines[SPRITES];
	if (flip) {
		for (int i = 0; i < width; i++) {
			turned[i] = sprites[width - 1 - i];
		}
		sprites = turned;
	}
	if (blending) {
		mixDots(x, colors, ready, own, count, sprites, true, true, width, out);
	} else if (adding) {
		mixDots(x, colors, ready, own, count, sprites, false, true, width, out);
	} else {
		mixDots(x, colors, ready, own, count, sprites, false, false, width, out);
	}
}

// What the lines of a picture are drawn from
static struct {
	const struct S32Video* v;
	const struct S32Graphics* g;
	uint32_t* out;
	unsigned first, end, pitch, enabled;
	int width;
	bool any;
	struct Layer layers[4];
	struct Windows dots;
	struct Mixer mixers[S32_SCREENS];
	uint32_t shown[S32_SCREENS][S32_COLORS];
} drawn;

static void drawLines(int top, int bottom) {
	const struct S32Video* const v = drawn.v;
	const struct S32Graphics* const g = drawn.g;
	unsigned const first = drawn.first, end = drawn.end, enabled = drawn.enabled, pitch = drawn.pitch, back = REG(0x1FF5E);
	uint32_t* const out = drawn.out;
	int const width = drawn.width;
	bool const any = drawn.any;
	for (unsigned y = (unsigned) top; y < (unsigned) bottom; y++) {
		uint16_t made[DOTS + 1][S32_WIDTH], ground[S32_WIDTH];
		const uint16_t* lines[LAYERS];
		unsigned there = 1u << SPRITES | 1u << BACKGROUND;
		for (unsigned i = TEXT; any && i <= DOTS; i++) {
			lines[i] = made[i];
			if (enabled >> i & 1) {
				bool const some = i == TEXT ? textLine(v, y, width, made[i]) : i == DOTS ? dotsLine(v, &drawn.dots, y, width, made[i])
					: i <= ZOOM1 ? zoomLine(&drawn.layers[i - ZOOM0], g, y, width, made[i]) : rowsLine(&drawn.layers[i - ZOOM0], g, y, width, made[i]);
				there |= (unsigned) some << i;
			}
		}
		uint16_t const color = (uint16_t) ((back & 0x1E00) + (back & 0x8000 ? (back + y) & 0x1FF : 0));
		for (int i = 0; i < width; i++) {
			ground[i] = color;
		}
		lines[BACKGROUND] = ground;
		unsigned const spriteLine = v->latched[2] & 2 ? S32_HEIGHT - 1 - y : y;
		for (unsigned s = first; s < end; s++) {
			uint32_t* const to = out + y * pitch + (s - first) * (unsigned) width;
			if (!v->shown[s]) {
				memset(to, 0, (size_t) width * sizeof(*to));
				continue;
			}
			lines[SPRITES] = v->dots[s][v->front][spriteLine];
			mixLine(&drawn.mixers[s], v->colors[s], drawn.shown[s], lines, there, v->latched[2] & 1, width, to);
		}
	}
}

void s32Draw(const struct S32Video* v, const struct S32Graphics* g, unsigned first, unsigned end, uint32_t* out, unsigned pitch) {
	int const width = (int) s32Width(v);
	unsigned const mode = REG(0x1FF00), off = REG(0x1FF02), off2 = REG(0x1FF8E);
	unsigned enabled = 0;
	enabled |= (unsigned) (!(off & 0x10) && !(off2 & 1)) << TEXT;
	for (unsigned n = 0; n < 4; n++) {
		enabled |= (unsigned) (!(off >> n & 1) && !(off2 >> (n + 1) & 1) && (n < 2 || !(mode >> (10 + n) & 1))) << (ZOOM0 + n);
	}
	enabled |= (unsigned) (!(off & 0x20) && !(off2 & 0x20)) << DOTS;

	bool any = false;
	for (unsigned s = first; s < end; s++) {
		if (v->shown[s]) {
			mixerSet(v->mixer[s], enabled, &drawn.mixers[s]);
			if (!isAdding(&drawn.mixers[s])) {
				shownSet(v->colors[s], drawn.shown[s]);
			}
			any = true;
		}
	}
	for (unsigned n = 0; any && n < 4; n++) {
		if (enabled >> (ZOOM0 + n) & 1) {
			layerSet(v, g, n, width, &drawn.layers[n]);
		}
	}
	if (any && (enabled >> DOTS & 1)) {
		windows(v, off & 0x8000, off & 0x400, 0x10, width, &drawn.dots);
	}
	drawn.v = v, drawn.g = g, drawn.out = out, drawn.first = first, drawn.end = end, drawn.pitch = pitch, drawn.enabled = enabled, drawn.width = width, drawn.any = any;
	arcStrips(drawLines, S32_HEIGHT);
}
