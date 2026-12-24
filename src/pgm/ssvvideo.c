/* Copyright (c) Luca Elia, Roberto Zandona, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/ssv_v.cpp (BSD-3-Clause). */

#include "ssvvideo.h"
#include "../board.h"

#include <string.h>

enum { WINDOW_LEFT = 0x62 / 2, WINDOW_RIGHT = 0x64 / 2, WINDOW_TOP = 0x6A / 2, WINDOW_BOTTOM = 0x6C / 2, DOWN = 0x70 / 2, TURNS = 0x74 / 2, MODE = 0x76 / 2,
	PLACES = 0x7A / 2, OFFSETS = 0x40 / 2 };
enum { TURN_ACROSS = 0x1000, TURN_NOT = 0x2000, TURN_DOWN = 0x4000 };
enum { ACROSS = 0x8000, UPSIDE_DOWN = 0x4000 };  // of a tile
enum { SINGLES = 0x2000 / 8, LAST = 0x8000, STRIP = 64 };

// How a tile's dots become colors
struct Look {
	uint32_t color;
	uint8_t mask, down;           // the bits of a dot that count, and how far down they go
	uint8_t shadow;               // 0, or how many of the lower bits of the color below a shadow leaves
	bool across, upsideDown;
};
struct Window {
	const struct SsvPicture* p;
	int left, right, top, bottom;
	uint8_t shadow;
	uint16_t turns;               // of every tile
	int down;
};

static int withSign(unsigned n) {  // ten bits
	return (int) (n & 0x1FF) - (int) (n & 0x200);
}

static struct Look lookOf(const struct Window* w, unsigned planes, bool shadow, unsigned attributes) {
	// (4 and 5 show half of the planes each, for texts that share their tiles; what 1 to 3 do isn't sure)
	static const uint8_t masks[8] = { 0x3F, 0xFF, 0x3F, 0xFF, 0x0F, 0xF0, 0x3F, 0xFF };
	attributes ^= w->turns;
	return (struct Look) { (attributes & 0x1FF) * 64, masks[planes & 7], (planes & 7) == 5 ? 4 : 0, shadow ? w->shadow : 0,
		attributes & ACROSS, attributes & UPSIDE_DOWN };
}

static uint32_t numberOf(const struct Window* w, uint16_t low, unsigned attributes) {
	static const uint8_t turned[16] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };
	unsigned const high = attributes >> 10 & 15;
	return low + ((uint32_t) (w->p->tiles->straight ? high : turned[high]) << 16);
}

// 16 dots
static void rowDraw(const struct Window* w, int x, int y, uint32_t tile, unsigned row, const struct Look* k) {
	const struct SsvTiles* const t = w->p->tiles;
	const uint8_t* const dots = t->dots + (size_t) tile * t->pitch + (row >> 1) * t->part + (row & 1) * 16;
	uint64_t halves[2];
	memcpy(halves, dots, sizeof(halves));
	if (!((halves[0] | halves[1]) & k->mask * UINT64_C(0x0101010101010101))) {
		return;
	}
	int const first = x < w->left ? w->left - x : 0, end = w->right - x < 16 ? w->right - x : 16;
	unsigned const turn = k->across ? 15 : 0, kept = (1u << k->shadow) - 1;
	uint16_t* const line = w->p->lines[y];
	for (int i = first; i < end; i++) {
		unsigned const dot = (dots[(unsigned) i ^ turn] & k->mask) >> k->down;
		if (dot) {
			line[x + i] = (uint16_t) ((k->shadow ? (line[x + i] & kept) | dot << k->shadow : k->color + dot) & (SSV_COLORS - 1));
		}
	}
}

// --- The maps ---

