/* Copyright (c) Nicola Salmoria, Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0180vcu.cpp (BSD-3-Clause) and taito/taito_b_v.cpp (GPL-2.0-or-later). */

#include "tc0180vcu.h"

#include <stdlib.h>
#include <string.h>

enum { FRONT_PAGES, BACK_PAGES, BANDS, TEXT_BANKS = 4, TEXT_PAGE = 6, LOOK = 7 };  // its registers, each the upper byte of a word
enum { KEEP = 0x01, SPRITES_ABOVE = 0x08, TURNED = 0x10, SHOWS = 0x20, PAGE = 0x40, PAGE_FIXED = 0x80 };
enum { SPRITE_WORDS = 8, SPRITES_END = 0x1980 / 2, SCROLL = 0x3800 / 2, BOTTOM = TC0180_TOP + TC0180_HEIGHT, DOTS_COLOR = 0x800 };

bool tc0180RomSet(struct Tc0180Rom* rom, uint8_t* data, size_t size) {
	size_t const half = size / 2;
	uint8_t* const from = malloc(size);
	if (!from) {
		return false;
	}
	memcpy(from, data, size);
	for (size_t i = 0; i + 1 < half; i += 2) {  // a plane is a byte: two in one half, two in the other
		uint32_t row = 0;
		for (unsigned x = 0; x < 8; x++) {
			unsigned const bit = 7 - x;
			uint32_t const dot = (from[i] >> bit & 1u) << 3 | (from[i + 1] >> bit & 1u) << 2 | (from[half + i] >> bit & 1u) << 1 | (from[half + i + 1] >> bit & 1u);
			row |= dot << (4 * x);
		}
		memcpy(data + 2 * i, &row, 4);
	}
	free(from);
	rom->rows = (const uint32_t*) (void*) data;
	rom->small = (uint32_t) (size / 32), rom->large = (uint32_t) (size / 128);
	return true;
}

void tc0180Power(struct Tc0180* v) {
	memset(v, 0, sizeof(*v));
}

void tc0180Loaded(struct Tc0180* v) {
	v->page &= 1;
}

static uint8_t reg(const struct Tc0180* v, unsigned n) {
	return (uint8_t) (v->control[n] >> 8);
}

void tc0180Write(struct Tc0180* v, unsigned n, uint16_t data, uint16_t mask) {
	v->control[n] = (uint16_t) ((v->control[n] & ~mask) | (data & mask));
	if (n == LOOK && (reg(v, LOOK) & PAGE_FIXED)) {
		v->page = !(reg(v, LOOK) & PAGE);
	}
}

uint16_t tc0180FrameRead(const struct Tc0180* v, unsigned n) {
	const uint16_t* const at = &v->frame[n >> 16 & 1][n >> 8 & 255][(n & 255) * 2];
	return (uint16_t) (at[0] << 8 | at[1]);
}

void tc0180FrameWrite(struct Tc0180* v, unsigned n, uint16_t data, uint16_t mask) {
	uint16_t* const at = &v->frame[n >> 16 & 1][n >> 8 & 255][(n & 255) * 2];
	at[0] = mask & 0xFF00 ? data >> 8 : at[0];
	at[1] = mask & 0xFF ? data & 0xFF : at[1];
}

// 16 dots of a 16x16 tile
static uint64_t tileRow(const struct Tc0180Rom* rom, uint32_t code, unsigned row, bool turned) {
	const uint32_t* const at = rom->rows + (size_t) (code % rom->large) * 32 + (row & 8) * 2 + (row & 7);
	uint64_t dots = at[0] | (uint64_t) at[8] << 32;
	if (turned) {
		dots = __builtin_bswap64(dots);
		dots = (dots >> 4 & 0x0F0F0F0F0F0F0F0F) | (dots & 0x0F0F0F0F0F0F0F0F) << 4;
	}
	return dots;
}

// --- The sprites ---

