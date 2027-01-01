/* Copyright (c) Ernesto Corvi, Juergen Buchmueller, Alex Pasadyn, Aaron Giles, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/polepos_v.cpp (BSD-3-Clause). */

// The upper half has the land behind, which moves across, the lower half the road: each of its lines is a stretch of a road in ROMs, from a place and in
// colors of its own. Then come 64 shapes, which are made smaller by a table of the lines to leave out, and letters. The palette has two halves, for the
// two of the screen.

#include "polepos.h"

#include <stdio.h>
#include <string.h>

enum { MIDDLE = 128, SHAPES = 64, TEXT_CLEAR = 15, COLORS = 128 };

static struct PoleposVideo* v;
static uint16_t dots[POLEPOS_WIDTH * POLEPOS_HEIGHT];
static struct ArcTiles letters, lands, shapes[2];
static uint16_t letterPens[128][4], landPens[64][4], shapePens[128][16], roadPens[16][64];
static uint16_t lineStarts[256];
static uint32_t colors[COLORS];
static const uint8_t *road, *sizes;

static void pensMake(const uint8_t* p) {
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = 0;
		for (unsigned gun = 0; gun < 3; gun++) {
			uint8_t const bits = p[gun << 8 | i];
			colors[i] = colors[i] << 8 | (uint32_t) ((bits & 1) * 0x0E + (bits >> 1 & 1) * 0x1F + (bits >> 2 & 1) * 0x43 + (bits >> 3 & 1) * 0x8F);
		}
	}
	for (unsigned i = 0; i < 256; i++) {
		unsigned const letter = p[0x300 + i] & 15;
		letterPens[i >> 2][i & 3] = letter == TEXT_CLEAR ? ARC_CLEAR : (uint16_t) (0x20 + letter);
		letterPens[64 + (i >> 2)][i & 3] = letter == TEXT_CLEAR ? ARC_CLEAR : (uint16_t) (0x60 + letter);
		landPens[i >> 2][i & 3] = p[0x400 + i] & 15;
		lineStarts[i] = (uint16_t) ((p[0x500 + i] & 15) | (p[0x600 + i] & 15) << 4 | (p[0x700 + i] & 15) << 8);
	}
	for (unsigned i = 0; i < 0x400; i++) {
		unsigned const shape = p[0xC00 + i] & 15;
		shapePens[i >> 4][i & 15] = shape == TEXT_CLEAR ? ARC_CLEAR : (uint16_t) (0x10 + shape);
		shapePens[64 + (i >> 4)][i & 15] = shape == TEXT_CLEAR ? ARC_CLEAR : (uint16_t) (0x50 + shape);
		roadPens[i >> 6][i & 63] = (uint16_t) (0x40 + (p[0x800 + i] & 15));
	}
}

