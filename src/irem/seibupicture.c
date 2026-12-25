/* Copyright (c) Olivier Galibert, Angelo Salese, David Haywood, Tomasz Slanina, Nicola Salmoria, Ville Linde, hap, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/raiden2.cpp, raiden2_v.cpp and seibu_crtc.cpp (LGPL-2.1+), seibu/sei25x_rise1x_spr.cpp, seibu/r2crypt.cpp and seibu/seibu_helper.cpp
 * (BSD-3-Clause). */

#include "seibupicture.h"
#include "r2crypt.inc"

#include <string.h>

enum { OFF = 0x1C, SCROLL = 0x20, MAP_PENS = 0x400, BODY_PENS = 0x400, CLEAR = 15, LINES = 256, DOTS = 320, PRIORITIES = 4, PRIORITY = 12 };
static struct {
	struct ArcTiles letters, tiles, bodies;
	uint16_t pens[SEIBU_COLORS];             // a color's sixteen dots, the last one clear
	uint16_t bodyPens[PRIORITIES][BODY_PENS];  // the sprites', with their priority above it
	bool mixed[SEIBU_COLORS];
	bool behind;
} hw;
static const struct SeibuPicture* drawn;     // the one that the maps' cells are asked about
static enum SeibuLayer layer;

// By which rule the board mixes colors isn't known: these are MAME's lists of those that look so
const uint16_t seibuMixedRaiden[] = {
	0x380, 0x3C0, 0x3C1, 0x3C2, 0x3C3, 0x3C4, 0x3C5, 0x3C6, 0x3C7, 0x3C8, 0x3C9, 0x3CA, 0x3CB, 0x3CC, 0x3CD, 0x3CE,
	0x3D0, 0x3D1, 0x3D2, 0x3D3, 0x3D4, 0x3D5, 0x3D6, 0x3D7, 0x3D8, 0x3D9, 0x3DA, 0x3DB, 0x3DC, 0x3DD, 0x3DE,
	0x3F0, 0x3F1, 0x3F2, 0x3F3, 0x3F4, 0x3F5, 0x3F6, 0x3F7, 0x3F8, 0x3F9, 0x3FA, 0x3FB, 0x3FC, 0x3FD, 0x3FE,
	0x4F8, 0x4F9, 0x4FA, 0x4FB, 0x4FC, 0x4FD, 0x4FE, 0x5C8, 0x5C9, 0x5CA, 0x5CB, 0x5CC, 0x5CD, 0x5CE, 0x5DE,
	0x5E8, 0x5E9, 0x5EA, 0x5EB, 0x5EC, 0x5ED, 0x5EE, 0x5F8, 0x5F9, 0x5FA, 0x5FB, 0x5FC, 0x5FD, 0x5FE,
	0x6C8, 0x6C9, 0x6CA, 0x6CB, 0x6CC, 0x6CD, 0x6CE, 0x6D8, 0x6D9, 0x6DA, 0x6DB, 0x6DC, 0x6DD, 0x6DE,
	0x6E8, 0x6E9, 0x6EA, 0x6EB, 0x6EC, 0x6ED, 0x6EE, 0x6F8, 0x6F9, 0x6FA, 0x6FB, 0x6FC, 0x6FD, 0x6FE,
	0x70D, 0x70E, 0x71C, 0x71D, 0x71E, 0x72D, 0x72E, 0x73D, 0x73E, 0x74D, 0x74E, 0x75C, 0x76C, 0x76D, 0x76E, 0x77D, 0x77E,
	0x7C8, 0x7C9, 0x7CA, 0x7CB, 0x7CC, 0x7CD, 0x7CE, 0xFFFF,
}, seibuMixedTeam[] = { 0x37E, 0x38E, 0x52E, 0x5DE, 0xFFFF };

// --- The sprites' ROMs ---

static uint32_t turned(uint32_t data, unsigned by) {
	return by & 31 ? data << (by & 31) | data >> (32 - (by & 31)) : data;
}

// A sum where only some bits hand something on to the next one; the highest one's goes to the lowest
static uint32_t partialSum(uint32_t one, uint32_t two, uint32_t carries) {
	uint32_t const both = one & two, either = one ^ two;
	uint32_t carry, out, next = 0;
	do {
		carry = next, out = (both | (either & carry)) & carries, next = out << 1;
	} while (next != carry);
	return either ^ carry ^ out >> 31;
}

static uint32_t mixedUp[4][256];             // the bits of a longword in their other order, by its bytes
static void mixedUpMake(void) {
	static const uint8_t order[32] = {
		25, 28, 15, 19, 6, 0, 3, 24, 11, 1, 2, 30, 16, 7, 22, 17, 31, 14, 23, 9, 27, 18, 4, 10, 13, 20, 5, 12, 8, 29, 26, 21,
	};
	memset(mixedUp, 0, sizeof(mixedUp));
	for (unsigned to = 0; to < 32; to++) {
		unsigned const from = order[31 - to];
		for (unsigned value = 0; value < 256; value++) {
			mixedUp[from >> 3][value] |= (uint32_t) (value >> (from & 7) & 1) << to;
		}
	}
}

