/* Copyright (c) Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/s2636.cpp (BSD-3-Clause). */

#include "s2636.h"

#include <string.h>

enum { ACROSS = 0x0A, ACROSS_AGAIN = 0x0B, DOWN = 0x0C, DOWN_AGAIN = 0x0D, TALL = 10, EIGHTHS = 8 };  // an object's
enum { BARS = 0x80, SIDES = 0xA8, SIZES = 0xC0, COLORS = 0xC1, SCORE_PLACE = 0xC3, BACKGROUND = 0xC6, DIGITS = 0xC8, MET_BARS = 0xCA, MET = 0xCB };
enum { FIRST_DOT = 32, FIRST_LINE = 20, BARS_WIDE = 128, BARS_TALL = 200, DIGIT_TALL = 20 };
static uint8_t const places[S2636_OBJECTS] = { 0x00, 0x10, 0x20, 0x40 };

void s2636Power(struct S2636* p) {
	memset(p, 0, sizeof(*p));
	p->blank = 1;
}

static uint8_t inside(uint8_t at) {  // (the registers are there four times)
	return at >= 0xC0 ? at & 0xCF : at;
}

uint8_t s2636Read(struct S2636* p, uint8_t at) {
	at = inside(at);
	uint8_t const data = p->memory[at];
	if (at == MET_BARS || at == MET) {
		p->memory[at] = 0;
	}
	return data;
}

void s2636Write(struct S2636* p, uint8_t at, uint8_t data) {
	p->memory[inside(at)] = data;
}

void s2636Blank(struct S2636* p) {
	p->blank = 1;
}

static void begin(struct S2636* p, const struct S2636Look* look) {
	for (unsigned i = 0; i < S2636_OBJECTS; i++) {
		p->left[i] = (int16_t) (p->memory[places[i] + DOWN] + look->down);
		p->drawn[i] = p->again[i] = 0;
	}
	p->memory[MET_BARS] = p->memory[MET] = 0;
	p->line = 0, p->blank = 0;
}

static void object(struct S2636* p, const struct S2636Look* look, unsigned i, uint8_t* dots) {
	const uint8_t* const o = &p->memory[places[i]];
	if (!p->left[i]) {
		p->left[i] = TALL * EIGHTHS, p->drawn[i] = 1;
	}
	if (!p->drawn[i]) {
		p->left[i]--;
		return;
	}
	int const each = EIGHTHS >> (p->memory[SIZES] >> 2 * i & 3);
	p->left[i] = (int16_t) (p->left[i] - each);
	unsigned const bits = o[TALL - 1 - p->left[i] / EIGHTHS];
	uint8_t const color = (uint8_t) ((p->memory[COLORS + (i >> 1)] >> (i & 1 ? 0 : 3) & 7) | S2636_SOLID | 0x10 << i);
	int at = (o[p->again[i] ? ACROSS_AGAIN : ACROSS] + look->right) * (int) look->wide;
	for (int x = 0; x < 8 * EIGHTHS && at < (int) look->width; x += each, at += (int) look->wide) {
		if (at >= 0 && bits << (x / EIGHTHS) & 0x80) {
			dots[at] |= color;
		}
	}
	if (!p->left[i]) {
		p->memory[MET_BARS] |= (uint8_t) (8 >> i);
		p->left[i] = (int16_t) (1 + o[DOWN_AGAIN]), p->drawn[i] = 0, p->again[i] = 1;
	}
}

