/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053246_k053247_k055673.cpp and .h (BSD-3-Clause). */

#include "k053247.h"

#include <string.h>

enum { ACTIVE = 0x8000, EVEN = 0x4000, TURN_Y = 0x2000, TURN_X = 0x1000, MORE_ROWS = 0x0C00, MIRROR_Y = 0x8000, MIRROR_X = 0x4000 };
enum { ROM_LOW = 4, SETUP = 5, ROM_HIGH = 6, ROM_MIDDLE = 7, PICTURE_TURN_X = 1, PICTURE_TURN_Y = 2, HALF_WIDTH = 8 };
enum { OPTIONS = 6, BIG_IS_NEAR = 0x10, SMALL_PLANE = 0x40, FULL = 0x400000 };

bool k053247Load(struct K053247Wiring* w, const char* tag) {
	static const struct ArcLayout usual = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 8, 12, 0, 4, 24, 28, 16, 20, 40, 44, 32, 36, 56, 60, 48, 52 },
		.y = { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout layout = usual;
	if (!rom || rom->size < 128) {
		return false;
	}
	layout.count = (uint32_t) (rom->size / 128);
	w->rom = rom->data, w->size = (uint32_t) rom->size;
	return arcTilesLoad(&w->tiles, rom, &layout);
}

void k053247Free(struct K053247Wiring* w) {
	arcTilesFree(&w->tiles);
}

void k053247Power(struct K053247* k) {
	memset(k, 0, sizeof(*k));
}

uint8_t k053246Read(const struct K053247* k, const struct K053247Wiring* w, unsigned n) {
	const uint8_t* const r = k->registers;
	uint32_t const at = (uint32_t) r[ROM_HIGH] << 17 | (uint32_t) r[ROM_MIDDLE] << 9 | (uint32_t) r[ROM_LOW] << 1 | ((n & 1) ^ 1);
	return k->romRead ? w->rom[at % w->size] : 0;
}

static int32_t zoomOf(unsigned size) {
	return size ? (int32_t) ((FULL + size / 2) / size) : 2 * FULL;
}

unsigned k053247Blocks(const struct K053247* k, const struct K053247Wiring* w, const uint16_t* s, uint32_t code, struct K053247Block blocks[64]) {
	static const uint8_t acrossOf[8] = { 0, 1, 4, 5, 16, 17, 20, 21 }, downOf[8] = { 0, 2, 8, 10, 32, 34, 40, 42 };
	const uint8_t* const r = k->registers;
	unsigned const first = s[0], last = s[6];
	bool const mirrorX = last & MIRROR_X, mirrorY = last & MIRROR_Y;
	bool turnX = (first & TURN_X) && !mirrorX, turnY = first & TURN_Y;
	int const width = 1 << (first >> 8 & 3), height = 1 << (first >> 10 & 3);

	// A sprite may begin anywhere among 8 x 8 blocks, and goes around at their edges
	unsigned const fromX = (code & 1) | (code >> 1 & 2) | (code >> 2 & 4), fromY = (code >> 1 & 1) | (code >> 2 & 2) | (code >> 3 & 4);
	code &= ~0x3Fu;

	int32_t const zoomY = zoomOf(s[4] & 0x3FF);
	int32_t zoomX = first & EVEN ? zoomY : zoomOf(s[5] & 0x3FF);
	int x = s[3] & 0x3FF, y = s[2] & 0x3FF;
	if (r[SETUP] & HALF_WIDTH) {
		zoomX >>= 1, x = (x >> 1) + 1 + (r[SETUP] & PICTURE_TURN_X ? w->lineWidth : 0);
	}
	if (r[SETUP] & PICTURE_TURN_X) {
		x = -x, turnX = mirrorX ? turnX : !turnX;
	}
	if (r[SETUP] & PICTURE_TURN_Y) {
		y = -y, turnY = mirrorY ? turnY : !turnY;
	}
	bool const small = k->options[OPTIONS] & SMALL_PLANE;
	int const plane = small ? 512 : 1024, farX = small ? 512 - 64 : 1024 - 384, farY = small ? 512 - 128 : 1024 - 512;
	x += w->early ? w->right : 0, y -= w->early ? w->up : 0;
	x = (x - (int16_t) (r[0] << 8 | r[1])) & (plane - 1), y = (-y - (int16_t) (r[2] << 8 | r[3])) & (plane - 1);
	x -= x >= farX ? plane : 0, y -= y >= farY ? plane : 0;
	x += w->early ? 0 : w->right, y -= w->early ? 0 : w->up;
	x -= (zoomX * width) >> 13, y -= (zoomY * height) >> 13;

	struct K053247Block* b = blocks;
	for (int row = 0; row < height; row++) {
		int const top = y + k05324Edge(zoomY, row), bottom = y + k05324Edge(zoomY, row + 1);
		bool const over = mirrorY ? !turnY != (2 * row >= height) : turnY;
		int const down = over ? height - 1 - row : row;
		for (int column = 0; column < width; column++, b++) {
			int const left = x + k05324Edge(zoomX, column), right = x + k05324Edge(zoomX, column + 1);
			bool const aside = mirrorX ? !turnX != (2 * column < width) : turnX;
			int const across = aside ? width - 1 - column : column;
			uint32_t const block = code + acrossOf[((unsigned) across + fromX) & 7] + downOf[((unsigned) down + fromY) & 7];
			*b = (struct K053247Block) { .dots = w->tiles.dots + (size_t) (block % w->tiles.count) * 256, .x = left, .y = top, .width = right - left,
				.height = bottom - top, .turnX = aside, .turnY = over };
		}
	}
	return (unsigned) (width * height);
}

