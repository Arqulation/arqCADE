/* Copyright (c) Quench, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/gp9001.cpp (BSD-3-Clause). */

#include "gp9001.h"
#include "dots.h"

enum { MAP_MASK = 0x1FF, MAP_PRIORITY = 0xE000 };  // (of a map's four bits of priority the lowest doesn't count)
enum { SPRITE_CLOCKS = 8, PIECE_CLOCKS = 32, DRAWING_CLOCKS = GP9001_DOTS * GP9001_LINES };  // (as far as MAME's authors know)

// --- The dots ---

// A piece has eight lines of 16 bits in either half of the ROMs, a bit of each dot in every byte. They are put four bits to a dot with the
// leftmost lowest: the upper four lines in the first half, the lower four in the second.
void gp9001Load(struct Gp9001Rom* r, uint8_t* data, uint32_t size) {
	r->data = data, r->half = size / 2, r->count = size / 32;
	uint32_t spread[256];
	for (unsigned b = 0; b < 256; b++) {
		spread[b] = 0;
		for (unsigned x = 0; x < 8; x++) {
			spread[b] |= (uint32_t) (b >> (7 - x) & 1) << (4 * x);
		}
	}
	for (uint32_t at = 0; at + 16 <= r->half; at += 16) {
		const uint8_t *const low = data + at, *const high = low + r->half;
		uint32_t lines[8];
		for (unsigned y = 0; y < 8; y++) {
			lines[y] = spread[low[2 * y]] | spread[low[2 * y + 1]] << 1 | spread[high[2 * y]] << 2 | spread[high[2 * y + 1]] << 3;
		}
		memcpy(data + at, lines, 16);
		memcpy(data + r->half + at, lines + 4, 16);
	}
}

static inline uint32_t lineOf(const struct Gp9001Rom* r, uint32_t piece, unsigned y) {
	uint32_t dots;
	memcpy(&dots, r->data + (y & 4 ? r->half : 0) + piece * 16 + (y & 3) * 4, sizeof(dots));
	return dots;
}

static inline uint32_t banked(const struct Gp9001Rom* r, uint32_t piece) {
	piece = r->banks ? (uint32_t) r->banks[piece >> 15 & 7] << 15 | (piece & 0x7FFF) : piece;
	return piece < r->count ? piece : piece % r->count;
}

// --- The ports ---

void gp9001Power(struct Gp9001* v) {
	memset(v, 0, sizeof(*v));
}

void gp9001Loaded(struct Gp9001* v) {
	v->asks &= 1;
}

static uint16_t* word(struct Gp9001* v) {
	unsigned const at = v->at++ & 0x1FFF;
	return at < 0x1800 ? &v->maps[at >> 11][at & 0x7FF] : &v->list[at & (GP9001_LIST - 1)];
}

static unsigned counted(unsigned line) {
	return (line + 15) % GP9001_LINES;
}

uint16_t gp9001Read(struct Gp9001* v, enum Gp9001Port port, unsigned line) {
	return port == GP9001_RAM ? *word(v) : port == GP9001_VALUE ? counted(line) >= counted(GP9001_BLANK) : 0xFFFF;
}

