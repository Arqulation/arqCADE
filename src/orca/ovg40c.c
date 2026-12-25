/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/orca40c.cpp (BSD-3-Clause). */

#include "ovg40c.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

enum { SIDE = 32, SETS = 8, SPRITES_AT = 0x40, SPRITES = 8, BULLETS_AT = 0x60, BULLETS = 8, ENTRY = 4 };
enum { BACK_COLORS = 0x20, FRONT_SETS = 8, WHITE = 0x30, PROMS = 0x30 };
enum { LETTERS = 0x0000, SPRITES_ROM = 0x0800, TILES = 0x1000, HALF = 0x1000, ONES = 256, STAMPS = 64 };  // its ROMs

static struct {
	struct ArcTiles letters, tiles, sprites;
	uint16_t backPens[SETS][2], frontPens[SETS][4], spritePens[SETS][4];
	const struct Ovg40c* now;                         // whose picture is being drawn
} hw;

static bool lettersLoad(const struct ArcMemory* rom) {
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 1, .count = ONES, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i, layout.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.letters, rom, &layout);
}

bool ovg40cLoad(void) {
	const struct ArcMemory* const proms = arcMemory("videopcb:proms");
	const struct ArcMemory* const rom = arcMemory("videopcb");
	if (!proms || proms->size < PROMS || !rom || !lettersLoad(rom) || !orcaTiles(&hw.tiles, "videopcb", TILES, ONES, 8, 8, HALF, false)
			|| !orcaTiles(&hw.sprites, "videopcb", SPRITES_ROM, STAMPS, 16, 16, HALF, false)) {
		return false;
	}
	smallColorsRound(proms->data, PROMS, arcMameLike);  // (MAME gives blue the weights that the upper two of three resistors have)
	smallHw.colors[WHITE] = 0xFFFFFF;
	for (unsigned set = 0; set < SETS; set++) {
		hw.backPens[set][0] = (uint16_t) (BACK_COLORS + set), hw.backPens[set][1] = (uint16_t) (BACK_COLORS + SETS + set);
		for (unsigned dot = 0; dot < 4; dot++) {
			hw.frontPens[set][dot] = hw.spritePens[set][dot] = dot ? (uint16_t) (set * 4 + dot) : ARC_CLEAR;
		}
	}
	return true;
}

void ovg40cFree(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { hw.now->back[row * SIDE + column], hw.backPens[hw.now->lists[column * 2 + 1] >> 4 & 7], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { hw.now->front[row * SIDE + column], hw.frontPens[hw.now->lists[column * 2 + 1] & 7], false, false };
}

static void bullets(struct KonamiPicture* p, bool turned) {
	for (const uint8_t* b = hw.now->lists + BULLETS_AT; b < hw.now->lists + BULLETS_AT + BULLETS * ENTRY; b += ENTRY) {
		int x = b[3] + 7, y = turned && hw.now->turnsSprites ? b[1] : 255 - b[1];
		x = turned ? 255 - x : x, y = turned ? 255 - y : y;
		x -= p->left, y -= p->top;
		if (x >= 0 && x < p->width && y >= p->from && y < p->to) {
			p->dots[y * p->width + x] = WHITE;
		}
	}
}

// (The whole picture is turned at its end: hence the places from the other side.)
void ovg40cShow(struct KonamiPicture* p, const struct Ovg40c* o) {
	const struct SmallLayer back = { &hw.letters, SIDE, SIDE, backCell }, front = { &hw.tiles, SIDE, SIDE, frontCell };
	bool const turned = smallHw.turnX;
	int16_t scrolls[SIDE];
	hw.now = o;
	for (unsigned i = 0; i < SIDE; i++) {
		scrolls[i] = o->lists[i * 2];
	}
	smallLayer(p, NULL, &back, 0, 0);
	smallLayerColumns(p, NULL, &front, 0, scrolls);
	bullets(p, turned);
	for (const uint8_t* s = o->lists + SPRITES_AT + (SPRITES - 1) * ENTRY; s >= o->lists + SPRITES_AT; s -= ENTRY) {
		int x = 240 - s[3], y = 240 - s[0];
		bool flipX = !(s[1] & 0x40), flipY = s[1] & 0x80;
		if (turned && o->turnsSprites) {
			y = 240 - y, flipY = !flipY;
		}
		x = turned ? 240 - x : x, y = turned ? 240 - y : y;
		smallSprite(p, &hw.sprites, s[1] & 0x3F, hw.spritePens[s[2] & 7], flipX != turned, flipY != turned, x, y);
	}
}
