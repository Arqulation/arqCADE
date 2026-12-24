/* Copyright (c) Allard van der Bas
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's orca/vastar_viddev.cpp (BSD-3-Clause). */

#include "ovg46c.h"
#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

enum { SIDE = 32, COLORS = 256, FRONT = 2, MAPS = 3, LIST = 16, NEAR_LIST = 0x10, FAR_LIST = 0x30, FAR_TILES = 0x80 };

static struct {
	struct ArcTiles tiles[MAPS], sprites, tall;
	const struct Ovg46c* now;                         // what is being drawn: whose,
	const uint8_t* memory;                            // which map,
	unsigned map;
	bool solid;                                       // and with dots of number 0, too
} hw;

bool ovg46cLoad(void) {
	const struct ArcMemory* const proms = arcMemory("vasvid:proms");
	if (!proms || proms->size < 3 * COLORS) {
		return false;
	}
	orcaColors444(proms->data);
	orcaPensSet();
	return orcaTiles(&hw.tiles[0], "bgtiles1", 0, 0, 8, 8, 0, false) && orcaTiles(&hw.tiles[1], "bgtiles0", 0, 0, 8, 8, 0, false)
		&& orcaTiles(&hw.tiles[FRONT], "fgtiles", 0, 0, 8, 8, 0, false) && orcaTiles(&hw.sprites, "sprites", 0, 0, 16, 16, 0, false)
		&& orcaTiles(&hw.tall, "sprites", 0, 0, 16, 32, 0, false);
}

void ovg46cFree(void) {
	for (unsigned i = 0; i < MAPS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.tall);
	memset(&hw, 0, sizeof(hw));
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	bool const front = hw.map == FRONT;
	uint8_t const how = hw.memory[at + (front ? hw.now->how : hw.now->mapHow)];
	uint8_t const color = hw.memory[at + (front ? hw.now->color : hw.now->mapColor)] & (ORCA_SETS - 1);
	uint32_t const code = hw.memory[at + (front ? hw.now->code : hw.now->mapCode)] | (uint32_t) how << 8;
	return (struct ArcCell) { code % hw.tiles[hw.map].count, hw.solid ? orcaPens[color] : orcaSpritePens[color], how & 8, how & 4 };
}

static void map(struct KonamiPicture* p, const uint8_t* const memories[3], unsigned n, bool solid) {
	const struct SmallLayer layer = { &hw.tiles[n], SIDE, SIDE, cell };
	int16_t scrolls[SIDE] = { 0 };
	hw.memory = memories[n], hw.map = n, hw.solid = solid;
	for (unsigned i = 0; n != FRONT && i < SIDE; i++) {
		scrolls[i] = memories[FRONT][hw.now->scroll[n] + i];
	}
	smallLayerColumns(p, NULL, &layer, 0, scrolls);
}

// (The whole picture is turned at its end. The program itself gives other places across then: hence those from the other side.)
static void sprites(struct KonamiPicture* p, const uint8_t* memory) {
	for (unsigned i = 0; i < 2 * LIST; i += 2) {
		unsigned const at = (i < LIST ? FAR_LIST : NEAR_LIST) + i % LIST;
		const uint8_t* const code = memory + hw.now->spriteCode + at, * const down = memory + hw.now->spriteDown + at;
		uint8_t const how = memory[hw.now->spriteHow + at];
		bool const tall = how & 8, flipX = code[0] & (hw.now->otherFlips ? 1 : 2), flipY = code[0] & (hw.now->otherFlips ? 2 : 1);
		const struct ArcTiles* const t = tall ? &hw.tall : &hw.sprites;
		uint32_t const tile = (code[0] >> 2 | (how & 1u) << 6 | (i < LIST ? FAR_TILES : 0)) >> tall;
		int const x = smallHw.turnX ? 240 - code[1] : code[1], y = (tall ? 224 : 240) - down[0], other = smallHw.turnX ? 256 : -256;
		for (unsigned n = 0; n < 4; n++) {                // it goes out on one side and comes in on the other
			smallSprite(p, t, tile % t->count, orcaSpritePens[down[1] & (ORCA_SETS - 1)], flipX, flipY, x + (n & 1 ? other : 0), y + (n & 2 ? 256 : 0));
		}
	}
}

void ovg46cShow(struct KonamiPicture* p, const struct Ovg46c* o, const uint8_t* const memories[3], uint8_t order) {
	hw.now = o;
	switch (order) {
	case 1:
		map(p, memories, 0, true);
		map(p, memories, 1, false);
		sprites(p, memories[FRONT]);
		map(p, memories, FRONT, false);
		break;
	case 3:
		map(p, memories, 0, true);
		map(p, memories, 1, false);
		map(p, memories, FRONT, false);
		sprites(p, memories[FRONT]);
		break;
	case 4:
		map(p, memories, FRONT, true);
		sprites(p, memories[FRONT]);
		map(p, memories, 0, false);
		map(p, memories, 1, false);
		break;
	default:                                          // 0, and 2, which has all of the first map but its dots of number 0 in front of the sprites
		map(p, memories, 0, true);
		sprites(p, memories[FRONT]);
		if (order == 2) {
			map(p, memories, 0, false);
		}
		map(p, memories, 1, false);
		map(p, memories, FRONT, false);
		break;
	}
}
