/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053244_k053245.cpp (BSD-3-Clause). */

#include "k053245.h"

#include <string.h>

enum { SPRITES = 128, BYTES = 16, TURN = 5, TAKE = 6, CLEAR = 7, ROM_LOW = 8, ROM_MIDDLE = 9, ROM_HIGH = 11, ROM_DATA = 12 };
enum { ACTIVE = 0x8000, EVEN = 0x4000, TURN_Y = 0x2000, TURN_X = 0x1000, MIRROR_Y = 0x200, MIRROR_X = 0x100, SHADOW = 0x80 };
enum { FULL = 0x400000, SMALLEST = 0x2000, ASIDE = 96 };

bool k053245Load(struct K053245Wiring* w, const char* tag, const struct ArcLayout* layout) {
	static const struct ArcLayout usual = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 24, 16, 8, 0 },
		.x = { 0, 1, 2, 3, 4, 5, 6, 7, 256, 257, 258, 259, 260, 261, 262, 263 },
		.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } };
	const struct ArcMemory* const rom = arcMemory(tag);
	struct ArcLayout its = layout ? *layout : usual;
	if (!rom || rom->size < 128 || (rom->size & (rom->size - 1))) {
		return false;
	}
	its.count = its.count ? its.count : (uint32_t) (rom->size / 128);
	w->rom = rom->data, w->size = (uint32_t) rom->size, w->last = (uint8_t) ((1u << its.planes) - 1);
	return arcTilesLoad(&w->tiles, rom, &its);
}

void k053245Free(struct K053245Wiring* w) {
	arcTilesFree(&w->tiles);
}

void k053245Power(struct K053245* k) {
	memset(k, 0, sizeof(*k));
}

void k053245Words(const struct K053245* k, uint16_t words[K053245_RAM / 2]) {
	for (unsigned i = 0; i < K053245_RAM / 2; i++) {
		words[i] = (uint16_t) (k->ram[2 * i] << 8 | k->ram[2 * i + 1]);
	}
}

static void take(struct K053245* k) {
	memcpy(k->shown, k->ram, sizeof(k->shown));
}

static void clear(struct K053245* k) {
	for (unsigned i = 0; i < K053245_RAM; i += BYTES) {
		k->shown[i] = k->shown[i + 1] = 0;
	}
}

uint8_t k053244Read(struct K053245* k, const struct K053245Wiring* w, unsigned n) {
	const uint8_t* const r = k->registers;
	n &= K053244_REGISTERS - 1;
	if (n == TAKE) {
		take(k);
	} else if (n == CLEAR) {
		clear(k);
	} else if (n >= ROM_DATA) {
		uint32_t const at = w->bank << 19 | (uint32_t) (r[ROM_HIGH] & 7) << 18 | (uint32_t) r[ROM_LOW] << 10 | (uint32_t) r[ROM_MIDDLE] << 2 | ((n & 3) ^ 1);
		return w->rom[at & (w->size - 1)];
	}
	return 0;
}

void k053244Write(struct K053245* k, unsigned n, uint8_t data) {
	n &= K053244_REGISTERS - 1;
	k->registers[n] = data;
	if (n == TAKE) {
		take(k);
	} else if (n == CLEAR) {
		clear(k);
	}
}

static unsigned word(const uint8_t* s, unsigned n) {
	return (unsigned) (s[2 * n] << 8 | s[2 * n + 1]);
}

static int32_t zoomOf(unsigned size) {
	return size ? (int32_t) ((FULL + size / 2) / size) : 2 * FULL;
}

