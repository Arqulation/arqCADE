/* Copyright (c) David Haywood, Xing Xing, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2_v.cpp and pgm2.cpp (BSD-3-Clause). */

#include "pgm2video.h"
#include "../simd.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { NO_DOT = 0x8000, BEHIND = 0x1000, COLUMNS = 32 };

// --- The ROMs ---

static uint8_t bitsTurned(uint8_t byte) {
	return (uint8_t) ((byte * 0x0202020202ull & 0x010884422010ull) % 1023);
}

// The masks: each longword is xored by its address, and each of its bytes has its bits in the reverse order.
static void masksDecode(uint8_t* data, uint32_t size) {
	static const uint16_t low[11] = { 0x9004, 0x0028, 0x0182, 0x0010, 0x2040, 0x0801, 0x0000, 0x0000, 0x4000, 0x0600, 0x0000 };
	static const uint16_t high[11] = { 0x0010, 0x2004, 0x0801, 0x0300, 0x0080, 0x0020, 0x4008, 0x1002, 0x0400, 0x0040, 0x8000 };
	static uint8_t with[1 << 11][4];
	static uint8_t turned[256];
	for (unsigned i = 0; i < 256; i++) {
		turned[i] = bitsTurned((uint8_t) i);
	}
	for (unsigned i = 0; i < 1 << 11; i++) {
		uint32_t x = 0;
		for (unsigned bit = 0; bit < 11; bit++) {
			x ^= i >> bit & 1 ? low[bit] | (uint32_t) high[bit] << 16 : 0;
		}
		for (unsigned n = 0; n < 4; n++) {
			with[i][n] = (uint8_t) (x >> 8 * n);
		}
	}
	for (uint32_t i = 0; i + 4 <= size; i += 4) {
		const uint8_t* const x = with[i / 4 & 0x7FF];
		uint8_t* const p = data + i;
		for (unsigned n = 0; n < 4; n++) {
			p[n] = turned[p[n] ^ x[n]];
		}
	}
}

// The colors: two of six bits in each halfword, whose upper and lower three bits lie crosswise.
static void colorsDecode(uint8_t* data, uint32_t size) {
	for (uint32_t i = 0; i + 2 <= size; i += 2) {
		unsigned const a = data[i], b = data[i + 1];
		if (a | b) {  // (what isn't there stays untouched)
			data[i] = (uint8_t) ((b & 7) << 3 | (a & 7) | (a & 0xC0));
			data[i + 1] = (uint8_t) ((b & 0x38) | (a >> 3 & 7) | (b & 0xC0));
		}
	}
}

// What was read from a board that had deciphered it all: a text dot is a byte, and the masks' longwords have their highest byte last.
static void plainPack(struct Pgm2Rom* rom) {
	for (uint32_t i = 0; i < rom->tilesSize / 2; i++) {
		rom->tiles[i] = (uint8_t) ((rom->tiles[2 * i] & 15) | rom->tiles[2 * i + 1] << 4);
	}
	rom->tilesSize /= 2;
	for (uint32_t i = 0; i + 4 <= rom->masksSize; i += 4) {
		uint8_t* const p = rom->masks + i;
		uint8_t const four[4] = { p[3], p[2], p[1], p[0] };
		memcpy(p, four, sizeof(four));
	}
}

void pgm2RomDecode(struct Pgm2Rom* rom) {
	if (rom->plain) {
		plainPack(rom);
		return;
	}
	masksDecode(rom->masks, rom->masksSize);
	colorsDecode(rom->colors, rom->colorsSize);
}

// --- The sprites ---

struct Target {
	uint16_t* dots;
	int wide, high;
};
struct Across {                  // how a sprite's 32 columns of each longword lie on the screen
	uint8_t times[COLUMNS], from[COLUMNS];
	int all;
};

static uint32_t maskAt(const struct Pgm2Rom* rom, uint32_t at, uint32_t key) {
	uint32_t const end = rom->masksSize - 1;
	key = rom->plain ? 0 : key;
	return ((uint32_t) rom->masks[at & end] << 24 | (uint32_t) rom->masks[(at + 1) & end] << 16 | (uint32_t) rom->masks[(at + 2) & end] << 8 | rom->masks[(at + 3) & end]) ^ key;
}

