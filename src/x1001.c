/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/x1_001.cpp (BSD-3-Clause). */

#include "x1001.h"

#include <string.h>

enum { SPRITES = 512, PLACES = 0x200, COLUMNS = 0x400, COLUMN_COLORS = 0x600, COLUMN_LINES = 0x200, TURNED = 0x40, MOST_Y = 0xF0 };

void x1001Power(struct X1001* x) {
	// (What its RAMs start as is MAME's authors' choice: some games never write all of them.)
	memset(x, 0, sizeof(*x));
	memset(x->codes, 0xFF, sizeof(x->codes));
	memset(x->lines, 0xFF, sizeof(x->lines));
	memset(x->control, 0xFF, sizeof(x->control));
}

struct Part {                      // of the picture that is drawn: the lines from `from` up to `to`, without it
	uint16_t (*picture)[X1001_WIDTH];
	int from, to;
};

static void tile(const struct X1001Rom* rom, uint32_t code, uint16_t color, bool whole, int x, int y, const struct Part* part) {
	if (x <= -16 || x >= rom->width || y <= part->from - 16 || y >= part->to) {
		return;
	}
	const uint64_t* const lines = rom->tiles + (size_t) (((code >> 2 & 0xC000) | (code & 0x3FFF)) % rom->count) * 16;
	for (int j = 0; j < 16; j++) {
		if (y + j < part->from || y + j >= part->to) {
			continue;
		}
		uint64_t const dots = lines[code & 0x4000 ? 15 - j : j];
		uint16_t* const to = part->picture[y + j];
		for (int i = 0; (dots || whole) && i < 16; i++) {
			unsigned const dot = dots >> (4 * (code & 0x8000 ? 15 - i : i)) & 15;
			if ((dot || whole) && x + i >= 0 && x + i < rom->width) {
				to[x + i] = color | (uint16_t) dot;
			}
		}
	}
}

// Its picture is 512 dots around and 256 lines. code: the number's lower 14 bits and two for the turns, as the RAM has them, then its upper two
static void around(const struct X1001Rom* rom, uint32_t code, uint16_t color, bool whole, int x, int y, const struct Part* part) {
	for (int i = 0; i < 4; i++) {
		tile(rom, code, color, whole, x - (i & 1 ? 512 : 0), y - (i & 2 ? 256 : 0), part);
	}
}

void x1001Blank(struct X1001* x, const struct X1001Rom* rom) {
	uint8_t const buffers = x->control[1];
	if (!(buffers & 0x20)) {
		size_t const from = buffers & 0x40 ? rom->bank : 0, to = buffers & 0x40 ? 0 : rom->bank;
		memcpy(x->codes + to, x->codes + from, COLUMNS * sizeof(x->codes[0]));
		if (rom->together) {
			memcpy(x->codes + to + COLUMNS, x->codes + from + COLUMNS, COLUMNS * sizeof(x->codes[0]));
		} else {  // (The columns go the other way: MAME's authors found that one game needs it.)
			memcpy(x->codes + COLUMNS, x->codes + rom->bank + COLUMNS, COLUMNS * sizeof(x->codes[0]));
		}
	}
}

void x1001Draw(const struct X1001* x, const struct X1001Rom* rom, uint16_t picture[X1001_HEIGHT][X1001_WIDTH]) {
	x1001DrawLines(x, rom, rom->top, rom->bottom, picture);
}

void x1001DrawLines(const struct X1001* x, const struct X1001Rom* rom, int from, int to, uint16_t picture[X1001_HEIGHT][X1001_WIDTH]) {
	struct Part const part = { picture, from < rom->top ? rom->top : from, to > rom->bottom ? rom->bottom : to };
	bool const turned = x->control[0] & TURNED;
	uint8_t const buffers = x->control[1];
	const uint16_t* const codes = x->codes + ((buffers ^ (~buffers << 1)) & 0x40 ? rom->bank : 0);
	unsigned const turn = turned ? 0xC000 : 0;

	unsigned const columns = (buffers & 15) == 1 ? 16 : buffers & 15, first = (x->control[0] & 3) * 4u;
	unsigned const left = x->control[2] | (unsigned) x->control[3] << 8;  // the columns that are 256 dots to the left
	for (unsigned c = 0; c < columns; c++) {
		int const across = x->lines[COLUMN_LINES + c * 16 + 4] - (left >> c & 1 ? 256 : 0) + (turned ? rom->backAcrossTurned : rom->backAcross);
		int const down = x->lines[COLUMN_LINES + c * 16] + (turned ? rom->backDownTurned : rom->backDown);
		for (int n = 0; n < 32; n++) {
			unsigned const at = ((c + first) & 15) * 32 + (unsigned) n;
			int const y = (n >> 1) * 16 - down;
			around(rom, codes[COLUMNS + at] ^ turn, (uint16_t) (rom->color + ((codes[COLUMN_COLORS + at] >> 11) << 4)), x->opaque & 0x80,
				(across + (n & 1) * 16) & 0x1FF, (turned ? MOST_Y - y : y) & 0xFF, &part);
		}
	}
	for (int i = SPRITES - 1; i >= 0; i--) {
		uint16_t const place = codes[PLACES + i];
		int const line = turned ? X1001_HEIGHT - x->lines[i] + (X1001_HEIGHT - rom->bottom) : x->lines[i];
		int const y = X1001_HEIGHT - ((line + (turned ? rom->downTurned : rom->down)) & 0xFF);
		uint32_t const bank = rom->banked ? place >> 9 & 3u : 0;
		around(rom, (codes[i] ^ turn) | bank << 16, (uint16_t) (rom->color + ((place >> 11) << 4)), false,
			(place + (turned ? rom->acrossTurned : rom->across)) & 0x1FF, y, &part);
	}
}