static void sprite(struct Tc0180* v, const struct Tc0180Rom* rom, uint16_t code, uint16_t look, int x, int y, int width, int height) {
	if (width < 1 || height < 1) {
		return;
	}
	int const left = x < 0 ? 0 : x, right = x + width > TC0180_WIDTH ? TC0180_WIDTH : x + width;
	int const top = y < TC0180_TOP ? TC0180_TOP : y, bottom = y + height > BOTTOM ? BOTTOM : y + height;
	unsigned const stepX = (16u << 16) / (unsigned) width, stepY = (16u << 16) / (unsigned) height;
	uint16_t const color = (uint16_t) ((look & 0x3F) << 4);
	for (int line = top; line < bottom && left < right; line++) {
		unsigned const down = (unsigned) (look & 0x8000 ? height - 1 - (line - y) : line - y);
		uint64_t const dots = tileRow(rom, code, down * stepY >> 16, false);
		uint16_t* const to = v->frame[v->page][line];
		for (int i = left; i < right && dots; i++) {
			unsigned const along = (unsigned) (look & 0x4000 ? width - 1 - (i - x) : i - x);
			unsigned const dot = dots >> (4 * (along * stepX >> 16)) & 15;
			to[i] = dot ? (uint16_t) (color | dot) : to[i];
		}
	}
}

static int signed10(uint16_t x) {
	return (int) ((x & 0x3FFu) ^ 0x200) - 0x200;
}

// From the last to the first, each over those before. Several can make a big one, column after column, each with a share of its size.
static void sprites(struct Tc0180* v, const struct Tc0180Rom* rom) {
	int fromX = 0, fromY = 0, column = 0, row = 0, columns = 0, rows = 0, smallerX = 0, smallerY = 0;
	bool big = false;
	for (int at = SPRITES_END - SPRITE_WORDS; at >= 0; at -= SPRITE_WORDS) {
		const uint16_t* const s = v->second + at;
		int x = signed10(s[2]), y = signed10(s[3]);
		if (s[5] && !big) {
			big = true;
			columns = s[5] >> 8, rows = s[5] & 0xFF, column = row = 0;
			fromX = x, fromY = y;
			smallerX = s[4] >> 8, smallerY = s[4] & 0xFF;
		}
		int lessX = s[4] >> 8, lessY = s[4] & 0xFF;
		int width = (0x100 - lessX) / 16, height = (0x100 - lessY) / 16;
		if (big) {
			lessX = smallerX, lessY = smallerY;
			x = fromX + (column * (0xFF - lessX) + 15) / 16, y = fromY + (row * (0xFF - lessY) + 15) / 16;
			width = fromX + ((column + 1) * (0xFF - lessX) + 15) / 16 - x, height = fromY + ((row + 1) * (0xFF - lessY) + 15) / 16 - y;
			if (++row > rows) {
				row = 0;
				big = ++column <= columns;
			}
		}
		if (!lessX && !lessY) {
			width = height = 16;
		}
		sprite(v, rom, s[0], s[1], x, y, width, height);
	}
}

void tc0180Blank(struct Tc0180* v, const struct Tc0180Rom* rom) {
	uint8_t const look = reg(v, LOOK);
	for (int y = TC0180_TOP; y < BOTTOM && !(look & KEEP); y++) {
		memset(v->frame[v->page][y], 0, TC0180_WIDTH * sizeof(uint16_t));
	}
	v->page ^= !(look & PAGE_FIXED);
	sprites(v, rom);
}

// --- The picture ---

static void tiles(const struct Tc0180* v, const struct Tc0180Rom* rom, bool back, unsigned y, uint16_t* line) {
	unsigned const lines = 256u - reg(v, BANDS + back), band = y / lines;
	if (band >= 256 / lines) {
		return;
	}
	const uint16_t* const scroll = v->second + SCROLL + 0x200 * back + band * 2 * lines;
	unsigned const fromX = (0u - scroll[0]) & 1023, fromY = (y - scroll[1]) & 1023;
	uint8_t const pages = reg(v, back ? BACK_PAGES : FRONT_PAGES);
	const uint16_t* const codes = v->ram + (pages & 7u) * 0x1000 + (fromY >> 4) * 64;
	const uint16_t* const looks = v->ram + (pages >> 4 & 7u) * 0x1000 + (fromY >> 4) * 64;
	unsigned const first = back ? rom->back : rom->front;
	for (int x = -(int) (fromX & 15), n = (int) (fromX >> 4); x < TC0180_WIDTH; x += 16, n = (n + 1) & 63) {
		uint16_t const look = looks[n];
		uint64_t const dots = tileRow(rom, codes[n], look & 0x80 ? ~fromY & 15 : fromY & 15, look & 0x40);
		uint16_t const color = (uint16_t) (((first + (look & 0x3F)) & 0xFF) << 4);
		for (int i = x < 0 ? -x : 0; i < 16 && x + i < TC0180_WIDTH && (back || dots); i++) {
			unsigned const dot = dots >> (4 * i) & 15;
			line[x + i] = back || dot ? (uint16_t) (color | dot) : line[x + i];
		}
	}
}

