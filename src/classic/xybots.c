/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/xybots.cpp (BSD-3-Clause). */

// The board of 1987 whose program is guarded by a SLAPSTIC: a 68000, a map, a map of letters, and 64 objects that aren't in lists. Every color of
// the map has a priority of its own, and so has every object.

#include "atarigen.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x40000, GUARDED = 0x8000, BANK = 0x2000 };
enum { LETTERS = 0, WORK = 0x800, OBJECTS = 0x1700, MAP = 0x1800, VIDEO = 0x2000 };  // words of the memory at 800000
enum { COLUMNS = 64, ROWS = 32, PALETTE = 0x400, MIRROR = 0x40000, HALF_LINE = 0x400 };

static struct {
	uint16_t half, spare;                      // MAME's stand-in for a bit that says in which half of a line the picture is
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites, letters;
	struct AtariMo objects;
	struct AtariGuard guard;
	const uint32_t* in[2];
} hw;

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	if (!(at & 0x800000)) {
		return 0xFFFF;
	}
	switch (at >> 8 & 0x7F) {
	case 0x60: return atariSoundAnswer(mask);
	case 0x61: return (uint16_t) *hw.in[0];
	case 0x62: {
		unsigned const lines = (atari.sound.commandWaits ? 0 : 0x200) | (atariBlank() ? 0x800 : 0);
		uint16_t const data = (uint16_t) (((*hw.in[1] & ~0xA00u) | lines) ^ board.half ^ HALF_LINE);
		board.half ^= HALF_LINE;
		return data;
	}
	default: break;
	}
	switch (at >> 12 & 7) {
	case 4: return atari.palette[at >> 1 & (PALETTE - 1)];
	case 5: return atariKeptRead(at & 0x3FF);
	default: return 0xFFFF;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (!(at & 0x800000)) {
		return;
	}
	switch (at >> 8 & 0x7F) {
	case 0x68: atariKeptUnlock(); return;
	case 0x69: atariSoundCommand(data, mask); return;
	case 0x6A: atariKick(); return;
	case 0x6B: atariAsk(0, 1, false); return;
	case 0x6E: atariSoundReset(); return;
	default: break;
	}
	switch (at >> 12 & 7) {
	case 4: atariPut(&atari.palette[at >> 1 & (PALETTE - 1)], data, mask); break;
	case 5: atariKeptWrite(at & 0x3FF, data, mask); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[1] & 0x100);
}

// --- Picture ---

static void blank(void) {
	atariAsk(0, 1, true);
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x1FFF, &atariPens[0x200 + (data >> 11 & 0x0F) * 16], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x3FF, atariLetters[data >> 15][data >> 12 & 7], false, false };
}

static const struct AtariMoWiring objectsWiring = {
	.colors = 0x100,
	.link = { 0x3F }, .tile = { 0x3FFF }, .color = { 0, 0, 0, 0x0F }, .x = { 0, 0, 0, 0xFF80 }, .y = { 0, 0, 0xFF80 },
	.height = { 0, 0, 7 }, .flipX = { 0x8000 }, .priority = { 0, 0x0F },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = atari.video + OBJECTS };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, 0, 0, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i];
		if (object != ATARI_NO_OBJECT) {
			unsigned const priority = object >> ATARI_PRIORITY ^ 15, color = c->dots[i] >> 4 & 0x0F, dot = object & ATARI_COLOR;
			if ((object & 0x0F) <= 1) {
				c->dots[i] = priority < color ? (uint16_t) dot : c->dots[i];
			} else if (priority <= color) {
				c->dots[i] = (uint16_t) (object & 0x80 ? dot ^ 0x2F0 : dot);
			}
		}
	}
	arcMap(c, &hw.letters, COLUMNS, ROWS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColorBright(atari.palette[at]);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.letters);
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !atariPackedLoad(&hw.tiles, "tiles") || !atariPackedLoad(&hw.sprites, "sprites") ||
		!atariLettersLoad(&hw.letters, "chars", 0)) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	hw.in[0] = arcPort("FFE100"), hw.in[1] = arcPort("FFE200");
	for (uint32_t at = 0; at < 0x800000; at += MIRROR) {
		arc68kMap(&atariBus[0], at, at + GUARDED - 1, hw.rom, NULL);
		arc68kMap(&atariBus[0], at + 0x10000, at + PROGRAM - 1, hw.rom + 0x10000 / 2, NULL);
	}
	for (uint32_t at = 0x800000; at < 0x1000000; at += 0x8000) {
		arc68kMap(&atariBus[0], at, at + VIDEO * 2 - 1, atari.video, atari.video);
	}
	hw.guard = (struct AtariGuard) { { .chip = 107, .start = GUARDED, .end = 0xFFFF, .mirror = 0x7C0000, .isWide = true }, hw.rom + GUARDED / 2, BANK };
	atariGuard(&hw.guard);
	arcStatePart(&board, sizeof(board), NULL);
	arcWork = (struct ArcWork) { (uint8_t*) atari.video, VIDEO * 2, 0x800000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (OBJECTS - WORK) * 2, 0x801000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (WORK - LETTERS) * 2, 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (MAP - OBJECTS) * 2, 0x802E00 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (VIDEO - MAP) * 2, 0x803000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x804000 };
	return true;
}

static void power(void) {
	board.half = HALF_LINE, board.spare = 0;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_I, .sides = ATARI_JSA_CROSSED, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine xybotsMachine = {
	.name = "xybots", .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262,
	.mains = 1, .kept = 0x200, .open = 0xFFFF, .sound = &soundWiring, .soundLevel = 2, .palette = PALETTE, .color = color, .draw = draw,
	.load = load, .read = read, .write = write, .unload = unload, .power = power, .blank = blank,
};