static void digits(const struct S2636* p, const struct S2636Look* look, uint8_t* dots) {
	static uint8_t const starts[2][4] = { { 48, 64, 96, 112 }, { 48, 64, 80, 96 } };
	static uint16_t const shapes[10][5] = {
		{ 0xFFF, 0xF0F, 0xF0F, 0xF0F, 0xFFF }, { 0xF00, 0xF00, 0xF00, 0xF00, 0xF00 }, { 0xFFF, 0xF00, 0xFFF, 0x00F, 0xFFF },
		{ 0xFFF, 0xF00, 0xFFF, 0xF00, 0xFFF }, { 0xF0F, 0xF0F, 0xFFF, 0xF00, 0xF00 }, { 0xFFF, 0x00F, 0xFFF, 0xF00, 0xFFF },
		{ 0xFFF, 0x00F, 0xFFF, 0xF0F, 0xFFF }, { 0xFFF, 0xF00, 0xF00, 0xF00, 0xF00 }, { 0xFFF, 0xF0F, 0xFFF, 0xF0F, 0xFFF },
		{ 0xFFF, 0xF0F, 0xFFF, 0xF00, 0xFFF },
	};
	int const row = p->line - look->down - (p->memory[SCORE_PLACE] & 1 ? 200 : 20);
	if (row < 0 || row >= DIGIT_TALL) {
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		unsigned const digit = p->memory[DIGITS + (i >> 1)] >> (i & 1 ? 0 : 4) & 15;
		unsigned bits = digit < 10 ? shapes[digit][row / 4] : 0;
		for (int at = (starts[p->memory[SCORE_PLACE] >> 1 & 1][i] + look->right) * (int) look->wide; bits && at < (int) look->width; at += (int) look->wide) {
			if (at >= 0 && bits & 1) {
				dots[at] |= (p->memory[BACKGROUND] & 7) | S2636_SOLID;
			}
			bits >>= 1;
		}
	}
}

// Each 20 lines of the background have a pattern of 16 bars for their first two lines and one for the rest, and how wide those bars are.
static void bars(struct S2636* p, const struct S2636Look* look, uint8_t* dots) {
	unsigned const shows = p->memory[BACKGROUND];
	int const row = p->line - look->down - FIRST_LINE;
	unsigned pattern = 0;
	int width = 1;
	if (shows & 8 && row >= 0 && row < BARS_TALL) {
		int const part = row % 20;
		const uint8_t* const at = &p->memory[BARS + row / 20 * 4 + (part >= 2 ? 2 : 0)];
		unsigned const side = p->memory[SIDES + row / 40];
		pattern = (unsigned) at[0] << 8 | at[1];
		width = side >> ((row % 40 >= 20 ? 3 : 0) + (part >= 11 ? 2 : part >= 2 ? 1 : 0)) & 1 ? 8 : side >> 6 == 3 ? 4 : side >> 6 == 1 ? 2 : 1;
	}
	for (unsigned at = 0, x = 0; at < look->width; at += look->wide, x++) {
		uint8_t const dot = dots[at];
		int const column = (int) x - look->right - FIRST_DOT;
		if (dot & dot >> 1 & 0x70 || dot & dot >> 2 & 0x30 || dot & dot >> 3 & 0x10) {
			static uint8_t const pairs[6][2] = { { 0xC0, 0x01 }, { 0xA0, 0x02 }, { 0x60, 0x04 }, { 0x90, 0x08 }, { 0x50, 0x10 }, { 0x30, 0x20 } };
			for (unsigned i = 0; i < 6; i++) {
				p->memory[MET] |= (dot & pairs[i][0]) == pairs[i][0] ? pairs[i][1] : 0;
			}
		}
		uint8_t color = dot & 15;
		if (column >= 0 && column < BARS_WIDE && pattern << (column >> 3) & 0x8000 && (column & 7) < width) {
			p->memory[MET_BARS] |= (uint8_t) ((dot & 0x10) << 3 | (dot & 0x20) << 1 | (dot & 0x40) >> 1 | (dot & 0x80) >> 3);
			color = dot & S2636_SOLID ? color : shows & 7;
		} else if (!(dot & S2636_SOLID)) {
			color = shows & 8 ? shows >> 4 & 7 : 0;
		}
		for (unsigned i = 0; i < look->wide && at + i < look->width; i++) {
			dots[at + i] = color;
		}
	}
}

void s2636Line(struct S2636* p, const struct S2636Look* look, uint8_t* dots) {
	if (p->blank) {
		begin(p, look);
	}
	memset(dots, 0, look->width);
	for (unsigned i = 0; i < S2636_OBJECTS; i++) {
		object(p, look, i, dots);
	}
	digits(p, look, dots);
	bars(p, look, dots);
	p->line++;
}

void s2636Loaded(struct S2636* p) {
	for (unsigned i = 0; i < S2636_OBJECTS; i++) {
		p->drawn[i] &= 1, p->again[i] &= 1;
		if (p->drawn[i] && (p->left[i] <= 0 || p->left[i] > TALL * EIGHTHS)) {
			p->left[i] = TALL * EIGHTHS;
		}
	}
	p->line = p->line < 0 || p->line > 1023 ? 0 : p->line, p->blank &= 1;
}
