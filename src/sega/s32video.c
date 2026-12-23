/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas32_v.cpp (BSD-3-Clause). */

#include "s32video.h"

#include <stdlib.h>
#include <string.h>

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
static inline void put(uint16_t* to, const struct Pen* p, unsigned dot) {
	unsigned color;
	if (!p->indirect) {
		if (!dot) {
			return;
		}
		color = p->color | dot;
	} else {
		color = p->deep ? p->table[dot >> 4] | (dot & 15) : p->table[dot];
		if ((color & p->seeThrough) == p->seeThrough) {
			return;
		}
	}
	*to = p->shadow ? *to & 0x7FFF : (uint16_t) color;
}

// How many entries of the list it takes besides its own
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

	unsigned const dots = deep ? 4 : 8, bits = deep ? 8 : 4;
	int part = 0;
	for (int y = y0; y != endY; y += stepY) {
		if (y >= in->top && y <= in->bottom) {
			bool const hole = y >= out->top && y <= out->bottom;
			uint16_t* const line = buffer[y];
			uint32_t at = address;
			int past = 0;
			for (int x = x0; x != endX; at++) {
				uint32_t const word = word32(source + 4 * (size_t) (at & mask));
				unsigned dot = 0;
				for (unsigned i = 0; i < dots; i++) {
					dot = word >> (32 - bits * (i + 1)) & ((1u << bits) - 1);
					bool const blank = dot == (i == 0 || i == dots - 1 ? nothing : 0);
					while (past < 0x10000 && x != endX) {
						if (!blank && x >= in->left && x <= in->right && (!hole || x < out->left || x > out->right)) {
							put(&line[x], &pen, dot);
						}
						x += stepX, past += across;
					}
					past -= 0x10000;
				}
				if (nothing && dot == nothing) {
					break;  // the last dot says that the line ends here
				}
			}
		}
		part += down;
		address += (uint32_t) (sourceWidth * (part >> 16));
		part &= 0xFFFF;
	}
	return more;
}

static int larger(int a, int b) {
	return a > b ? a : b;
}

static int smaller(int a, int b) {
	return a < b ? a : b;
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
		if (data & 0x4000) {
			for (unsigned i = 0; i < 16; i++) {
				to[i] = from[15 - i] ? (uint16_t) (color | from[15 - i]) : 0;
			}
		} else {
			for (unsigned i = 0; i < 16; i++) {
				to[i] = from[i] ? (uint16_t) (color | from[i]) : 0;
			}
		}
	}
	*line += x & 15;
	return any;
}

static bool zoomLine(const struct Layer* l, const struct S32Graphics* g, unsigned line, int width, uint16_t* out) {
	if (hidden(&l->windows, line, width)) {
		return false;
	}
	static uint16_t room[WRAP + 32];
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
		for (unsigned i = 0; i < 8; i++) {
			unsigned const dot = from[i >> 2] >> ((i & 3) ^ 1) * 4 & 15;
			to[flip ? 7 - i : i] = dot ? (uint16_t) (color | dot) : 0;
		}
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
	bool any = false;
	for (int i = 0; i < width; i++) {
		unsigned const x = ((unsigned) i + scroll) & 0x1FF;
		unsigned const dot = deep ? from[x >> 1] >> (x & 1) * 8 & 0xFF : from[x >> 2] >> (x & 3) * 4 & 15;
		out[i] = dot ? (uint16_t) (color + dot) : 0;
		any |= dot != 0;
	}
	cut(w, line, width, out);
	return any;
}

// --- The mixer ---

struct Mixed {              // a layer as the mixer has it
	uint16_t colors;        // where its colors start
	uint16_t overSprites;   // the sprites' groups it blends with
	uint8_t over;           // the layers it blends with
	uint8_t layer, place, shift, offset;
};
struct Mixer {
	struct Mixed order[16][LAYERS];  // from the front to the back, for each of the sprites' groups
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

	struct Mixed sorted[LAYERS];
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
		struct Mixed const s = {
			.layer = SPRITES, .place = (uint8_t) ((own & 15) << 3 | 7), .colors = (uint16_t) (((sprites & 3) == 3 ? sprites : own) & 0xF0) << 6, .shift = own >> 8 & 3,
			.offset = offsetOf(m, flags >> 6 & 1, sprites >> 15 & 1),
		};
		struct Mixed* to = x->order[group];
		bool in = false;
		for (unsigned i = 0; i < count; i++) {
			if (!in && s.place > sorted[i].place) {
				*to++ = s;
				in = true;
			}
			*to++ = sorted[i];
		}
	}
}

// The first of the layers from one on that has a dot here
static inline const struct Mixed* find(const struct Mixer* x, const struct Mixed* m, const uint16_t* const lines[LAYERS], int at, unsigned sprite, unsigned* dot, unsigned* shadow) {
	for (;; m++) {
		if (m->layer != SPRITES) {
			*dot = lines[m->layer][at] & 0x1FFF;
			if (*dot || m->layer == BACKGROUND) {
				return m;
			}
		} else {
			*shadow = ~sprite & x->shadowBit;
			if ((sprite & 0x7FFF) != 0x7FFF) {
				*dot = sprite & x->spriteMask;
				if ((*dot & 0x7FFE) != x->shadowDot) {
					return m;
				}
				*shadow = 1;
			}
		}
	}
}

