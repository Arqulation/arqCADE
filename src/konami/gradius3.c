/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/gradius3.cpp (BSD-3-Clause). */

// Konami's gradius3 of 1989: two 68000s, of which the second makes the picture. The 052109's tiles are in a RAM here, into which it copies them
// from the sprites' ROMs, many in every frame.

#include "gradius3.h"
#include "k16.h"

#include <stdlib.h>
#include <string.h>

enum { FIRST_BLANK = 2, SECOND_BLANK = 1, SECOND_LIST = 2, SECOND_ASKED = 4 };         // interrupts
enum Own { CONTROL, ASK_SECOND, SECOND_MASK, TILES, SHAPES, SPRITE_ROMS };              // SECOND_MASK's number is its register's too
enum { CONTROL_PRIORITY = 0x04, CONTROL_SECOND = 0x08, CONTROL_BLANK = 0x20 };
enum { SHAPE_WORDS = 0x10000, SHAPE_COUNT = SHAPE_WORDS / 16, SHAPE_DOTS = 64, SPRITE_ROM_SIZE = 0x200000, RAM = 0x4000 };
enum { MAP_0 = 1, MAP_1 = 2, MAP_2 = 4, MAPS = 7 };                                     // marks

static uint16_t shapes[SHAPE_WORDS];  // the tiles, a part of the state
static const uint8_t* spriteRoms;

// A word is four dots of a tile's line.
static void shapeDecode(unsigned at) {
	uint8_t* const dots = k16Hw.tiles.tiles.dots + 4 * at;
	for (unsigned i = 0; i < 4; i++) {
		dots[i] = shapes[at] >> (12 - 4 * i) & 15;
	}
}

static void shapesDecode(void) {
	for (unsigned i = 0; i < SHAPE_WORDS; i++) {
		shapeDecode(i);
	}
}

// --- The registers ---

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	(void) mask;
	return n == TILES ? k052109Read(&k16.tiles, &k16Hw.tiles, at) : n == SPRITE_ROMS ? (uint16_t) (spriteRoms[2 * at + 1] << 8 | spriteRoms[2 * at]) : 0;
}

static void control(uint8_t data) {
	if (!arcMameLike && ((k16.registers[CONTROL] ^ data) & CONTROL_PRIORITY)) {
		k16Change();
	}
	k16.registers[CONTROL] = data;
	k16SecondHold(!(data & CONTROL_SECOND));
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case CONTROL:
		if (mask & 0xFF00) {
			control((uint8_t) (data >> 8));
		}
		break;
	case ASK_SECOND:
		if (k16.registers[SECOND_MASK] & 4) {
			k16Ask(1, SECOND_ASKED);
		}
		break;
	case SECOND_MASK: k16.registers[SECOND_MASK] = mask & 0xFF00 ? data >> 8 & 7 : k16.registers[SECOND_MASK]; break;
	case TILES: {  // The chip is on the lower half and doesn't ask which is meant: a byte written to an even address is on both.
		uint8_t const byte = (uint8_t) (mask & 0xFF ? data : data >> 8);
		if (!arcMameLike && at < K052109_RAM && k16.tiles.ram[at] != byte) {
			k16Change();
		}
		k052109Write(&k16.tiles, &k16Hw.tiles, at, byte);
		break;
	}
	case SHAPES: {
		uint16_t const word = k16Mixed(shapes[at], data, mask);
		if (word != shapes[at]) {
			if (!arcMameLike) {
				k16Change();
			}
			shapes[at] = word;
			shapeDecode(at);
		}
		break;
	}
	default: break;
	}
}

static void line(unsigned line) {
	if (line == K16_BLANK) {
		if (k16.registers[CONTROL] & CONTROL_BLANK) {
			k16Ask(0, FIRST_BLANK);
		}
		if (k16.registers[SECOND_MASK] & 1) {
			k16Ask(1, SECOND_BLANK);
		}
	} else if (line == K16_FIRST && (k16.registers[SECOND_MASK] & 2)) {
		k16Ask(1, SECOND_LIST);
	}
}

static void reset(void) {
	k16SecondHold(true);
}

// --- The picture ---

// MAME writes the numbers 0 to 3 into the 052109's four banks before each picture, as the program gives them others. The program doesn't use them:
// it tells the chip to leave the colors' bits as they are.
static void tile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 0, 32, 48 };
	(void) bank;
	c->code |= (c->color & 0x01) << 8 | (c->color & 0x1C) << 7;
	c->color = first[layer] + (c->color >> 5);
}

static void sprite(struct K051960Cell* c) {
	static const uint8_t under[2][4] = { { MAP_0 | MAP_2, MAP_0, MAP_0 | MAP_2, MAPS }, { MAP_1 | MAP_2, MAP_2, 0, MAPS } };
	uint32_t const color = c->color;
	c->under = 0;
	for (unsigned marks = 0, hides = under[k16.registers[CONTROL] & CONTROL_PRIORITY ? 1 : 0][color >> 5 & 3]; marks < 8; marks++) {
		c->under |= marks & hides ? 1u << marks : 0;
	}
	c->code |= (color & 0x01) << 13;
	c->color = 16 + (color >> 1 & 15);
}