void gp9001Write(struct Gp9001* v, enum Gp9001Port port, uint16_t data, uint16_t mask) {
	uint16_t* to = NULL;
	if (port == GP9001_AT) {
		to = &v->at;
	} else if (port == GP9001_RAM) {
		to = word(v);
	} else if (port == GP9001_REGISTER) {
		v->chosen = mask & 0xFF ? data & 0x8F : v->chosen;
	} else if ((v->chosen & 0x7F) < 8) {
		unsigned const n = v->chosen & 7;
		to = &v->scroll[n];
		v->turned = (uint8_t) ((v->turned & ~(1u << n)) | (v->chosen >> 7 & 1u) << n);
	} else if ((v->chosen & 0x7F) >= 0x0E) {
		v->asks = 0;
	}
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

// Three signals, low where they are active, and the line's number
uint16_t gp9001Beam(unsigned line, unsigned dot) {
	bool const across = dot > 325 && dot < 380, down = line >= 232 && line <= 245;
	unsigned const number = counted(line);
	return (uint16_t) (0xFF00 - (across ? 0x8000 : 0) - (down ? 0x4000 : 0) - (across || down ? 0x100 : 0) + (number < 0xFF ? number : 0xFF));
}

// --- The picture ---

static unsigned scrolled(const struct Gp9001* v, const struct Gp9001Rom* r, unsigned n) {
	return v->scroll[n] + (unsigned) (r->moved ? r->moved[n] : 0);
}

static void pieceDraw(const struct Gp9001Rom* r, uint32_t piece, uint16_t look, bool flipX, bool flipY, int x, int y, struct Gp9001Plane* to) {
	if (x <= -8 || x >= GP9001_WIDTH || y <= -8 || y >= GP9001_HEIGHT) {
		return;
	}
	for (unsigned line = 0; line < 8; line++) {
		uint32_t const dots = lineOf(r, piece, line);
		int const down = y + (int) (flipY ? 7 - line : line);
		if (dots && down >= 0 && down < GP9001_HEIGHT) {
			uint16_t* const at = &to->dots[down][GP9001_BESIDE + x];
			dotsStore(at, dotsOver(dotsOf(dots, flipX), look, dotsLoad(at)));
			to->used[down] = true;
		}
	}
}

// Where a sprite is on one axis: from 180 on (or 1C0, if it is drawn towards the start) it sticks out over the picture's start.
static int placeOf(unsigned at, bool flip, bool turned, int size) {
	int const place = (int) at - (flip ? 7 : 0), wraps = flip ? 0x1C0 : 0x180;
	int const wrapped = place >= wraps ? place - 0x200 : place;
	return turned ? size - wrapped : wrapped;
}

void gp9001Sprites(const struct Gp9001* v, const struct Gp9001Rom* r, const uint16_t list[GP9001_LIST], struct Gp9001Plane* to) {
	bool const turnX = v->turned >> 6 & 1, turnY = v->turned >> 7;
	unsigned const across = scrolled(v, r, 6) - (turnX ? 0x17B : 0x1CC), down = scrolled(v, r, 7) - (turnY ? 0x108 : 0x1EF);
	unsigned x = 0u - across, y = 0u - down;  // (of the sprite before, which one may be placed from)
	int clocks = DRAWING_CLOCKS;
	for (unsigned line = 0; line < GP9001_HEIGHT; line++) {
		if (to->used[line]) {
			memset(to->dots[line], 0, sizeof(to->dots[line]));
			to->used[line] = false;
		}
	}
	for (const uint16_t* s = list; s < list + GP9001_LIST; s += 4) {
		if ((clocks -= SPRITE_CLOCKS) < 0) {
			return;
		}
		if (!(s[0] & 0x8000)) {
			continue;
		}
		bool const follows = s[0] & 0x4000, flipX = s[0] & 0x1000, flipY = s[0] & 0x2000;
		x = ((s[2] >> 7) + (follows ? x : 0u - across)) & MAP_MASK;
		y = ((s[3] >> 7) + (follows ? y : 0u - down)) & MAP_MASK;
		int const left = placeOf(x, flipX, turnX, GP9001_WIDTH), top = placeOf(y, flipY, turnY, GP9001_HEIGHT);
		uint16_t const look = (uint16_t) ((s[0] & 0x0F00) << 4 | (s[0] >> 2 & 0x3F) << 4);
		uint32_t piece = banked(r, (uint32_t) (s[0] & 3) << 16 | s[1]);
		for (int j = 0; j <= (s[3] & 15); j++) {
			for (int i = 0; i <= (s[2] & 15); i++) {
				if ((clocks -= PIECE_CLOCKS) < 0) {
					return;
				}
				pieceDraw(r, piece, look, flipX != turnX, flipY != turnY, left + (flipX != turnX ? -8 : 8) * i, top + (flipY != turnY ? -8 : 8) * j, to);
				piece = piece + 1 < r->count ? piece + 1 : 0;
			}
		}
	}
}

// Over what is in a line that has GP9001_BESIDE dots more at both ends
static void mapLine(const struct Gp9001* v, const struct Gp9001Rom* r, unsigned map, unsigned y, uint16_t* to) {
	bool const turnX = v->turned >> (2 * map) & 1, turnY = v->turned >> (2 * map + 1) & 1;
	unsigned const across = scrolled(v, r, 2 * map), down = scrolled(v, r, 2 * map + 1);
	// (Turned, it is the last dot of the line that comes first.)
	unsigned x = (turnX ? across - 0x229 + 2 * map - GP9001_WIDTH : across - 0x1D6 - 2 * map) & MAP_MASK;
	unsigned const line = (turnY ? down - 0x211 - y : down - 0x1EF + y) & MAP_MASK;
	const uint16_t* const row = v->maps[map] + (line >> 4) * 64;
	uint16_t* at = to + (turnX ? GP9001_BESIDE + GP9001_WIDTH - 8 + (x & 7) : GP9001_BESIDE - (x & 7));
	for (unsigned i = 0; i <= GP9001_WIDTH / 8; i++, x += 8, at += turnX ? -8 : 8) {
		const uint16_t* const place = row + (x >> 4 & 31) * 2;
		uint32_t const dots = lineOf(r, banked(r, place[1] * 4u) + (x >> 3 & 1) + (line >> 2 & 2), line & 7);
		if (dots) {
			dotsStore(at, dotsOver(dotsOf(dots, turnX), (uint16_t) ((place[0] << 4 & MAP_PRIORITY) | (place[0] & 0x7F) << 4), dotsLoad(at)));
		}
	}
}

void gp9001Line(const struct Gp9001* v, const struct Gp9001Rom* r, const struct Gp9001Plane* sprites, unsigned y, uint16_t to[GP9001_WIDTH]) {
	uint16_t line[GP9001_BESIDE + GP9001_WIDTH + GP9001_BESIDE] = { 0 };
	for (unsigned map = 0; map < 3; map++) {
		mapLine(v, r, map, y, line);
	}
	if (!sprites->used[y]) {
		memcpy(to, line + GP9001_BESIDE, GP9001_WIDTH * sizeof(to[0]));
		return;
	}
	for (unsigned x = 0; x < GP9001_WIDTH; x += 8) {
		dotsStore(to + x, dotsOver(dotsLoad(&sprites->dots[y][GP9001_BESIDE + x]), 0, dotsLoad(line + GP9001_BESIDE + x)));
	}
}