static void spriteDraw(const struct K053245* k, const struct K053245Wiring* w, struct KonamiPicture* p, const uint8_t* s) {
	const uint8_t* const r = k->registers;
	unsigned const first = word(s, 0), code = word(s, 1), last = word(s, 6), size = word(s, 4), sizeX = word(s, 5);
	bool const mirrorX = last & MIRROR_X, mirrorY = last & MIRROR_Y;
	bool turnX = (first & TURN_X) && !mirrorX, turnY = first & TURN_Y;
	int const width = 1 << (first >> 8 & 3), height = 1 << (first >> 10 & 3);
	if (size > SMALLEST || (!(first & EVEN) && sizeX > SMALLEST)) {
		return;
	}
	// (The ROMs count a sprite's blocks a bit of the column and one of the row in turn; here three of the column come first.)
	struct K05324Cell cell = { .code = (code & 0xFFE1) + ((code & 0x10) >> 2) + ((code & 8) << 1) + ((code & 4) >> 1) + ((code & 2) << 2), .color = last & 0xFF };
	w->cell(&cell);
	int32_t const zoomY = zoomOf(size), zoomX = first & EVEN ? zoomY : zoomOf(sizeX);
	int x = (int) word(s, 3) + (r[0] << 8 | r[1]) - ASIDE + w->right, y = (int) word(s, 2) + w->up;
	if (r[TURN] & 1) {
		x = 320 - x, turnX = mirrorX ? turnX : !turnX;
	}
	if (r[TURN] & 2) {
		y = -y, turnY = mirrorY ? turnY : !turnY;
	}
	x = (x + 0x5D) & 0x3FF, x -= x >= 768 ? 1024 : 0;
	y = -(y + (r[2] << 8 | r[3]) + 7) & 0x3FF, y -= y >= 640 ? 1024 : 0;
	// No sprite is seen further than this from its center
	struct KonamiClip clip = konamiClip(p);
	clip.left = clip.left > x - 0x200 ? clip.left : x - 0x200, clip.right = clip.right < x + 0x200 ? clip.right : x + 0x200;
	clip.top = clip.top > y - 0x100 ? clip.top : y - 0x100, clip.bottom = clip.bottom < y + 0x100 ? clip.bottom : y + 0x100;
	x -= (zoomX * width) >> 13, y -= (zoomY * height) >> 13;

	struct KonamiStamp stamp = { .color = cell.color * 16, .under = cell.under, .shade = KONAMI_DARK, .last = w->last,
		.kind = last & SHADOW ? w->far ? KONAMI_SHADOW_FAR : KONAMI_SHADOW : KONAMI_OPAQUE };
	for (int row = 0; row < height; row++) {
		int const top = y + k05324Edge(zoomY, row), bottom = y + k05324Edge(zoomY, row + 1);
		// The lower half as it is and the upper turned over; the left half as it is and the right turned over
		stamp.turnY = mirrorY ? !turnY != (2 * row >= height) : turnY;
		int const down = stamp.turnY ? height - 1 - row : row;
		for (int column = 0; column < width; column++) {
			int const left = x + k05324Edge(zoomX, column), right = x + k05324Edge(zoomX, column + 1);
			stamp.turnX = mirrorX ? !turnX != (2 * column < width) : turnX;
			uint32_t block = cell.code + (uint32_t) (8 * down + (stamp.turnX ? width - 1 - column : column));
			block = (block & 0x3F) | (cell.code & ~0x3Fu);  // (what goes over the edge of 8 x 8 blocks comes in at the other)
			stamp.dots = w->tiles.dots + (size_t) (block % w->tiles.count) * 256;
			konamiStamp(p, &clip, &stamp, left, top, right - left, bottom - top);
		}
	}
}

void k053245Draw(const struct K053245* k, const struct K053245Wiring* w, struct KonamiPicture* p) {
	const uint8_t* order[SPRITES] = { 0 };
	for (unsigned i = 0; i < K053245_RAM; i += BYTES) {
		unsigned const first = word(&k->shown[i], 0), place = first & 0x7F;
		if ((first & ACTIVE) && !order[place] && !(i && (int) place == w->ignored)) {
			order[place] = &k->shown[i];
		}
	}
	for (unsigned i = SPRITES; i-- > 0; ) {
		if (order[i]) {
			spriteDraw(k, w, p, order[i]);
		}
	}
}