static void spriteDraw(const struct K053247* k, const struct K053247Wiring* w, struct KonamiPicture* p, const uint16_t* s) {
	unsigned const last = s[6];
	bool const twice = (last & MIRROR_Y) && !(s[0] & MORE_ROWS);  // (a single row is both its halves)
	struct K053247Block blocks[64];
	struct K053247Cell cell = { .is = { .code = s[1], .color = last }, .shadow = last >> 10 & 3 };
	w->cell(&cell);
	struct KonamiClip const clip = konamiClip(p);
	struct KonamiStamp stamp = { .color = cell.is.color * 16, .under = cell.is.under, .last = 15, .all = cell.all,
		.shade = cell.shadow == 2 && w->lights ? KONAMI_BRIGHT : KONAMI_DARK,
		.kind = !cell.shadow && !cell.all ? KONAMI_OPAQUE : arcMameLike ? KONAMI_SHADOW : KONAMI_SHADOW_FAR };  // (MAME draws the sprites behind over it)
	if (w->three) {
		stamp.shade = (uint16_t) ((cell.all ? 1u : cell.shadow) << KONAMI_SHADES);
	}
	unsigned const count = k053247Blocks(k, w, s, cell.is.code, blocks);
	for (const struct K053247Block* b = blocks; b < blocks + count; b++) {
		stamp.dots = b->dots, stamp.turnX = b->turnX, stamp.turnY = b->turnY;
		konamiStamp(p, &clip, &stamp, b->x, b->y, b->width, b->height);
		if (twice) {
			stamp.turnY = !b->turnY;
			konamiStamp(p, &clip, &stamp, b->x, b->y, b->width, b->height);
		}
	}
}

// From the nearest on. Of those at the same depth the first in the list is in front.
void k053247Draw(const struct K053247* k, const struct K053247Wiring* w, struct KonamiPicture* p) {
	const uint16_t* const list = w->list ? w->list : k->ram;
	int16_t first[256], following[K053247_SPRITES];
	memset(first, 0xFF, sizeof(first));
	for (int i = K053247_SPRITES; i-- > 0; ) {
		unsigned const word = list[i * K053247_WORDS], depth = word & 0xFF;
		if ((word & ACTIVE) && (int) depth != w->ignored) {
			following[i] = first[depth], first[depth] = (int16_t) i;
		}
	}
	unsigned const turn = k->options[OPTIONS] & BIG_IS_NEAR ? 0xFF : 0;
	for (unsigned depth = 0; depth < 256; depth++) {
		for (int i = first[depth ^ turn]; i >= 0; i = following[i]) {
			spriteDraw(k, w, p, &list[i * K053247_WORDS]);
		}
	}
}
