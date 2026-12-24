/* Copyright (c) Angelo Salese, Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/alpha68k_spr.cpp and shared/alpha68k_palette.cpp (BSD-3-Clause). */

#include "alphaspr.h"

#include "../alpha/columns.h"

static const struct AlphaSprites* shown;  // whose tiles are looked at

static const struct ArcTiles* look(uint16_t tile, uint8_t color, struct ArcCell* cell) {
	*cell = (struct ArcCell) { .tile = tile & shown->tileMask, .pens = shown->pens[color & shown->groupMask], .flipX = tile & shown->acrossBit,
		.flipY = tile & shown->downBit };
	return shown->tiles;
}

static void spritesDraw(const struct AlphaSprites* s, struct ArcCanvas* canvas) {
	enum { COLUMNS = 32, LATE = COLUMNS - 1 };
	struct ColumnsLook how = { .fine = s->fine, .look = look };
	shown = s;
	if (s->late) {
		how.top = s->turned ? 1 : -1;
		columnsDraw(canvas, s->ram, &how, 1, LATE, COLUMNS, s->turned);
		how.top = 0;
	}
	columnsDraw(canvas, s->ram, &how, 2, 0, COLUMNS, s->turned);
	columnsDraw(canvas, s->ram, &how, 3, 0, COLUMNS, s->turned);
	columnsDraw(canvas, s->ram, &how, 1, 0, s->late ? LATE : COLUMNS, s->turned);
}

void alphaHueWrite(const struct AlphaHues* h, unsigned n, uint16_t data, uint16_t mask) {
	enum { HUE = 0x7FFF };
	h->words[n] = (uint16_t) ((h->words[n] & ~mask) | (data & mask));
	h->dim[n / 8] &= (uint8_t) ~(1u << (n & 7));
	if (!n) {
		uint8_t const dim = h->words[0] & HUE ? 0xFF : 0;
		for (unsigned i = 0; i < h->count / 8; i++) {
			h->dim[i] = dim;
		}
	}
}

// Five resistors for each color; the sixth bit's goes to ground.
static void levelsMake(uint8_t levels[2][32]) {
	static const double ohms[5] = { 3900, 2200, 1000, 470, 220 };
	enum { DARK = 8200 };
	double all = 0;
	for (unsigned i = 0; i < 5; i++) {
		all += 1 / ohms[i];
	}
	for (unsigned v = 0; v < 32; v++) {
		double on = 0;
		for (unsigned i = 0; i < 5; i++) {
			on += v >> i & 1 ? 1 / ohms[i] : 0;
		}
		levels[0][v] = (uint8_t) (255 * on / all + 0.5), levels[1][v] = (uint8_t) (255 * on / (all + 1.0 / DARK) + 0.5);
	}
}

void alphaHuesMake(const struct AlphaHues* h, uint32_t* hues) {
	static uint8_t levels[2][32];
	if (!levels[0][31]) {
		levelsMake(levels);
	}
	for (unsigned i = 0; i < h->count; i++) {
		unsigned const v = h->words[i], less = h->dim[i / 8] >> (i & 7) & 1 ? 2 : 0;
		unsigned const red = (v >> 14 & 1) | (v >> 7 & 0x1E), green = (v >> 13 & 1) | (v >> 3 & 0x1E), blue = (v >> 12 & 1) | (v << 1 & 0x1E);
		const uint8_t* const level = levels[v >> 15];
		hues[i] = (uint32_t) level[red >> less] << 16 | (uint32_t) level[green >> less] << 8 | level[blue >> less];
	}
}

// --- The picture ---

static uint16_t dots[ALPHA_SIDE * ALPHA_SIDE];
static struct ArcCanvas canvas = { .dots = dots, .width = ALPHA_SIDE, .height = ALPHA_SIDE };
static unsigned drawn;  // the first line that isn't there yet
enum { BOTTOM = ALPHA_TOP + ALPHA_HEIGHT };

static void drawTo(const struct AlphaPicture* p, unsigned line) {
	if (line <= drawn) {
		return;
	}
	canvas.left = 0, canvas.right = ALPHA_SIDE, canvas.top = (int) drawn, canvas.bottom = (int) line;
	for (unsigned i = drawn * ALPHA_SIDE; i < line * ALPHA_SIDE; i++) {
		dots[i] = (uint16_t) (p->hues.count - 1);
	}
	spritesDraw(&p->sprites, &canvas);
	arcMap(&canvas, p->text, 32, 32, 0, 0, p->sprites.turned, p->sprites.turned, p->letter);
	drawn = line;
}

void alphaPictureStart(void) {
	drawn = ALPHA_TOP;
}

void alphaPictureWrite(const struct AlphaPicture* p, uint16_t* ram, unsigned n, uint16_t data, uint16_t mask, unsigned line) {
	uint16_t const word = (uint16_t) ((ram[n] & ~mask) | (data & mask) | (n & 1 ? 0 : 0xFF00));  // (a quarter of that memory isn't there)
	if (ram[n] != word) {
		if (line >= ALPHA_LINES - BOTTOM) {
			unsigned const now = line - (ALPHA_LINES - BOTTOM);
			drawTo(p, now < BOTTOM ? now : BOTTOM);
		}
		ram[n] = word;
	}
}

void alphaPictureShow(const struct AlphaPicture* p) {
	enum { MOST = 4096 };
	static uint32_t hues[MOST];
	drawTo(p, BOTTOM);
	drawn = ALPHA_TOP;
	alphaHuesMake(&p->hues, hues);
	for (unsigned i = 0; i < ALPHA_SIDE * ALPHA_HEIGHT; i++) {
		arcPicture[i] = hues[dots[ALPHA_TOP * ALPHA_SIDE + i]];
	}
}