static struct ArcCell landCell(unsigned column, unsigned row) {
	uint16_t const w = v->ram[POLEPOS_VIEW + column * 16 + row];
	return (struct ArcCell) { (w & 0xFFu) | (w & 0x4000u) >> 6, landPens[w >> 8 & 0x3F], false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	uint16_t const w = v->ram[POLEPOS_TEXT + row * 32 + column] & (v->whole ? 0xFFFF : 0x00FF);
	return (struct ArcCell) { (w & 0xFFu) | (w & 0x4000u) >> 6, letterPens[(w >> 8 & 0x3F) | (row >= 16 ? 0x40 : 0)], false, false };
}

static void roadShow(void) {
	for (unsigned y = MIDDLE; y < POLEPOS_TOP + POLEPOS_HEIGHT; y++) {
		const uint16_t* const pens = roadPens[v->ram[POLEPOS_ROAD + ((lineStarts[y] + v->down) >> 3 & 0x1FF)] & 15];
		unsigned const from = v->ram[POLEPOS_ROAD + 0x380 + (y & 0x7F)] & 0x3FF;
		uint16_t line[POLEPOS_WIDTH + 8];
		unsigned at = from & ~7u;
		for (unsigned x = 0; x < POLEPOS_WIDTH + 8; x += 8, at += 8) {
			unsigned const rom = (y & 0x7F) << 6 | (at >> 3 & 0x3F);
			unsigned const control = road[rom], low = road[0x2000 + rom], high = road[0x4000 + ((rom & 0xFFF) | (rom & 0x1000) >> 1)];
			unsigned value = control & 0x3F;
			if (at & 0x200) {                                            // beside the road
				for (unsigned i = 0; i < 8; i++) {
					line[x + i] = pens[0];
				}
				continue;
			}
			for (unsigned i = 0; i < 8; i++) {                           // (the first dot's step is none: there is no ninth bit)
				unsigned const step = (low >> (8 - i) & 1) | (high >> (8 - i) & 1) << 1;
				line[x + i] = pens[value & 0x3F];
				value += step + (!(control >> 7) && step);
			}
		}
		memcpy(&dots[(y - POLEPOS_TOP) * POLEPOS_WIDTH], &line[from & 7], POLEPOS_WIDTH * sizeof(dots[0]));
	}
}

static void shapesShow(void) {
	const uint16_t *place = &v->ram[POLEPOS_SPRITES + 0x380], *size = &v->ram[POLEPOS_SPRITES + 0x780];
	for (unsigned i = 0; i < SHAPES; i++, place += 2, size += 2) {
		bool const big = size[0] >> 15;
		const struct ArcTiles* const t = &shapes[big];
		unsigned const top = 513 - (place[0] & 0x1FFu), wide = size[1] >> 8 & 0x3F, high = size[0] >> 8 & 0x3F, edge = t->width;
		const uint16_t* const pens = shapePens[(size[1] & 0x3F) | (top >= MIDDLE ? 0x40 : 0)];
		const uint8_t* const from = t->dots + (size_t) ((size[0] & 0x7Fu) % t->count) * edge * edge;
		struct { uint8_t x, from; } seen[64];                            // where its columns fall: two or more may on one, and the last is seen
		unsigned count = 0, x = ((place[1] & 0x3FFu) - 0x3C) & 0x3FF, full = 0;
		for (unsigned k = 0; k < 2 * edge; k++) {
			if (x < POLEPOS_WIDTH) {
				seen[count].x = (uint8_t) x, seen[count++].from = (uint8_t) (size[0] & 0x80 ? k / 2 ^ (edge - 1) : k / 2);
			}
			full += 1 + wide;
			x = (x + (full >> 6)) & 0x3FF, full &= 0x3F;
		}
		for (unsigned y = 0; y <= high && count; y++) {
			unsigned const line = ((top + y) & 0x1FF) - POLEPOS_TOP;
			if (line >= POLEPOS_HEIGHT) {
				continue;
			}
			const uint8_t* const row = from + ((sizes[y << 6 | high] & 0x1Fu) >> !big) * edge;
			uint16_t* const to = &dots[line * POLEPOS_WIDTH];
			for (unsigned k = 0; k < count; k++) {
				uint16_t const pen = pens[row[seen[k].from]];
				to[seen[k].x] = pen == ARC_CLEAR ? to[seen[k].x] : pen;
			}
		}
	}
}

void poleposVideoShow(void) {
	struct ArcCanvas c = { .dots = dots, .width = POLEPOS_WIDTH, .height = POLEPOS_HEIGHT };
	arcCanvasStart(&c, 0);
	c.bottom = MIDDLE - POLEPOS_TOP;
	arcMap(&c, &lands, 64, 16, v->across & 0x1FF, POLEPOS_TOP, false, false, landCell);
	c.bottom = POLEPOS_HEIGHT;
	roadShow();
	shapesShow();
	arcMap(&c, &letters, 32, 32, 0, POLEPOS_TOP, false, false, letterCell);
	arcCanvasShow(&c, 0, 0, colors);
}

static bool tiles(struct ArcTiles* t, const char* tag, unsigned edge) {
	const struct ArcMemory* const m = arcMemory(tag);
	uint32_t const size = m ? (uint32_t) m->size : 0, half = size / 2 * 8;
	struct ArcLayout l = { .width = (uint8_t) edge, .height = (uint8_t) edge };
	if (edge == 8) {
		l.planes = 2, l.plane[1] = 4, l.count = size / 16, l.step = 128;
	} else {
		l.planes = 4, l.plane[1] = 4, l.plane[2] = half, l.plane[3] = half + 4, l.step = edge * edge * 2, l.count = half / l.step;
	}
	for (unsigned i = 0; i < edge; i++) {
		l.x[i] = (i & 3) + (edge == 8 ? i >> 2 << 6 : i >> 2 << 3), l.y[i] = i * (edge == 8 ? 8 : edge * 2);
	}
	return l.count && arcTilesLoad(t, m, &l);
}

void poleposVideoFree(void) {
	arcTilesFree(&letters);
	arcTilesFree(&lands);
	arcTilesFree(&shapes[0]);
	arcTilesFree(&shapes[1]);
}

bool poleposVideoLoad(struct PoleposVideo* state, char* problem, size_t size) {
	const struct ArcMemory *const proms = arcMemory("proms"), *const r = arcMemory("road"), *const s = arcMemory("scalelut");
	v = state;
	bool const fine = proms && proms->size >= 0x1000 && r && r->size >= 0x5000 && s && s->size >= 0x1000 && tiles(&letters, "chars", 8)
		&& tiles(&lands, "tiles", 8) && tiles(&shapes[0], "sprites", 16) && tiles(&shapes[1], "bigsprites", 32);
	if (!fine) {
		poleposVideoFree();
		snprintf(problem, size, "the ROMs with this set's picture (%s) aren't as its board has them", arcGame.set->name);
		return false;
	}
	road = r->data, sizes = s->data;
	pensMake(proms->data);
	return true;
}