static void text(const struct Tc0180* v, const struct Tc0180Rom* rom, unsigned y, uint16_t* line) {
	const uint16_t* const row = v->ram + (reg(v, TEXT_PAGE) & 15u) * 0x800 + (y >> 3) * 64;
	for (unsigned n = 0; n < TC0180_WIDTH / 8; n++) {
		uint32_t const code = (row[n] & 0x7FFu) | (uint32_t) reg(v, TEXT_BANKS + (row[n] >> 11 & 1)) << 11;
		uint32_t const dots = rom->rows[(size_t) (code % rom->small) * 8 + (y & 7)];
		uint16_t const color = (uint16_t) (((rom->text + (row[n] >> 12)) & 0xFF) << 4);
		for (unsigned i = 0; i < 8 && dots; i++) {
			unsigned const dot = dots >> (4 * i) & 15;
			line[n * 8 + i] = dot ? (uint16_t) (color | dot) : line[n * 8 + i];
		}
	}
}

// Those with bit 4 as told, or all
static void page(const struct Tc0180* v, const struct Tc0180Rom* rom, unsigned y, uint16_t mask, uint16_t as, uint16_t* line) {
	const uint16_t* const from = v->frame[v->page][y];
	for (unsigned x = 0; x < TC0180_WIDTH; x++) {
		line[x] = from[x] && (from[x] & mask) == as ? (uint16_t) ((rom->sprites * 16 + from[x]) & 0xFFF) : line[x];
	}
}

static void dotsLine(const struct Tc0180Dots* d, unsigned y, uint16_t* line) {
	const uint16_t* const from = d->ram + ((y - 16 + d->scroll[2]) & 511) * 512;
	for (unsigned x = 0; x < TC0180_WIDTH; x++) {
		uint8_t const dot = (uint8_t) from[(x + 2u * d->scroll[1]) >> 1 & 511];
		line[x] = dot ? DOTS_COLOR | dot : line[x];
	}
}

void tc0180Draw(const struct Tc0180* v, const struct Tc0180Rom* rom, const struct Tc0180Dots* dots, uint16_t to[TC0180_HEIGHT][TC0180_WIDTH]) {
	uint8_t const look = reg(v, LOOK);
	if (!(look & SHOWS)) {
		memset(to, 0, sizeof(uint16_t) * TC0180_HEIGHT * TC0180_WIDTH);
		return;
	}
	for (unsigned y = TC0180_TOP; y < BOTTOM; y++) {
		uint16_t line[TC0180_WIDTH] = { 0 };
		tiles(v, rom, true, y, line);
		if (!(look & SPRITES_ABOVE)) {
			page(v, rom, y, 0x10, 0x10, line);
		}
		tiles(v, rom, false, y, line);
		if (dots && (dots->scroll[0] & 0x5800) == 0x5000) {
			dotsLine(dots, y, line);
		}
		page(v, rom, y, look & SPRITES_ABOVE ? 0 : 0x10, 0, line);
		text(v, rom, y, line);
		uint16_t* const row = to[look & TURNED ? BOTTOM - 1 - y : y - TC0180_TOP];
		for (unsigned x = 0; x < TC0180_WIDTH; x++) {
			row[x] = line[look & TURNED ? TC0180_WIDTH - 1 - x : x];
		}
	}
}

void tc0180Front(const struct Tc0180* v, const struct Tc0180Rom* rom, bool sprites, uint16_t to[TC0180_HEIGHT][TC0180_WIDTH]) {
	uint8_t const look = reg(v, LOOK);
	memset(to, 0, sizeof(uint16_t) * TC0180_HEIGHT * TC0180_WIDTH);
	for (unsigned y = TC0180_TOP; y < BOTTOM && look & SHOWS; y++) {
		uint16_t line[TC0180_WIDTH] = { 0 };
		if (sprites) {
			page(v, rom, y, look & SPRITES_ABOVE ? 0 : 0x10, 0, line);
		}
		text(v, rom, y, line);
		uint16_t* const row = to[look & TURNED ? BOTTOM - 1 - y : y - TC0180_TOP];
		for (unsigned x = 0; x < TC0180_WIDTH; x++) {
			row[x] = line[look & TURNED ? TC0180_WIDTH - 1 - x : x];
		}
	}
}
