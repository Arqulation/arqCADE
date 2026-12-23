/* Copyright (c) Nicola Salmoria, Yochizo
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/tc0080vco.cpp and taito/taito_h_v.cpp (BSD-3-Clause). */

#include "tc0080vco.h"

#include <string.h>

enum {
	CHARS = 0, CHARS_HIGH = 0x10000 / 2, TEXT = 0x1000 / 2, CHAIN = 0, CHAIN_COLORS = 0x10000 / 2, CHAIN_FIRST = 0x1000,
	BACK = 0xC000 / 2, BACK_COLORS = 0x1C000 / 2, BACK_SIZE = 0x1000, LINE_SCROLL = 0x20000 / 2, SPRITES = TC0080_SPRITES / 2, REGS = TC0080_REGS / 2,
	AROUND = 1023, NORMAL = 0x3F7F, TURNED = 0x0C00, SPRITE_WORDS = 0x200, LATE_FROM = 0x1B0,
};

void tc0080RomSet(struct Tc0080Rom* rom, uint8_t* tiles, uint32_t size) {
	rom->tiles = (uint64_t*) (void*) tiles, rom->count = size / 128;
	for (uint32_t i = 0; i < size / 8; i++) {
		uint64_t dots = 0;
		for (unsigned b = 0; b < 8; b++) {
			dots = dots << 8 | tiles[8 * i + b];
		}
		rom->tiles[i] = dots;
	}
}

static uint64_t mirrored(uint64_t dots) {
	dots = __builtin_bswap64(dots);
	return (dots >> 4 & 0x0F0F0F0F0F0F0F0F) | (dots & 0x0F0F0F0F0F0F0F0F) << 4;
}

static uint64_t tileLine(const struct Tc0080Rom* rom, unsigned code, unsigned attribute, unsigned line) {
	uint64_t const dots = rom->tiles[(size_t) (code % rom->count) * 16 + (attribute & 0x80 ? 15 - line : line)];
	return attribute & 0x40 ? mirrored(dots) : dots;
}

// How far on in the background each dot or line of the screen is, in 1/65536; the numbers are MAME's authors'.
static uint32_t stepAcross(unsigned zoom) {
	return zoom < 63 ? (uint32_t) (((16 - (zoom + 2) / 8) << 3) - (zoom + 2) % 8) << 10 : 0x10000 - (zoom - 0x3F) * 256;
}

static uint32_t stepDown(unsigned zoom) {
	return zoom < 127 ? (uint32_t) (((16 - (zoom + 2) / 16) << 4) - (zoom + 2) % 16) << 9 : 0x10000 - (zoom - 0x7F) * 512;
}

static void backLine(const uint16_t* ram, const struct Tc0080Rom* rom, unsigned layer, unsigned row, uint32_t x, uint32_t step, int left, int right, bool whole, uint16_t* line) {
	const uint16_t* const codes = ram + BACK + layer * BACK_SIZE + (row >> 4) * 64;
	const uint16_t* const colors = ram + BACK_COLORS + layer * BACK_SIZE + (row >> 4) * 64;
	unsigned column = ~0u;
	uint64_t dots = 0;
	uint16_t color = 0;
	x += (uint32_t) left * step;
	for (int at = left; at < right; at++, x += step) {
		unsigned const across = x >> 16 & AROUND;
		if (across >> 4 != column) {
			column = across >> 4;
			color = (uint16_t) ((colors[column] & 0x1F) << 4);
			dots = tileLine(rom, codes[column] & 0x7FFF, colors[column], row & 15);
		}
		unsigned const dot = dots >> (4 * (across & 15)) & 15;
		if (dot || whole) {
			line[at] = color | (uint16_t) dot;
		}
	}
}