static void mapLine(const struct Window* w, unsigned map, int y) {
	enum { LINES_MOVE = 0x1000, SHADOW = 0x800, COLUMN = 0x1F0 };
	const uint16_t *const r = &w->p->regs[map * 4], *const ram = w->p->sprites;
	unsigned const mode = r[3], size = 256u << (mode >> 13), kind = r[2] & 0x5FF, at = (unsigned) (r[1] + w->down + y);
	if (!(mode >> 13)) {
		return;
	}
	unsigned const page = (r[0] & 0x7FFF) / size;
	int x = r[0] - (kind == 0x440 ? 0x10 : kind == 0x401 ? 0x20 : 0);  // (eaglshot's; what these values are isn't known)
	x += mode & LINES_MOVE ? ram[((mode & 0xFF) * 0x200 + (at & 0x1FF)) % SSV_SPRITES] : 0;
	for (int to = -(x & 15); to < w->right; to += 16, x += 16) {
		if (to + 16 <= w->left) {
			continue;
		}
		const uint16_t* const one = &ram[(page * size * 4 + ((unsigned) x & (size - 1) & ~15u) * 4 + (at & COLUMN) / 8) % SSV_SPRITES];
		struct Look const look = lookOf(w, mode >> 8, mode & SHADOW, one[1]);
		uint32_t const number = numberOf(w, one[0], one[1]) + (!(at & 8) == look.upsideDown);
		rowDraw(w, to, y, number % w->p->tiles->count, look.upsideDown ? 7 - (at & 7) : at & 7, &look);
	}
}

static void stripDraw(const struct Window* w, unsigned map, int y) {
	int const from = withSign((unsigned) y), end = from + STRIP + arcMameLike;  // (MAME draws a line too many)
	for (int line = from > w->top ? from : w->top; line < end && line < w->bottom; line++) {
		mapLine(w, map, line);
	}
}

// --- The rectangles ---

static void tileDraw(const struct Window* w, int x, int y, uint32_t number, const struct Look* k) {
	if (x + 16 <= w->left || x >= w->right || y + 8 <= w->top || y >= w->bottom) {
		return;
	}
	number %= w->p->tiles->count;
	for (int row = y < w->top ? w->top - y : 0; row < 8 && y + row < w->bottom; row++) {
		rowDraw(w, x, y + row, number, (unsigned) (k->upsideDown ? 7 - row : row), k);
	}
}

static void rectangleDraw(const struct Window* w, const uint16_t* group, const uint16_t* one, unsigned across, unsigned down, unsigned depth) {
	const uint16_t* const regs = w->p->regs;
	int const columns = 1 << across, rows = 1 << down;
	const uint16_t* const offset = &regs[OFFSETS + (group[0] >> 4 & 0xE)];
	int x = withSign((unsigned) one[2] + group[2] + offset[0]), y = withSign((unsigned) one[3] + group[3] + offset[1]);
	int const right = (int) (regs[TURNS] & 0x7F) - (int) (regs[TURNS] & 0x80), low = 1 - w->down;
	uint32_t number = numberOf(w, one[0], one[1]);
	if (regs[TURNS] & TURN_DOWN) {
		y = -y - (regs[TURNS] & 0x8000 ? 0 : 16);  // (vasara's: a guess of MAME's)
	}
	if (regs[TURNS] & TURN_ACROSS) {
		x = 0x100 - x;
	}
	x += right, y = low - y;
	if (regs[PLACES] & 0x800) {  // from the middle
		x -= columns * 8, y -= rows * 4;
	} else if (regs[PLACES] != 0x7140) {
		y -= rows * 8;
	}
	if (columns == 2 && rows == 4) {
		number &= ~7u;
	}
	struct Look const look = lookOf(w, depth >> 12, depth & 0x8000, one[1]);
	for (int i = 0; i < columns; i++) {
		for (int j = 0; j < rows; j++, number++) {
			tileDraw(w, x + (look.across ? columns - 1 - i : i) * 16, y + (look.upsideDown ? rows - 1 - j : j) * 8, number, &look);
		}
	}
}

// The strip's line, which the first of its group has a say in
static int stripAt(const uint16_t* regs, const uint16_t* one, const uint16_t* first) {
	if (regs[MODE] & 0x1000) {
		return one[3] - 0x20;
	}
	int const more = regs[PLACES] & 0x800 ? withSign(first[3]) : 0;
	return regs[PLACES] & 0x1000 ? one[3] - more : one[3] + more;
}