static uint32_t reversed(uint32_t value) {
	value = (value >> 1 & 0x55555555) | (value & 0x55555555) << 1;
	value = (value >> 2 & 0x33333333) | (value & 0x33333333) << 2;
	value = (value >> 4 & 0x0F0F0F0F) | (value & 0x0F0F0F0F) << 4;
	return __builtin_bswap32(value);
}

// `count` dots that lie side by side in the ROM and on the screen, there from the lowest column on; turned: the ROM's last one first
static void run(uint16_t* to, const uint8_t* from, int count, bool turned, uint16_t color) {
	int i = 0;
	for (; i + 8 <= count; i += 8) {
		dotsStore(to + i, (dotsTurned(turned ? from + count - 8 - i : from + i, turned) & 0x3F) | color);
	}
	for (; i < count; i++) {
		to[i] = (uint16_t) (color | (from[turned ? count - 1 - i : i] & 0x3F));
	}
}

static void sprite(const uint32_t* s, const uint32_t* zoom, uint32_t key, const struct Pgm2Rom* rom, const struct Target* t) {
	uint32_t const place = s[0], shape = s[1];
	int const x = (int) ((place & 0x7FF) ^ 0x400) - 0x400;
	int y = (int) ((place >> 11 & 0x7FF) ^ 0x400) - 0x400;
	uint16_t const color = (uint16_t) ((place >> 22 & 0x3F) << 6 | (place >> 31 ? BEHIND : 0));
	unsigned const words = shape & 0x3F, lines = shape >> 6 & 0x1FF, zoomX = shape >> 16 & 0x7F, zoomY = shape >> 24 & 0x7F;
	bool const flip = shape >> 23 & 1, backwards = shape >> 31;  // backwards: the whole sprite from its last dot on
	uint32_t const moreX = backwards ? reversed(zoom[zoomX]) : zoom[zoomX], moreY = zoom[zoomY];
	unsigned const growX = zoomX >> 5, growY = zoomY >> 5;       // (0: it shrinks, by the columns and lines that have no bit in the table)
	bool const left = flip != backwards;
	uint32_t const step = backwards ? 0xFFFFFFFF : 1;
	uint32_t mask = (s[2] << 1) - (backwards ? 2 : 0), dot = s[3];
	struct Across across;
	int first = 0;
	across.all = 0;
	for (unsigned c = 0; c < COLUMNS; c++) {
		across.times[c] = (uint8_t) (growX + (moreX >> (31 - c) & 1)), across.from[c] = (uint8_t) across.all;
		across.all += across.times[c];
	}
	bool const plain = growX ? growX == 1 && !moreX : moreX == 0xFFFFFFFF;  // every column once
	if (left) {  // (MAME leaves the full columns of a sprite that grows out of this)
		first = __builtin_popcount(moreX) * (int) words - 1;
	}
	for (unsigned line = 0; line < lines; line++) {
		unsigned const more = moreY >> (line & 31) & 1, times = growY ? growY + more : 1;
		for (unsigned n = 0; n < words; n++, mask += step * 4) {
			uint32_t const bits = maskAt(rom, mask, key), from = dot;
			uint32_t const columns = backwards ? reversed(bits) : bits;
			dot += step * (uint32_t) __builtin_popcount(bits);
			for (unsigned again = 0; again < times; again++) {
				int const row = y + (int) again;
				if (row < 0 || row >= t->high) {
					continue;
				}
				uint16_t* const to = t->dots + row * PGM2_WIDE;
				uint32_t color1 = from;
				if (plain) {
					for (uint32_t rest = columns; rest;) {
						int const c = __builtin_clz(rest), length = ~(rest << c) ? __builtin_clz(~(rest << c)) : (int) COLUMNS;
						uint32_t const lowest = backwards ? color1 - (uint32_t) length + 1 : color1, place1 = lowest & (rom->colorsSize - 1);
						int const at = (int) n * COLUMNS + c, column = left ? x + first - at - length + 1 : x + at;
						int const before = column < 0 ? -column : 0, after = column + length > t->wide ? column + length - t->wide : 0;
						bool const turned = left != backwards;
						if (before + after < length) {
							if (place1 + (uint32_t) length <= rom->colorsSize) {
								run(to + column + before, rom->colors + place1 + (turned ? after : before), length - before - after, turned, color);
							} else {
								for (int i = before; i < length - after; i++) {  // (around the ROM's end)
									uint32_t const which = lowest + (uint32_t) (turned ? length - 1 - i : i);
									to[column + i] = (uint16_t) (color | (rom->colors[which & (rom->colorsSize - 1)] & 0x3F));
								}
							}
						}
						color1 += step * (uint32_t) length;
						rest &= c + length < COLUMNS ? 0xFFFFFFFFu >> (c + length) : 0;
					}
					continue;
				}
				for (uint32_t rest = columns; rest; color1 += step) {
					unsigned const c = (unsigned) __builtin_clz(rest);
					uint16_t const value = (uint16_t) (color | (rom->colors[color1 & (rom->colorsSize - 1)] & 0x3F));
					int at = (int) n * across.all + across.from[c];
					rest &= ~(0x80000000u >> c);
					for (unsigned i = across.times[c]; i; i--, at++) {
						int const column = left ? x + first - at : x + at;
						if (column >= 0 && column < t->wide) {
							to[column] = value;
						}
					}
				}
			}
		}
		y += (int) (growY ? times : more);
	}
}