static void back(const uint16_t* ram, const struct Tc0080Rom* rom, unsigned layer, bool whole, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]) {
	const uint16_t* const regs = ram + REGS;
	bool const turned = regs[0] & TURNED, normal = regs[6 + layer] == NORMAL;
	uint32_t const across = normal ? 0x10000 : stepAcross(regs[6 + layer] >> 8), down = normal ? 0x10000 : stepDown(regs[6 + layer] & 0xFF);
	uint32_t const scrollX = regs[1 + layer], scrollY = regs[3 + layer];
	uint32_t x, y;
	if (!turned) {
		x = (0 - scrollX - 1) << 16, y = (scrollY - 1) << 16;
	} else {
		x = ((0x200 + scrollX) << 16) - (uint32_t) (rom->left + rom->right - 1) * (across - 0x10000);
		y = ((0 - scrollY - 2) << 16) - (uint32_t) (rom->top + rom->bottom - 1) * (down - 0x10000);
	}
	y += rom->top * down;
	for (int at = rom->top; at < rom->bottom; at++, y += down) {
		unsigned const row = y >> 16 & AROUND, own = turned ? AROUND - row : row;
		// (Only the first background's lines have a scroll of their own. MAME has a word for each two lines at its normal size, and for
		// each line at others.)
		unsigned const word = normal ? own >> 1 : own & 0x1FF;
		uint32_t const more = layer == 0 ? (uint32_t) ram[LINE_SCROLL + word] << 16 : 0;
		if (!turned) {
			backLine(ram, rom, layer, row, x - more, across, rom->left, rom->right, whole, picture[at]);
			continue;
		}
		static uint16_t line[TC0080_WIDTH];
		// The picture upside down: the same line, taken from its other end
		memcpy(line, picture[at], sizeof(line));
		for (int i = rom->left; i < rom->right; i++) {
			unsigned const from = (x - more + (uint32_t) i * across) >> 16 & AROUND, itsX = AROUND - from;
			unsigned const n = (own >> 4) * 64 + (itsX >> 4);
			uint16_t const attribute = ram[BACK_COLORS + layer * BACK_SIZE + n];
			unsigned const dot = tileLine(rom, ram[BACK + layer * BACK_SIZE + n] & 0x7FFF, attribute, own & 15) >> (4 * (itsX & 15)) & 15;
			line[i] = dot || whole ? (uint16_t) ((attribute & 0x1F) << 4 | dot) : line[i];
		}
		memcpy(picture[at], line, sizeof(line));
	}
}

static void text(const uint16_t* ram, const struct Tc0080Rom* rom, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]) {
	bool const turned = ram[REGS] & TURNED;
	for (int at = rom->top; at < rom->bottom; at++) {
		unsigned const row = (unsigned) (turned ? 511 - (at + 448) : at - 48) & 511;
		for (unsigned column = rom->left / 8; column < (rom->right + 7u) / 8; column++) {
			unsigned const its = turned ? 63 - column : column;
			uint16_t const two = ram[TEXT + (row >> 3) * 32 + (its >> 1)];
			unsigned const code = (its ^ turned) & 1 ? two & 0xFF : two >> 8;
			uint16_t const low = ram[CHARS + code * 8 + (row & 7)], high = ram[CHARS_HIGH + code * 8 + (row & 7)];
			for (unsigned x = 0; (low | (high & 0xFF)) && x < 8; x++) {
				unsigned const bit = turned ? x : 7 - x;
				unsigned const dot = (high >> bit & 1u) << 2 | (low >> (8 + bit) & 1u) << 1 | (low >> bit & 1u);
				if (dot) {
					picture[at][8 * column + x] = (uint16_t) (TC0080_TEXT_COLOR + dot);
				}
			}
		}
	}
}

void tc0080Layer(const uint16_t* ram, const struct Tc0080Rom* rom, unsigned layer, bool whole, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]) {
	if (layer == TC0080_TEXT) {
		text(ram, rom, picture);
	} else {
		back(ram, rom, layer, whole, picture);
	}
}

// --- The sprites ---

// (Hand-tuned by MAME's authors, from what the games look like)
static const uint8_t heights[128] = {
	0x00, 0x01, 0x01, 0x02, 0x02, 0x03, 0x04, 0x05, 0x06, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0A, 0x0B, 0x0B, 0x0C, 0x0C, 0x0D, 0x0E, 0x0E, 0x0F, 0x10, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x16,
	0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2A, 0x2B, 0x2C, 0x2E, 0x30, 0x31, 0x32, 0x34, 0x36, 0x37, 0x38, 0x3A, 0x3C, 0x3E, 0x3F,
	0x40, 0x41, 0x42, 0x42, 0x43, 0x43, 0x44, 0x44, 0x45, 0x45, 0x46, 0x46, 0x47, 0x47, 0x48, 0x49, 0x4A, 0x4A, 0x4B, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x4F, 0x50, 0x51, 0x51, 0x52, 0x53, 0x54, 0x55,
	0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x62, 0x63, 0x64, 0x66, 0x67, 0x68, 0x6A, 0x6B, 0x6C, 0x6E, 0x6F, 0x71, 0x72, 0x74, 0x76, 0x78, 0x80, 0x7B, 0x7D, 0x7F,
};

