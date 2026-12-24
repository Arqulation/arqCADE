/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/blstroid.cpp (BSD-3-Clause). */

// The board of 1987 with a picture of 640 dots a line: a 68000, a map whose tiles are twice as wide, and objects that a small RAM lets stand before
// the map or behind it for each pair of their colors. The program waits for a line's end by having itself halted.
//
// The map's rows can also ask for an interrupt in the middle of the picture. MAME's authors found that its program only moves the objects' list
// then, too early to be right, and leave it out: it is left out here too.

#include "atarigen.h"

#include <string.h>

enum { WIDTH = 640, HEIGHT = 240, LINE_DOTS = 912, PROGRAM = 0x40000 };
enum { MAP = 0, OBJECTS = 0x800, WORK = 0x1000, VIDEO = 0x2000 };  // words of the memory at 804000
enum { COLUMNS = 64, ROWS = 32, PALETTE = 0x200, SPACE = 0x40000 };

static struct {
	uint8_t before[0x100];                     // whether an object's color stands before a map's
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites;
	struct AtariMo objects;
	const uint32_t *dial[2], *in[2];
} hw;

// --- Memory ---

static uint16_t switches(unsigned n) {
	unsigned const lines = (atariLineBlank() ? 0x10 : 0) | (atariBlank() ? 0x20 : 0) | (atari.sound.commandWaits ? 0 : 0x40);
	return (uint16_t) ((*hw.in[n] & ~0x70u) | lines);
}

static uint16_t read(uint32_t at, uint16_t mask) {
	if (!(at & 0x800000)) {
		return 0xFFFF;
	}
	switch (at >> 10 & 0x1F) {
	case 0x1400 >> 10: return atariSoundAnswer(mask);
	case 0x1800 >> 10: return at & 2 ? 0xFFFF : (uint16_t) *hw.dial[at >> 2 & 1];
	case 0x1C00 >> 10: return switches(at >> 1 & 1);
	case 0x2000 >> 10: case 0x2400 >> 10: case 0x2800 >> 10: case 0x2C00 >> 10: return atari.palette[at >> 1 & (PALETTE - 1)];
	case 0x3000 >> 10: case 0x3400 >> 10: case 0x3800 >> 10: case 0x3C00 >> 10: return atariKeptRead(at & 0x3FF);
	default: return 0xFFFF;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (!(at & 0x800000)) {
		return;
	}
	unsigned const within = at & 0x7FFF;
	if (within < 0x1000) {
		switch (within >> 9) {
		case 0: atariKick(); break;
		case 1: atariAsk(0, 1, false); break;
		case 2: atariAsk(0, 2, false); break;
		case 3: atariKeptUnlock(); break;
		case 4:
			if (mask & 0xFF) {
				board.before[at >> 1 & 0xFF] = data & 1;
			}
			break;
		case 5: atariSoundCommand(data, mask); break;
		case 6: atariSoundReset(); break;
		default: atariHaltToBlank(); break;
		}
	} else if (within >= 0x2000 && within < 0x3000) {
		atariPut(&atari.palette[at >> 1 & (PALETTE - 1)], data, mask);
	} else if (within >= 0x3000 && within < 0x4000) {
		atariKeptWrite(at & 0x3FF, data, mask);
	}
}

static bool tested(void) {
	return !(*hw.in[0] & 0x80);
}

// --- Picture ---

static void blank(void) {
	atariAsk(0, 2, true);
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x1FFF, &atariPens[0x100 + (data >> 13) * 16], false, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true,
	.link = { 0, 0, 0xFF8 }, .tile = { 0, 0x3FFF }, .color = { 0, 0, 0, 0x0F }, .x = { 0, 0, 0, 0xFFC0 }, .y = { 0xFF80 },
	.height = { 0x0F }, .flipX = { 0, 0x8000 }, .flipY = { 0, 0x4000 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = atari.video + OBJECTS };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, 0, 0, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i], behind = c->dots[i];
		if (object != ATARI_NO_OBJECT && board.before[(behind & 8) << 4 | (behind & 0x70) | (object >> 4 & 0x0F)]) {
			c->dots[i] = object;
		}
	}
}

static void color(unsigned at, uint32_t* colors) {
	unsigned const c = atari.palette[at], red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
	colors[at] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites || tiles->size < 32 || sprites->size < 64) {
		return false;
	}
	struct ArcLayout wide = { .width = 16, .height = 8, .planes = 4, .count = (uint32_t) (tiles->size / 32), .step = 256, .plane = { 0, 1, 2, 3 } }, l = wide;
	uint32_t const half = (uint32_t) (sprites->size / 2) * 8;
	l.count = half / 256;
	for (unsigned i = 0; i < 16; i++) {
		wide.x[i] = i / 2 * 4;
		l.x[i] = (i & 2 ? 0 : half) + i / 4 * 8 + (i & 1) * 4;
	}
	for (unsigned i = 0; i < 8; i++) {
		wide.y[i] = l.y[i] = i * 32;
	}
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !arcTilesLoad(&hw.tiles, tiles, &wide) || !arcTilesLoad(&hw.sprites, sprites, &l)) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	hw.dial[0] = arcPort("DIAL0"), hw.dial[1] = arcPort("DIAL1"), hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1");
	for (uint32_t at = 0; at < 0x800000; at += SPACE) {
		arc68kMap(&atariBus[0], at, at + PROGRAM - 1, hw.rom, NULL);
	}
	for (uint32_t at = 0x804000; at < 0x1000000; at += 0x8000) {
		arc68kMap(&atariBus[0], at, at + VIDEO * 2 - 1, atari.video, atari.video);
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcWork = (struct ArcWork) { (uint8_t*) atari.video, VIDEO * 2, 0x804000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0x806000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, 0x804000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (WORK - OBJECTS) * 2, 0x805000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x802000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_I, .sides = ATARI_JSA_STEREO, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine blstroidMachine = {
	.name = "blstroid", .pace = { .second = 14318181ll * 4, .dot = 4, .main = 8, .sound = 32 },
	.mame = { .second = 14318181ll * 7159090, .dot = 7159090, .main = 14318181, .sound = 57272734 },
	.dots = 14318181, .width = WIDTH, .height = HEIGHT, .lineDots = LINE_DOTS, .lines = 262,
	.mains = 1, .kept = 0x200, .open = 0xFFFF, .sound = &soundWiring, .soundLevel = 4, .palette = PALETTE, .color = color, .draw = draw,
	.load = load, .read = read, .write = write, .unload = unload, .power = power, .blank = blank,
};