static void sprites(const struct Pgm2Video* v, const struct Pgm2Rom* rom, const struct Target* t) {
	unsigned end = 0;
	for (int i = 0; i < PGM2_WIDE * t->high; i++) {
		t->dots[i] = NO_DOT;
	}
	while (end < PGM2_LIST / 4 && !(v->shownList[end + 2] >> 31)) {
		end += 4;
	}
	for (unsigned i = 0; end < PGM2_LIST / 4 && i < end; i += 4) {
		if (!(v->shownList[i] >> 30 & 1)) {  // (this bit switches a sprite off)
			sprite(v->shownList + i, v->shownZoom, v->shownKey, rom, t);
		}
	}
}

void pgm2Latch(struct Pgm2Video* v) {
	memcpy(v->shownList, v->list, sizeof(v->list));
	memcpy(v->shownZoom, v->zoom, sizeof(v->zoom));
	v->shownKey = reversed(v->regs[PGM2_SPRITE_KEY] ^ 0x90055555);
}

// --- The tiles, and the picture ---

enum { BACK_MAP = 64, BACK_DOTS = 32, TEXT_MAP = 96, TEXT_MAP_HIGH = 64, TEXT_DOTS = 8, FLIP_Y = 1 << 23, FLIP_X = 1 << 24, CODE = 0x3FFFF };

// A line is made of the places its dots have among the colors, which lie one behind the other: the sprites', the background's and the text's. It has room
// for a tile on either side, so that none has to be cut.
enum { LIST_AT = 0, BACK_AT = PGM2_LIST_COLORS / 4, TEXT_AT = BACK_AT + PGM2_BACK_COLORS / 4, ROOM = BACK_DOTS };
_Static_assert(offsetof(struct Pgm2Video, backColors) == offsetof(struct Pgm2Video, listColors) + BACK_AT * sizeof(uint32_t), "the background's colors follow the sprites'");
_Static_assert(offsetof(struct Pgm2Video, textColors) == offsetof(struct Pgm2Video, listColors) + TEXT_AT * sizeof(uint32_t), "the text's colors follow the background's");

static void over(uint16_t* to, Dots dots, uint16_t first) {
	dotsStore(to, dotsPick((Dots) (dots != 0), dots + first, dotsLoad(to)));
}