struct Size {
	int apart;      // from a tile to the next
	uint32_t size;  // of a tile: 65536 for sixteen dots
};

static struct Size sizeOf(unsigned zoom) {
	if (zoom < 63) {
		int const apart = (int) (8 + (zoom + 2) / 8);
		return (struct Size) { apart, ((uint32_t) (apart << 1) + (zoom + 2) % 8) << 11 };
	}
	int const apart = (int) (16 + (zoom - 63) / 4);
	return (struct Size) { apart, ((uint32_t) apart + (zoom - 63) % 4) << 12 };
}

static void tile(const struct Tc0080Rom* rom, unsigned code, unsigned attribute, int x, int y, uint32_t sizeX, uint32_t sizeY, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]) {
	int const width = (int) ((sizeX * 16 + 0x8000) >> 16), height = (int) ((sizeY * 16 + 0x8000) >> 16);
	if (width <= 0 || height <= 0 || x >= rom->right || y >= rom->bottom || x + width <= rom->left || y + height <= rom->top) {
		return;
	}
	int const stepX = (16 << 16) / width, stepY = (16 << 16) / height;
	uint16_t const color = (uint16_t) ((attribute & 0x1F) << 4);
	int const first = x < rom->left ? rom->left - x : 0, end = x + width > rom->right ? rom->right - x : width;
	for (int j = y < rom->top ? rom->top - y : 0; j < height && y + j < rom->bottom; j++) {
		unsigned const row = (unsigned) ((attribute & 0x80 ? height - 1 - j : j) * stepY) >> 16;
		uint64_t const dots = rom->tiles[(size_t) (code % rom->count) * 16 + row];
		uint16_t* const to = picture[y + j] + x;
		for (int i = first; dots && i < end; i++) {
			unsigned const dot = dots >> (4 * ((unsigned) ((attribute & 0x40 ? width - 1 - i : i) * stepX) >> 16)) & 15;
			if (dot) {
				to[i] = color | (uint16_t) dot;
			}
		}
	}
}

void tc0080Sprites(const uint16_t* ram, const struct Tc0080Rom* rom, enum Tc0080Which which, bool ownHeight, uint16_t picture[TC0080_HEIGHT][TC0080_WIDTH]) {
	const uint16_t* const regs = ram + REGS;
	bool const turned = regs[0] & TURNED;
	for (int at = SPRITE_WORDS - 4; at >= 0; at -= 4) {
		const uint16_t* const w = ram + SPRITES + at;
		unsigned chain = (w[3] & 0x1FFFu) << 2;
		unsigned const zoom = w[2] >> 8 & 0x7F;
		// (Which are in front of the second background is MAME's authors' guess.)
		bool const marked = regs[2] & 0x8000 || (zoom >= 63 && (w[0] & 0x1000));
		if (!chain || (which == TC0080_LATE && at < LATE_FROM) || (which == TC0080_EARLY && at >= LATE_FROM) || (which == TC0080_MARKED && !marked)
			|| (which == TC0080_UNMARKED && marked)) {
			continue;
		}
		static const uint8_t rows[4] = { 1, 2, 4, 4 };
		struct Size sizeX = sizeOf(zoom), sizeY = sizeOf(ownHeight ? heights[w[2] & 0x7F] : zoom);
		int left = w[1] & 0x3FF, y = w[0] & 0x3FF;
		left -= left >= 0x200 ? 0x400 : 0, y -= y >= 0x200 ? 0x400 : 0;
		if (turned) {
			left = 497 - left, y = 498 - y, sizeX.apart = -sizeX.apart, sizeY.apart = -sizeY.apart;
		} else {
			left += 1, y += 2;
		}
		for (unsigned j = 0; j < rows[w[0] >> 10 & 3]; j++, y += sizeY.apart) {
			for (int i = 0, x = left; i < 4; i++, chain++, x += sizeX.apart) {
				if (chain >= CHAIN_FIRST) {
					tile(rom, ram[CHAIN + chain] & 0x7FFF, ram[CHAIN_COLORS + chain] ^ (turned ? 0xC0u : 0u), x, y, sizeX.size, sizeY.size, picture);
				}
			}
		}
	}
}
