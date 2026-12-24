/* Copyright (c) Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/ultraman.cpp (BSD-3-Clause). */

// Konami's board for ultraman, of 1991: a 68000, three 051316s for maps that turn and zoom, and the 051960's sprites.

#include "ultraman.h"
#include "k16.h"

enum { BLANK_LEVEL = 4, MAP_COLORS = 64, SPRITE_COLORS = 192 };  // the interrupt; and colors in 16s
enum Own { MAPS, BLANK_ON };

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	(void) at;
	if (!(mask & 0xFF)) {
		return;
	}
	if (n == BLANK_ON) {
		k16.registers[BLANK_ON] = data & 0x80;
		if (!k16.registers[BLANK_ON]) {
			k16Hold(0, BLANK_LEVEL, false);
		}
	} else if (k16.registers[MAPS] != (data & 0xFF)) {
		if (!arcMameLike) {
			k16Change();
		}
		k16.registers[MAPS] = data & 0xFF;
		for (unsigned i = 0; i < K16_ZOOMS; i++) {
			k16.zoom[i].endless = data >> 2 * i & 1;
		}
	}
}

static void line(unsigned line) {
	if (line == K16_BLANK && k16.registers[BLANK_ON]) {
		k16Hold(0, BLANK_LEVEL, true);
	}
}

static void reset(void) {
	for (unsigned i = 0; i < K16_ZOOMS; i++) {
		k16.zoom[i].endless = 0;
	}
}

static void cell(unsigned which, struct K051316Cell* c) {
	c->code |= (c->color & 0x07) << 8 | (uint32_t) (k16.registers[MAPS] >> (2 * which + 1) & 1) << 11;
	c->color = MAP_COLORS * which + (c->color >> 3);
}

static void cell0(struct K051316Cell* c) {
	cell(0, c);
}

static void cell1(struct K051316Cell* c) {
	cell(1, c);
}

static void cell2(struct K051316Cell* c) {
	cell(2, c);
}

static void sprite(struct K051960Cell* c) {
	c->under = c->color & 0x80 ? 0 : 1u << 1;
	c->color = SPRITE_COLORS + (c->color >> 1 & 0x3F);
	c->shadow = false;
}

// A map that doesn't go around ends at its edges. What the board shows beside the last one isn't known: here it is that map's first color. (In MAME the
// picture of two frames before stays there.)
static void show(struct KonamiPicture* p) {
	if (arcMameLike) {
		konamiPictureUnmark(p);
	} else {
		konamiPictureFill(p, 16 * MAP_COLORS * (K16_ZOOMS - 1));
	}
	for (unsigned i = K16_ZOOMS; i-- > 0;) {
		k051316Draw(&k16.zoom[i], &k16Hw.zoom[i], p, i == K16_ZOOMS - 1 ? K051316_ALL : K051316_SEEN, i == 0);
	}
	k051960Draw(&k16.sprites, &k16Hw.sprites, p, K051960_ALL);
}

static const struct K16Spot spots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x080000, 0x08FFFF, .what = K16_WORK },
	{ 0x180000, 0x183FFF, .what = K16_SCREEN },
	{ 0x1C0000, 0x1C0001, .what = K16_PORT, .n = K16_SYSTEM },
	{ 0x1C0002, 0x1C0003, .what = K16_PORT, .n = K16_P1 },
	{ 0x1C0004, 0x1C0005, .what = K16_PORT, .n = K16_P2 },
	{ 0x1C0006, 0x1C0007, .what = K16_PORT, .n = K16_DSW1 },
	{ 0x1C0008, 0x1C0009, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x1C0010, 0x1C0011, .what = K16_OWN, .n = BLANK_ON },
	{ 0x1C0018, 0x1C0019, .what = K16_OWN, .n = MAPS },
	{ 0x1C0020, 0x1C0021, .what = K16_LATCH, .half = K16_LOW },
	{ 0x1C0028, 0x1C0029, .what = K16_SOUND_NMI, .half = K16_LOW },
	{ 0x1C0030, 0x1C0031, .what = K16_DOG },
	{ 0x204000, 0x204FFF, .what = K16_ZOOM, .half = K16_LOW, .n = 0 },
	{ 0x205000, 0x205FFF, .what = K16_ZOOM, .half = K16_LOW, .n = 1 },
	{ 0x206000, 0x206FFF, .what = K16_ZOOM, .half = K16_LOW, .n = 2 },
	{ 0x207F80, 0x207F9F, .what = K16_ZOOM_SET, .half = K16_LOW, .n = 0 },
	{ 0x207FA0, 0x207FBF, .what = K16_ZOOM_SET, .half = K16_LOW, .n = 1 },
	{ 0x207FC0, 0x207FDF, .what = K16_ZOOM_SET, .half = K16_LOW, .n = 2 },
	{ 0x304000, 0x30400F, .what = K16_SPRITES_SET, .half = K16_LOW },
	{ 0x304800, 0x304FFF, .what = K16_SPRITES, .half = K16_LOW },
	{ .what = K16_END },
};

static const struct K16Machine machine = { .name = "ultraman", .hertz = 12000000, .left = 16, .width = 288, .colors = 8192, .rgb = true, .spritesRom = "k051960",
	.zoomRom = { "k051316_1", "k051316_2", "k051316_3" }, .sprite = sprite, .zoom = { cell0, cell1, cell2 }, .zoomRight = 8, .spots = spots, .reset = reset,
	.write = ownWrite, .line = line, .show = show, .sound = &konamiSoundUltraman, .roms = { .program = "audiocpu", .oki = "oki" }, .workAt = 0x080000,
	.workSize = K16_RAM };

static bool load(char* problem, size_t size) {
	if (!k16Load(&machine, 1, problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, sizeof(k16.ram), 0x080000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, sizeof(k16.colors), 0 };
	arcWatched[2] = (struct ArcWork) { k16.sprites.ram, sizeof(k16.sprites.ram), 0 };
	for (unsigned i = 0; i < K16_ZOOMS; i++) {
		arcWatched[3 + i] = (struct ArcWork) { k16.zoom[i].ram, sizeof(k16.zoom[i].ram), 0 };
	}
	return true;
}

const struct ArcBoard ultramanBoard = { "Konami's ultraman", load, k16Unload, k16Power, k16Frame, k16Mode };
