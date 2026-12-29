/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/st0020.cpp (BSD-3-Clause). */

#include "st0020.h"
#include "board.h"
#include "simd.h"

#include <string.h>

enum { TILE = 128, WIDE = 16, HIGH = 8, TILES = ST0020_DOTS / TILE, COLORS = 0x7FFF, SHADES = 0x7FF };
struct Target {
	const uint8_t* dots;
	uint16_t* picture;
	size_t pitch;
	int width, from, to;
};

// --- Registers ---

static void copy(const struct St0020* s, uint8_t* dots, const uint8_t* rom, size_t size) {
	const uint16_t* const r = &s->regs[0xC0 / 2];
	uint64_t const from = ((uint64_t) r[1] << 16 | r[0]) << 1, to = ((uint64_t) r[3] << 16 | r[2]) << 4, length = (uint64_t) r[4] << 4;
	if (from + length <= size && to + length <= ST0020_DOTS) {
		memcpy(dots + to, rom + from, length);
	}
}

void st0020Write(struct St0020* s, uint8_t* dots, const uint8_t* rom, size_t size, unsigned reg, uint16_t data, uint16_t mask) {
	reg %= ST0020_REGS;
	s->regs[reg] = (uint16_t) ((s->regs[reg] & ~mask) | (data & mask));
	if (reg == 0xCA / 2) {
		copy(s, dots, rom, size);
	}
}

// --- The maps ---

static void mapDraw(const struct St0020* s, const struct Target* t, unsigned n) {
	enum { SIZE = 1024, TILES_ACROSS = 64 };
	const uint16_t *const r = &s->regs[4 * n], *const map = &s->sprites[(r[0] & 0x7C00) * 8];
	for (int y = t->from; y < t->to; y++) {
		unsigned const down = (unsigned) (y + r[1] + s->regs[0x7A / 2] + 1) % SIZE;
		uint16_t* const line = t->picture + (size_t) y * t->pitch;
		for (int x = 0, count; x < t->width; x += count) {  // a tile at a time
			unsigned const across = (unsigned) (x + r[0]) % SIZE, in = across % WIDE;
			const uint16_t* const one = &map[(down / 16 * TILES_ACROSS + across / 16) * 2];
			unsigned const tile = (one[0] + (down >> 3 & 1u)) & 0xFFFF, color = (one[1] * (r[3] & 0x100 ? 2u : 8u) & SHADES) * 16;
			const uint8_t* const from = t->dots + (size_t) (tile % TILES) * TILE + down % HIGH * WIDE;
			count = t->width - x < WIDE - (int) in ? t->width - x : WIDE - (int) in;
			uint64_t halves[2];
			memcpy(halves, from, sizeof(halves));
			if (!(halves[0] | halves[1])) {
				continue;
			}
			for (int i = 0; count == WIDE && i < WIDE; i += 8) {
				Dots const eight = dotsWide(from + i);
				dotsStore(line + x + i, dotsPick((Dots) (eight != 0), (eight + (uint16_t) color) & COLORS, dotsLoad(line + x + i)));
			}
			for (int i = 0; count < WIDE && i < count; i++) {
				unsigned const dot = from[in + (unsigned) i];
				line[x + i] = dot ? (uint16_t) ((color + dot) & COLORS) : line[x + i];
			}
		}
	}
}

// --- The sprites ---

struct Piece {
	uint32_t tile, color;
	bool across, upsideDown;
};

// MAME's way with a tile: a size of whole dots, and steps of 1/65536 of one through it
static void tileDraw(const struct Target* t, const struct Piece* p, uint32_t tile, int x, int y, uint32_t scaleX, uint32_t scaleY) {
	int const width = (int) ((scaleX * WIDE + 0x8000) >> 16), height = (int) ((scaleY * HIGH + 0x8000) >> 16);
	if (width < 1 || height < 1) {
		return;
	}
	int const stepX = (WIDE << 16) / width, stepY = (HIGH << 16) / height;
	const uint8_t* const dots = t->dots + (size_t) (tile % TILES) * TILE;
	for (int j = y < t->from ? t->from - y : 0; j < height && y + j < t->to; j++) {
		const uint8_t* const row = dots + ((p->upsideDown ? height - 1 - j : j) * stepY >> 16) * WIDE;
		uint16_t* const line = t->picture + (size_t) (y + j) * t->pitch;
		for (int i = x < 0 ? -x : 0; i < width && x + i < t->width; i++) {
			unsigned const dot = row[(p->across ? width - 1 - i : i) * stepX >> 16];
			if (dot) {
				line[x + i] = (uint16_t) ((p->color * 64 + dot) & COLORS);
			}
		}
	}
}