static void backLine(const struct Pgm2Video* v, const struct Pgm2Rom* rom, unsigned y, unsigned wide, uint16_t* to) {
	uint32_t const scroll = v->regs[PGM2_BACK_SCROLL], tiles = rom->backsSize / (BACK_DOTS * BACK_DOTS);
	unsigned const row = (y + (scroll >> 16)) & (32 * BACK_DOTS - 1), column = (scroll & 0xFFFF) + (v->lines[y >> 1] >> (y & 1) * 16 & 0xFFFF);
	int x = -(int) (column % BACK_DOTS);
	for (unsigned n = column / BACK_DOTS; x < (int) wide; n++, x += BACK_DOTS) {
		uint32_t const tile = v->back[row / BACK_DOTS * BACK_MAP + n % BACK_MAP];
		const uint8_t* const from = rom->backs + (tile & CODE) % tiles * (BACK_DOTS * BACK_DOTS) + (row % BACK_DOTS ^ (tile & FLIP_Y ? 31 : 0)) * BACK_DOTS;
		uint16_t const first = (uint16_t) (BACK_AT + (tile >> 18 & 15) * 0x80);
		bool const flip = tile & FLIP_X;
		for (int i = 0; i < BACK_DOTS; i += 8) {
			uint64_t eight;
			memcpy(&eight, from + (flip ? BACK_DOTS - 8 - i : i), sizeof(eight));
			eight &= 0x7F7F7F7F7F7F7F7F;
			if (eight) {
				over(to + x + i, dotsBytes(flip ? __builtin_bswap64(eight) : eight), first);
			}
		}
	}
}

static void textLine(const struct Pgm2Video* v, const struct Pgm2Rom* rom, unsigned y, unsigned wide, uint16_t* to) {
	uint32_t const scroll = v->regs[PGM2_TEXT_SCROLL], tiles = rom->tilesSize / (TEXT_DOTS * TEXT_DOTS / 2);
	unsigned const row = (y + (scroll >> 16)) % (TEXT_MAP_HIGH * TEXT_DOTS), column = (scroll & 0xFFFF) % (TEXT_MAP * TEXT_DOTS);
	int x = -(int) (column % TEXT_DOTS);
	for (unsigned n = column / TEXT_DOTS; x < (int) wide; n++, x += TEXT_DOTS) {
		uint32_t const tile = v->text[row / TEXT_DOTS * TEXT_MAP + n % TEXT_MAP];
		const uint8_t* const p = rom->tiles + ((tile & CODE) % tiles * TEXT_DOTS + (row % TEXT_DOTS ^ (tile & FLIP_Y ? 7 : 0))) * (TEXT_DOTS / 2);
		uint32_t const dots = p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
		if (dots) {
			over(to + x, dotsOf(dots, tile & FLIP_X), (uint16_t) (TEXT_AT + (tile >> 18 & 31) * 16));
		}
	}
}

// The sprites' dots of one priority, over what is there, or over the background's first color
static void spriteLine(const uint16_t* dots, uint16_t behind, unsigned wide, bool bottom, uint16_t* to) {
	Dots const none = { BACK_AT, BACK_AT, BACK_AT, BACK_AT, BACK_AT, BACK_AT, BACK_AT, BACK_AT };
	for (unsigned x = 0; x < wide; x += 8) {
		Dots const here = dotsLoad(dots + x);
		dotsStore(to + x, dotsPick((Dots) ((here & (NO_DOT | BEHIND)) == behind), (here & 0xFFF) + LIST_AT, bottom ? none : dotsLoad(to + x)));
	}
}

void pgm2Picture(const struct Pgm2Video* v, const struct Pgm2Rom* rom, unsigned wide, unsigned high, uint32_t* to) {
	static uint16_t dots[PGM2_WIDE * PGM2_HIGH];
	struct Target const target = { dots, (int) wide, (int) high };
	const uint32_t* const colors = (const uint32_t*) (const void*) ((const uint8_t*) v + offsetof(struct Pgm2Video, listColors));
	uint16_t room[ROOM + PGM2_WIDE + ROOM], *const line = room + ROOM;
	sprites(v, rom, &target);
	for (unsigned y = 0; y < high; y++, to += wide) {
		spriteLine(dots + y * PGM2_WIDE, BEHIND, wide, true, line);
		backLine(v, rom, y, wide, line);
		spriteLine(dots + y * PGM2_WIDE, 0, wide, false, line);
		textLine(v, rom, y, wide, line);
		for (unsigned x = 0; x < wide; x++) {
			to[x] = colors[line[x]] & 0xFFFFFF;
		}
	}
}