static uint32_t plain(uint32_t data, uint32_t i, bool later) {
	unsigned const low = later ? (i & 0xFF) ^ (i >> 15 & 1) : i & 0xFF;
	unsigned const eleven = later ? elevenR2[i >> 8 & 0xFF] : elevenZt[(i >> 7 & 0x1F8) >> 1 | (((i >> 7 & 7) + 1) >> 1 & 3)];
	uint32_t const was = turned(data, later ? turnsR2[low | (i >> 12 & 0x100)] : turnsZt[low]);
	uint32_t const word = mixedUp[0][was & 0xFF] | mixedUp[1][was >> 8 & 0xFF] | mixedUp[2][was >> 16 & 0xFF] | mixedUp[3][was >> 24];
	uint32_t key = ((uint32_t) (later ? fiveR2 : fiveZt)[low] << 11) ^ eleven, high = 0;
	for (unsigned bit = 0; bit < 4; bit++) {
		key ^= i >> (16 + bit) & 1 ? 0xFu << (4 * bit) : 0;
	}
	for (unsigned bit = 0; bit < 8; bit++) {     // the same key again, its two bytes' bits in turns and the other way round
		high |= (key >> bit & 1) << (15 - 2 * bit) | (key >> (8 + bit) & 1) << (14 - 2 * bit);
	}
	key |= high << 16;
	return later ? partialSum(word, key ^ 0x60860000, 0x176C91A8) ^ 0x0F488000 : partialSum(word, key ^ 0xA5800000, 0x7B67B7B9) ^ 0xF1412EA8;
}

static void decrypt(struct ArcMemory* m, uint32_t size, bool later) {
	size = size < m->size ? size : m->size;
	mixedUpMake();
	for (uint32_t i = 0; i < size / 4; i++) {
		uint8_t* const at = m->data + 4 * i;
		uint32_t const data = plain(at[0] | at[1] << 8 | at[2] << 16 | (uint32_t) at[3] << 24, i, later);
		at[0] = (uint8_t) data, at[1] = (uint8_t) (data >> 8), at[2] = (uint8_t) (data >> 16), at[3] = (uint8_t) (data >> 24);
	}
}

// --- The maps ---

static struct ArcCell cellOf(unsigned column, unsigned row) {
	static const uint16_t places[SEIBU_LAYERS] = { 0, 0x400, 0x800, 0xC00 }, colors[SEIBU_LAYERS] = { 0, 0x10, 0x20, 0x30 };
	uint16_t const cell = drawn->cells[places[layer] + row * (layer == SEIBU_TEXT ? 64 : 32) + column];
	return (struct ArcCell) { (cell & 0xFFFu) | (uint32_t) drawn->banks[layer] << 12, hw.pens + MAP_PENS + (colors[layer] + (cell >> 12)) * 16, false, false };
}

static void mapDraw(struct ArcCanvas* c, enum SeibuLayer which) {
	static const uint8_t scrolls[SEIBU_LAYERS] = { 0, 2, 1, 0 };       // (their places among the registers have another order)
	bool const text = which == SEIBU_TEXT;
	const uint16_t* const scroll = &drawn->regs[SCROLL / 2 + 2 * scrolls[which]];
	layer = which;
	arcCanvasStart(c, ARC_CLEAR);
	arcMap(c, text ? &hw.letters : &hw.tiles, text ? 64 : 32, 32, text ? 0 : scroll[0], text ? 0 : scroll[1], false, false, cellOf);
}

// --- The sprites ---

static void bodiesDraw(struct ArcCanvas* c) {
	arcCanvasStart(c, ARC_CLEAR);
	for (int i = SEIBU_BODIES - 4; i >= 0; i -= 4) {                   // the first one lies on top
		const uint16_t* const s = &drawn->bodies[i];
		unsigned const wide = (s[0] >> 8 & 7) + 1, high = (s[0] >> 12 & 7) + 1;
		int const x = (s[2] & 0x1FF) - ((s[2] & 0x180) == 0x180 ? 0x200 : 0), y = (s[3] & 0x1FF) - ((s[3] & 0x180) == 0x180 ? 0x200 : 0);
		uint32_t tile = s[1];
		if (!(tile % hw.bodies.count)) {
			continue;
		}
		for (unsigned column = 0; column < wide; column++) {
			for (unsigned row = 0; row < high; row++, tile++) {
				arcDraw(c, &hw.bodies, tile, hw.bodyPens[s[0] >> 6 & 3] + (s[0] & 0x3F) * 16, s[0] & 0x800, s[0] & 0x8000,
					x + 16 * (int) (s[0] & 0x800 ? wide - 1 - column : column), y + 16 * (int) (s[0] & 0x8000 ? high - 1 - row : row));
			}
		}
	}
}

// --- All together ---