static void piecesDraw(const struct Target* t, const struct Piece* p, int x, int y, int columns, int rows, unsigned zoom) {
	int const across = (int) (((zoom & 0xFF) + 1) << 16) / columns, down = (int) (((zoom >> 8) + 1) << 16) / rows;
	uint32_t scaleX = (uint32_t) across / WIDE, scaleY = (uint32_t) down / HIGH, tile = p->tile;
	scaleX += scaleX & 0xFFFF ? 0x10000 / WIDE : 0, scaleY += scaleY & 0xFFFF ? 0x10000 / HIGH : 0;  // (no gaps between the tiles)
	for (int i = 0; i < columns; i++) {
		for (int j = 0; j < rows; j++, tile++) {
			int const left = p->across ? columns - 1 - i : i, top = p->upsideDown ? rows - 1 - j : j;
			tileDraw(t, p, tile, (x * 0x10000 + left * across) / 0x10000, (y * 0x10000 + top * down) / 0x10000, scaleX, scaleY);
		}
	}
}

// A sprite's size is given in dots of the picture, whatever number of tiles it has
static void wholeDraw(const struct Target* t, const struct Piece* p, int x, int y, int columns, int rows, unsigned zoom) {
	int const width = (int) (zoom & 0xFF) + 1, height = (int) (zoom >> 8) + 1, first = x < 0 ? -x : 0, end = t->width - x < width ? t->width - x : width;
	uint8_t across[256];                              // each dot's place in the piece, which is the same on all lines
	for (int i = first; i < end; i++) {
		across[i] = (uint8_t) ((p->across ? width - 1 - i : i) * columns * WIDE / width);
	}
	uint16_t const color = (uint16_t) (p->color * 64);
	for (int j = y < t->from ? t->from - y : 0; j < height && y + j < t->to; j++) {
		unsigned const down = (unsigned) ((p->upsideDown ? height - 1 - j : j) * rows * HIGH / height);
		uint16_t* const line = t->picture + (size_t) (y + j) * t->pitch + x;
		for (int i = first; i < end;) {
			unsigned const column = across[i] / WIDE;
			uint32_t const tile = p->tile + column * (unsigned) rows + down / HIGH;
			const uint8_t* const from = t->dots + (size_t) (tile % TILES) * TILE + down % HIGH * WIDE;
			uint64_t halves[2];
			memcpy(halves, from, sizeof(halves));
			bool const some = halves[0] | halves[1];
			if (some && width == columns * WIDE && i + WIDE <= end && across[i] % WIDE == (p->across ? WIDE - 1 : 0)) {  // in its own size
				for (unsigned half = 0; half < 2; half++) {
					Dots const eight = dotsTurned(from + 8 * (half ^ p->across), p->across);
					dotsStore(line + i + 8 * half, dotsPick((Dots) (eight != 0), (eight + color) & COLORS, dotsLoad(line + i + 8 * half)));
				}
				i += WIDE;
				continue;
			}
			for (; i < end && across[i] / WIDE == column; i++) {
				unsigned const dot = some ? from[across[i] % WIDE] : 0;
				line[i] = dot ? (uint16_t) ((color + dot) & COLORS) : line[i];
			}
		}
	}
}

static int withSign(unsigned n) {  // ten bits
	return (int) (n & 0x1FF) - (int) (n & 0x200);
}

static void groupDraw(const struct St0020* s, const struct Target* t, const uint16_t* group, unsigned priority) {
	enum { MOST = 0x101, NARROW = 0x400 };
	for (unsigned i = 0; i < group[3] % MOST; i++) {
		const uint16_t* const one = &s->sprites[((group[2] & 0x7FFFu) * 8 + 8 * i) % ST0020_SPRITES];
		if ((one[5] >> 4 & 15) != priority) {
			break;
		}
		unsigned const color = one[1] & NARROW ? one[1] & 0x3FFu : (one[1] & 0x3FFu) * 4, wide = 1u << (one[5] & 3);
		struct Piece const p = { one[0], color & 0x1FF, one[1] & 0x8000, one[1] & 0x4000 };
		(arcMameLike ? piecesDraw : wholeDraw)(t, &p, withSign((unsigned) one[2] + group[0]), -withSign((unsigned) one[3] + group[1]),
			(int) (wide + 1) / 2, 1 << (one[5] >> 2 & 3), one[4]);
	}
}

void st0020Draw(const struct St0020* s, const uint8_t* dots, int width, int from, int to, uint16_t* picture, size_t pitch) {
	enum { GROUPS = 0x2000 / 8, LAST = 0x8000 };
	struct Target const t = { dots, picture, pitch, width, from, to };
	for (int priority = 0x3F; priority >= 0; priority--) {
		for (unsigned n = 0; n < 4; n++) {
			unsigned const mode = s->regs[4 * n + 2];
			if (mode & 1 && (int) (mode >> 6 & 0x3F) == priority) {
				mapDraw(s, &t, n);
			}
		}
	}
	for (unsigned priority = 0; priority < 16; priority++) {
		for (unsigned i = 0; i < GROUPS && !(s->sprites[4 * i + 2] & LAST); i++) {
			groupDraw(s, &t, &s->sprites[4 * i], priority);
		}
	}
}
