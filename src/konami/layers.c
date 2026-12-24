/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "layers.h"
#include "small.h"

static struct ArcCanvas canvas(const struct KonamiPicture* p, const struct KonamiClip* clip) {
	struct ArcCanvas c = { p->dots, p->width, p->height, 0, p->from, p->width, p->to };
	if (clip) {
		int const left = clip->left - p->left, right = clip->right - p->left, top = clip->top - p->top, bottom = clip->bottom - p->top;
		c.left = left > 0 ? left : 0, c.right = right < c.right ? right : c.right;
		c.top = top > c.top ? top : c.top, c.bottom = bottom < c.bottom ? bottom : c.bottom;
	}
	return c;
}

static unsigned within(int n, unsigned size) {  // (sizes are powers of two)
	return (unsigned) n & (size - 1);
}

static void draw(struct ArcCanvas* c, const struct KonamiPicture* p, const struct SmallLayer* l, int x, int y) {
	unsigned const right = within(x + p->left, (unsigned) l->columns * l->tiles->width), down = within(y + p->top, (unsigned) l->rows * l->tiles->height);
	arcMap(c, l->tiles, l->columns, l->rows, right, down, false, false, l->cell);
}

void smallLayer(struct KonamiPicture* p, const struct KonamiClip* clip, const struct SmallLayer* l, int x, int y) {
	struct ArcCanvas c = canvas(p, clip);
	draw(&c, p, l, x, y);
}

void smallLayerRows(struct KonamiPicture* p, const struct KonamiClip* clip, const struct SmallLayer* l, const int16_t* x, int y) {
	struct ArcCanvas const whole = canvas(p, clip);
	int const height = l->tiles->height;
	for (int line = whole.top; line < whole.bottom;) {
		unsigned const at = within(line + p->top + y, (unsigned) l->rows * l->tiles->height);
		struct ArcCanvas c = whole;
		c.top = line, line += height - (int) at % height;
		c.bottom = line < whole.bottom ? line : whole.bottom;
		draw(&c, p, l, x[at / (unsigned) height], y);
	}
}

void smallLayerColumns(struct KonamiPicture* p, const struct KonamiClip* clip, const struct SmallLayer* l, int x, const int16_t* y) {
	struct ArcCanvas const whole = canvas(p, clip);
	int const width = l->tiles->width;
	for (int dot = whole.left; dot < whole.right;) {
		unsigned const at = within(dot + p->left + x, (unsigned) l->columns * l->tiles->width);
		struct ArcCanvas c = whole;
		c.left = dot, dot += width - (int) at % width;
		c.right = dot < whole.right ? dot : whole.right;
		draw(&c, p, l, x, y[at / (unsigned) width]);
	}
}

void smallSprite(struct KonamiPicture* p, const struct ArcTiles* t, uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y) {
	struct ArcCanvas c = canvas(p, NULL);
	arcDraw(&c, t, tile, pens, flipX, flipY, x - p->left, y - p->top);
}

static bool tilesLoad(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size, struct ArcLayout* layout) {
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || from + size > rom->size || from >= rom->size) {
		return false;
	}
	struct ArcMemory part = *rom;
	part.data = rom->data + from, part.size = size ? size : rom->size - from;
	layout->count = (uint32_t) (part.size * 8 / layout->step);
	return arcTilesLoad(t, &part, layout);
}

static struct ArcLayout packed(unsigned blocks) {
	struct ArcLayout layout = { .width = (uint8_t) (8 * blocks), .height = (uint8_t) (8 * blocks), .planes = 4, .step = 256 * blocks * blocks,
		.plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 8 * blocks; i++) {
		layout.x[i] = i % 8 * 4 + i / 8 * 256, layout.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	return layout;
}

bool smallTiles8(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size) {
	struct ArcLayout layout = packed(1);
	return tilesLoad(t, tag, from, size, &layout);
}

bool smallTiles16(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size) {
	struct ArcLayout layout = packed(2);
	return tilesLoad(t, tag, from, size, &layout);
}

bool smallTiles16Rows(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size) {
	struct ArcLayout layout = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = i * 4, layout.y[i] = i * 64;
	}
	return tilesLoad(t, tag, from, size, &layout);
}