static void show(struct KonamiPicture* p) {
	static const uint8_t orders[2][3] = { { 1, 2, 0 }, { 0, 1, 2 } };
	const uint8_t* const order = orders[k16.registers[CONTROL] & CONTROL_PRIORITY ? 1 : 0];
	konamiPictureUnmark(p);
	for (unsigned i = 0; i < 3; i++) {
		k052109Draw(&k16.tiles, &k16Hw.tiles, p, order[i], K052109_ALL, i == 0, (uint8_t) (1 << order[i]));
	}
	k051960Draw(&k16.sprites, &k16Hw.sprites, p, K051960_ALL);
}

// --- The machine ---

static const struct K16Spot firstSpots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x040000, 0x043FFF, .what = K16_WORK },
	{ 0x080000, 0x080FFF, .what = K16_SCREEN },
	{ 0x0C0000, 0x0C0001, .what = K16_OWN, .n = CONTROL },
	{ 0x0C8000, 0x0C8001, .what = K16_PORT, .n = K16_SYSTEM },
	{ 0x0C8002, 0x0C8003, .what = K16_PORT, .n = K16_P1 },
	{ 0x0C8004, 0x0C8005, .what = K16_PORT, .n = K16_P2 },
	{ 0x0C8006, 0x0C8007, .what = K16_PORT, .n = K16_DSW3 },
	{ 0x0D0000, 0x0D0001, .what = K16_PORT, .n = K16_DSW1 },
	{ 0x0D0002, 0x0D0003, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x0D8000, 0x0D8001, .what = K16_OWN, .n = ASK_SECOND },
	{ 0x0E0000, 0x0E0001, .what = K16_DOG },
	{ 0x0E8000, 0x0E8001, .what = K16_LATCH, .half = K16_HIGH },
	{ 0x0F0000, 0x0F0001, .what = K16_ASK },
	{ 0x100000, 0x103FFF, .what = K16_WORK, .from = 2 * RAM },
	{ 0x14C000, 0x153FFF, .what = K16_OWN, .n = TILES },
	{ 0x180000, 0x19FFFF, .what = K16_MEMORY_READ },
	{ 0x180000, 0x19FFFF, .what = K16_OWN, .n = SHAPES },
	{ .what = K16_END },
};
static const struct K16Spot secondSpots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x100000, 0x103FFF, .what = K16_WORK, .from = RAM },
	{ 0x140000, 0x140001, .what = K16_OWN, .n = SECOND_MASK },
	{ 0x200000, 0x203FFF, .what = K16_WORK, .from = 2 * RAM },
	{ 0x24C000, 0x253FFF, .what = K16_OWN, .n = TILES },
	{ 0x280000, 0x29FFFF, .what = K16_MEMORY_READ },
	{ 0x280000, 0x29FFFF, .what = K16_OWN, .n = SHAPES },
	{ 0x2C0000, 0x2C000F, .what = K16_SPRITES_SET, .half = K16_LOW },
	{ 0x2C0800, 0x2C0FFF, .what = K16_SPRITES, .half = K16_LOW },
	{ 0x400000, 0x5FFFFF, .what = K16_OWN, .n = SPRITE_ROMS },
	{ .what = K16_END },
};

static bool shapesLoad(void) {
	const struct ArcMemory* const roms = arcMemory("k051960");
	k16Hw.tiles.tiles = (struct ArcTiles) { calloc(SHAPE_COUNT, SHAPE_DOTS), SHAPE_COUNT, 8, 8 };
	k16Hw.memory[0] = (struct K16Memory) { shapes, sizeof(shapes) };
	spriteRoms = roms ? roms->data : NULL;
	arcStatePart(shapes, sizeof(shapes), shapesDecode);
	return roms && roms->size >= SPRITE_ROM_SIZE && k16Hw.tiles.tiles.dots;
}

static void shapesPower(void) {
	memset(shapes, 0, sizeof(shapes));
	shapesDecode();
}

static const struct K16Machine machine = { .name = "gradius3", .hertz = 10000000, .left = 0, .width = 320, .colors = 2048, .rgb = true,
	.planes = K051960_PLANES_PACKED, .spritesRom = "k051960", .tile = tile, .sprite = sprite, .spots = firstSpots, .secondSpots = secondSpots, .load = shapesLoad,
	.power = shapesPower, .reset = reset, .read = ownRead, .write = ownWrite, .line = line, .show = show, .sound = &konamiSoundGradius3,
	.roms = { .program = "audiocpu", .pcm = { "k007232" } }, .workAt = 0x040000, .workSize = RAM };

static bool load(char* problem, size_t size) {
	if (!k16Load(&machine, 1, problem, size)) {
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		static const uint32_t places[3] = { 0x040000, 0x100000, 0x100000 };
		arcWatched[i] = (struct ArcWork) { (uint8_t*) k16.ram + i * RAM, RAM, places[i] };
	}
	arcWatched[3] = (struct ArcWork) { (uint8_t*) k16.colors, 0x1000, 0 };
	arcWatched[4] = (struct ArcWork) { k16.tiles.ram, sizeof(k16.tiles.ram), 0 };
	arcWatched[5] = (struct ArcWork) { k16.sprites.ram, sizeof(k16.sprites.ram), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) shapes, sizeof(shapes), 0 };
	return true;
}

const struct ArcBoard gradius3Board = { "Konami's gradius3", load, k16Unload, k16Power, k16Frame, k16Mode };