static inline int bright(int c) {
	return c < 0 ? 0 : c > 31 ? 31 : c;
}

static void mixLine(const struct Mixer* x, const uint16_t* colors, const uint16_t* const lines[LAYERS], unsigned there, bool flip, int width, uint32_t* out) {
	// Without the layers that have nothing on this line
	struct Mixed order[16][LAYERS];
	for (unsigned group = 0; group < x->groups; group++) {
		const struct Mixed* from = x->order[group];
		struct Mixed* to = order[group];
		do {
			if (there >> from->layer & 1) {
				*to++ = *from;
			}
		} while (from++->layer != BACKGROUND);
	}
	const uint16_t* const sprites = lines[SPRITES];
	for (int i = 0; i < width; i++) {
		unsigned const sprite = sprites[flip ? width - 1 - i : i], group = sprite >> x->groupShift & x->groupMask;
		unsigned dot = 0, shadow = 0;
		const struct Mixed* const first = find(x, order[group], lines, i, sprite, &dot, &shadow);
		unsigned const color = colors[(first->colors + (dot >> first->shift & 0xFFF0) + (dot & 15)) & (S32_COLORS - 1)];
		const int* add = x->offsets[first->offset];
		int r = (int) (color & 31) + add[0], g = (int) (color >> 5 & 31) + add[1], b = (int) (color >> 10 & 31) + add[2];
		if (first->over) {
			const struct Mixed* const second = find(x, first + 1, lines, i, sprite, &dot, &shadow);
			if ((first->over >> second->layer & 1) && (second->layer != SPRITES || (first->overSprites >> group & 1))) {
				unsigned const under = colors[(second->colors + (dot >> second->shift & 0xFFF0) + (dot & 15)) & (S32_COLORS - 1)];
				int const most = 7 - x->blend, rest = x->blend + 1;
				add = x->offsets[second->offset];
				r = (r * most + ((int) (under & 31) + add[0]) * rest) >> 3;
				g = (g * most + ((int) (under >> 5 & 31) + add[1]) * rest) >> 3;
				b = (b * most + ((int) (under >> 10 & 31) + add[2]) * rest) >> 3;
			}
		}
		if (shadow) {
			r >>= 1, g >>= 1, b >>= 1;
		}
		out[i] = (uint32_t) bright(r) << 19 | (uint32_t) bright(g) << 11 | (uint32_t) bright(b) << 3;
	}
}

void s32Draw(const struct S32Video* v, const struct S32Graphics* g, unsigned first, unsigned end, uint32_t* out, unsigned pitch) {
	int const width = (int) s32Width(v);
	unsigned const mode = REG(0x1FF00), off = REG(0x1FF02), off2 = REG(0x1FF8E), back = REG(0x1FF5E);
	unsigned enabled = 0;
	enabled |= (unsigned) (!(off & 0x10) && !(off2 & 1)) << TEXT;
	for (unsigned n = 0; n < 4; n++) {
		enabled |= (unsigned) (!(off >> n & 1) && !(off2 >> (n + 1) & 1) && (n < 2 || !(mode >> (10 + n) & 1))) << (ZOOM0 + n);
	}
	enabled |= (unsigned) (!(off & 0x20) && !(off2 & 0x20)) << DOTS;

	static struct Layer layers[4];
	static struct Windows dots;
	static struct Mixer mixers[S32_SCREENS];
	bool any = false;
	for (unsigned s = first; s < end; s++) {
		if (v->shown[s]) {
			mixerSet(v->mixer[s], enabled, &mixers[s]);
			any = true;
		}
	}
	for (unsigned n = 0; any && n < 4; n++) {
		if (enabled >> (ZOOM0 + n) & 1) {
			layerSet(v, g, n, width, &layers[n]);
		}
	}
	if (any && (enabled >> DOTS & 1)) {
		windows(v, off & 0x8000, off & 0x400, 0x10, width, &dots);
	}
	for (unsigned y = 0; y < S32_HEIGHT; y++) {
		uint16_t made[DOTS + 1][S32_WIDTH], ground[S32_WIDTH];
		const uint16_t* lines[LAYERS];
		unsigned there = 1u << SPRITES | 1u << BACKGROUND;
		for (unsigned i = TEXT; any && i <= DOTS; i++) {
			lines[i] = made[i];
			if (enabled >> i & 1) {
				bool const some = i == TEXT ? textLine(v, y, width, made[i]) : i == DOTS ? dotsLine(v, &dots, y, width, made[i])
					: i <= ZOOM1 ? zoomLine(&layers[i - ZOOM0], g, y, width, made[i]) : rowsLine(&layers[i - ZOOM0], g, y, width, made[i]);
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
			mixLine(&mixers[s], v->colors[s], lines, there, v->latched[2] & 1, width, to);
		}
	}
}