static uint32_t mixedColor(uint32_t under, uint32_t over) {
	uint32_t const even = ((over & 0xFF00FF) * 127 + (under & 0xFF00FF) * 129) >> 8, odd = ((over & 0xFF00) * 127 + (under & 0xFF00) * 129) >> 8;
	return (even & 0xFF00FF) | (odd & 0xFF00);
}

// The dots of a layer over what is there already. Of the sprites only those of one priority: one hides those after it even where a map hides it.
static void lay(const struct ArcCanvas* c, const uint32_t* colors, unsigned kind) {
	size_t const count = (size_t) c->width * (size_t) c->height;
	for (size_t i = 0; i < count; i++) {
		unsigned const pen = c->dots[i] & (SEIBU_COLORS - 1);
		if (c->dots[i] != ARC_CLEAR && c->dots[i] >> PRIORITY == kind) {
			arcPicture[i] = hw.mixed[pen] ? mixedColor(arcPicture[i], colors[pen]) : colors[pen];
		}
	}
}

void seibuPictureDraw(const struct SeibuPicture* p) {
	static uint16_t mapDots[LINES * DOTS], bodyDots[LINES * DOTS];
	static uint32_t colors[SEIBU_COLORS];
	static const uint8_t order[SEIBU_LAYERS] = { SEIBU_BACK, SEIBU_MID, SEIBU_FORE, SEIBU_TEXT };  // and by the bits that switch them off
	struct ArcCanvas maps = { .dots = mapDots, .width = arcOutput.width, .height = arcOutput.height };
	struct ArcCanvas bodies = { .dots = bodyDots, .width = arcOutput.width, .height = arcOutput.height };
	unsigned const off = p->regs[OFF / 2];
	drawn = p;
	for (unsigned i = 0; i < SEIBU_COLORS; i++) {
		unsigned const red = p->colors[i] & 31, green = p->colors[i] >> 5 & 31, blue = p->colors[i] >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	memset(arcPicture, 0, (size_t) maps.width * (size_t) maps.height * sizeof(arcPicture[0]));
	if (!(off & 16)) {
		bodiesDraw(&bodies);
	} else {
		arcCanvasStart(&bodies, ARC_CLEAR);
	}
	for (unsigned i = 0; i < SEIBU_LAYERS; i++) {
		if (hw.behind) {
			lay(&bodies, colors, i);
		}
		if (!(off >> i & 1)) {
			mapDraw(&maps, order[i]);
			lay(&maps, colors, 0);
		}
		if (!hw.behind) {
			lay(&bodies, colors, i);
		}
	}
}

// --- The registers ---

uint16_t seibuPictureRead(const struct SeibuPicture* p, unsigned at) {
	return p->regs[(at >> 1) % SEIBU_REGS];
}

void seibuPictureWrite(struct SeibuPicture* p, unsigned at, uint16_t data, uint16_t mask) {
	uint16_t* const to = &p->regs[(at >> 1) % SEIBU_REGS];
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The board's side ---

static bool romsLoad(struct ArcTiles* to, const char* tag, struct ArcLayout l) {
	const struct ArcMemory* const m = arcMemory(tag);
	l.count = m ? m->size * 8 / l.step : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

void seibuPictureFree(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

bool seibuPictureLoad(const struct SeibuPictureWires* wires) {
	struct ArcMemory* const bodies = (struct ArcMemory*) arcMemory("sprites");
	struct ArcLayout tile = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 8, 12, 0, 4 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = (i & 4) * 4 + (3 - (i & 3)) + (i & 8) * 64, tile.y[i] = i * 32;
		body.x[i] = (i ^ 1) * 4, body.y[i] = i * 64;
	}
	struct ArcLayout letter = tile;
	letter.width = letter.height = 8, letter.step = 256;
	if (bodies && wires->cipher != SEIBU_PLAIN) {
		decrypt(bodies, wires->encrypted, wires->cipher == SEIBU_SEI252);
	}
	if (!romsLoad(&hw.letters, "chars", letter) || !romsLoad(&hw.tiles, "tiles", tile) || !romsLoad(&hw.bodies, "sprites", body)) {
		seibuPictureFree();
		return false;
	}
	for (unsigned i = 0; i < SEIBU_COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < PRIORITIES * BODY_PENS; i++) {
		hw.bodyPens[i / BODY_PENS][i % BODY_PENS] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) (i % BODY_PENS | i / BODY_PENS << PRIORITY);
	}
	for (const uint16_t* mixed = wires->mixed; mixed && *mixed != 0xFFFF; mixed++) {
		hw.mixed[*mixed] = true;
	}
	hw.behind = wires->behind;
	return true;
}

void seibuPicturePower(struct SeibuPicture* p) {
	memset(p, 0, sizeof(*p));
}

void seibuPictureLoaded(struct SeibuPicture* p) {
	for (unsigned i = 0; i < SEIBU_LAYERS; i++) {
		p->banks[i] &= 7;
	}
}