static void groupDraw(const struct Window* w, const uint16_t* group) {
	const uint16_t *const ram = w->p->sprites, *const regs = w->p->regs, *const first = &ram[(group[1] & 0x7FFF) * 4];
	unsigned const mode = group[0], count = mode & 31;
	bool const own = regs[MODE] & 0x4000;  // each sprite has a size and planes of its own
	const uint16_t* one = first;
	for (unsigned i = 0; i <= count && one < ram + SSV_SPRITES; i++, one += 4) {
		unsigned const across = (own ? one[2] : mode) >> 10 & 3, down = own ? one[3] >> 10 & 3 : mode >> 8 & 3;
		if (one[0] <= 7 && !one[1] && !across && down == 3) {
			if (count && one[0]) {
				stripDraw(w, one[0], stripAt(regs, one, first));
			}
		} else {
			rectangleDraw(w, group, one, across, down, own ? one[2] : mode);
		}
	}
}

// --- All of it ---

void ssvDraw(const struct SsvPicture* p, int from, int to) {
	const uint16_t* const regs = p->regs;
	struct Window w = { p, p->width - 2 * (regs[WINDOW_RIGHT] - regs[WINDOW_LEFT]), p->width,
		(arcMameLike ? to : p->height) - (regs[WINDOW_BOTTOM] - regs[WINDOW_TOP]), to, regs[MODE] & 0x80 ? 11 : 13, 0,
		withSign(regs[DOWN]) + regs[WINDOW_TOP] + 2 };
	w.left = w.left > 0 ? w.left : 0;
	w.top = w.top > from ? w.top : from;
	if (!(regs[TURNS] & TURN_NOT)) {
		w.turns = (uint16_t) ((regs[TURNS] & TURN_ACROSS ? ACROSS : 0) | (regs[TURNS] & TURN_DOWN ? UPSIDE_DOWN : 0));
	}
	for (int y = from; y < to; y++) {
		memset(p->lines[y], 0, sizeof(p->lines[y]));
	}
	for (int y = w.top; y < w.bottom; y++) {
		mapLine(&w, 0, y);
	}
	for (unsigned i = 0; i < SINGLES && !(p->sprites[4 * i + 1] & LAST); i++) {
		groupDraw(&w, &p->sprites[4 * i]);
	}
}

void ssvTilesLoad(struct SsvTiles* t, uint8_t* data, size_t size) {
	enum { PIECE = SSV_TILE / 4 };
	size_t const quarter = size / SSV_TILE * PIECE;
	uint64_t spread[256];
	for (unsigned i = 0; i < 256; i++) {
		uint8_t dots[8];
		for (unsigned x = 0; x < 8; x++) {
			dots[x] = i >> (7 - x) & 1;
		}
		memcpy(&spread[i], dots, sizeof(dots));
	}
	for (size_t at = 0; at < quarter; at += PIECE) {
		uint8_t raw[4][PIECE];
		for (unsigned q = 0; q < 4; q++) {
			memcpy(raw[q], data + q * quarter + at, PIECE);
		}
		for (unsigned row = 0; row < 8; row++) {
			uint64_t halves[2] = { 0 };
			for (unsigned q = 0; q < 4; q++) {  // two planes in each quarter of the ROMs
				const uint8_t* const b = &raw[q][4 * row];
				halves[0] |= spread[b[0]] << 2 * q | spread[b[1]] << (2 * q + 1);
				halves[1] |= spread[b[2]] << 2 * q | spread[b[3]] << (2 * q + 1);
			}
			memcpy(data + (row >> 1) * quarter + at + (row & 1) * 16, halves, sizeof(halves));
		}
	}
	*t = (struct SsvTiles) { .dots = data, .count = (uint32_t) (quarter / PIECE), .pitch = PIECE, .part = (uint32_t) quarter };
}