bool smallTilesFours(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t size, unsigned side, bool halves) {
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || from + size > rom->size || from >= rom->size) {
		return false;
	}
	struct ArcMemory part = *rom;
	part.data = rom->data + from, part.size = size ? size : rom->size - from;
	uint32_t const half = (uint32_t) part.size * 4;
	struct ArcLayout layout = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = halves ? 4 : 2, .step = 2 * side * side };
	layout.count = (halves ? half : 2 * half) / layout.step;
	for (unsigned i = 0; i < layout.planes; i++) {
		layout.plane[i] = (halves && i < 2 ? half : 0) + (i & 1 ? 0 : 4);
	}
	for (unsigned i = 0; i < side; i++) {
		layout.x[i] = i % 4 + i / 4 * 64, layout.y[i] = i % 8 * 8 + i / 8 * 256;
	}
	return arcTilesLoad(t, &part, &layout);
}

const uint16_t smallNothing[16] = {
	ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
	ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
};

// Red and green have the most resistors that pull at them, and so the brightest is one of theirs. In whole numbers, for every machine to have the same.
void smallTable332(uint32_t colors[256], uint32_t down, unsigned brightest) {
	enum { WIRES = 2, BITS = 3 };
	static const uint32_t ohms[WIRES][BITS] = { { 1000, 470, 220 }, { 470, 220, 0 } };
	uint64_t const one = UINT64_C(1000000000000);
	uint64_t parts[WIRES][BITS] = { { 0 } }, most = 0;
	uint8_t level[WIRES][1 << BITS] = { { 0 } };
	for (unsigned n = 0; n < WIRES; n++) {
		uint64_t all = down ? one / down : 0, sum = 0;
		for (unsigned i = 0; i < BITS && ohms[n][i]; i++) {
			all += one / ohms[n][i];
		}
		for (unsigned i = 0; i < BITS && ohms[n][i]; i++) {
			parts[n][i] = ((one / ohms[n][i]) << 24) / all;
			sum += parts[n][i];
		}
		most = most > sum ? most : sum;
	}
	for (unsigned n = 0; n < WIRES; n++) {
		for (unsigned bits = 0; bits < 1 << BITS; bits++) {
			uint64_t sum = 0;
			for (unsigned i = 0; i < BITS; i++) {
				sum += bits >> i & 1 ? parts[n][i] : 0;
			}
			level[n][bits] = (uint8_t) ((sum * 2 * brightest + most) / (2 * most));
		}
	}
	for (unsigned i = 0; i < 256; i++) {
		colors[i] = (uint32_t) level[0][i & 7] << 16 | (uint32_t) level[0][i >> 3 & 7] << 8 | level[1][i >> 6];
	}
}

void smallColors332(const uint8_t* prom, unsigned count, uint32_t down) {
	uint32_t table[256];
	smallTable332(table, down, 255);
	for (unsigned i = 0; i < count; i++) {
		smallHw.colors[i] = table[prom[i]];
	}
}

void smallColorsRound(const uint8_t* prom, unsigned count, bool upperTwo) {
	// Blue has two resistors where the others have three.
	static const uint8_t threes[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, twos[2][4] = { { 0x00, 0x52, 0xAD, 0xFF }, { 0x00, 0x47, 0x97, 0xDE } };
	for (unsigned i = 0; i < count; i++) {
		smallHw.colors[i] = (uint32_t) threes[prom[i] & 7] << 16 | (uint32_t) threes[prom[i] >> 3 & 7] << 8 | twos[upperTwo][prom[i] >> 6];
	}
}

void smallColors444(const uint8_t* proms, const uint32_t ohms[4], uint32_t down) {
	struct ArcWire const wire = { 4, { ohms[0], ohms[1], ohms[2], ohms[3] }, down, 0 };
	static uint8_t level[1][256];
	arcWires(&wire, 1, level);
	for (unsigned i = 0; i < 0x100; i++) {
		smallHw.colors[i] = (uint32_t) level[0][proms[i] & 15] << 16 | (uint32_t) level[0][proms[i + 0x100] & 15] << 8 | level[0][proms[i + 0x200] & 15];
	}
}

void smallPens(uint16_t (*pens)[16], const uint8_t* prom, unsigned sets, unsigned dots, unsigned first, enum SmallClear clear) {
	for (unsigned i = 0; i < sets * dots; i++) {
		unsigned const color = prom[i] & 15, dot = i % dots;
		bool const gone = (clear == SMALL_CLEAR_COLOR && !color) || (clear == SMALL_CLEAR_DOT && !dot);
		pens[i / dots][dot] = gone ? ARC_CLEAR : (uint16_t) (first | color);
	}
}
