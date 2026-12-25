/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/badlands.cpp and badlands_v.cpp (BSD-3-Clause). */

// The driving board of 1989: a small one, whose picture doesn't scroll and whose sound is on it too (a 6502 and a YM2151, as on JSA II). It has two
// steering wheels, and two pedals that are switches: the board makes a place of each, which runs back while the pedal is down.

#include "atarigen.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x40000, COLUMNS = 64, ROWS = 32, PLAYERS = 2, REST = 0x80 };
enum { MAP = 0, OBJECTS = 0x800, WORK = 0x900, VIDEO = 0x1000, PALETTE = 0x200 };  // words of the memory at FFE000; and of the palette, which has bytes
enum { BANK = 0x1000, OBJECT_COLORS = 0x80, SOUND_LINES = 64 };

static struct {
	uint8_t pedal[PLAYERS], bank, spare[5];   // the bank: of the map's tiles
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites;
	struct AtariMo objects;
	const uint32_t *in, *wheel[PLAYERS], *pedals;
} hw;

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	switch (at >> 13) {
	case 0xFC0000 >> 13: return atari.sound.commandWaits ? 0xFFFF : 0xFEFF;
	case 0xFD0000 >> 13: return atariKeptRead(at);
	case 0xFE4000 >> 13: return (uint16_t) ((*hw.in & 0xFFBF) | (atariBlank() ? 0x40 : 0));
	case 0xFE6000 >> 13: return (at & 0x1FFE) > 6 ? 0 : at & 4 ? board.pedal[at >> 1 & 1] : (uint16_t) *hw.wheel[at >> 1 & 1];
	case 0xFEA000 >> 13: return (uint16_t) (atariSoundAnswer(mask >> 8) << 8);
	case 0xFFC000 >> 13: return at < 0xFFC400 ? atari.palette[at >> 1 & (PALETTE - 1)] : 0;
	default: return 0;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at >> 13) {
	case 0xFC0000 >> 13: atariSoundReset(); break;
	case 0xFD0000 >> 13: atariKeptWrite(at, data, mask); break;
	case 0xFE0000 >> 13: atariKick(); break;
	case 0xFE2000 >> 13: atariAsk(0, 1, false); break;
	case 0xFE8000 >> 13: atariSoundCommand(data >> 8, mask >> 8); break;
	case 0xFEC000 >> 13:
		if (mask & 0xFF && board.bank != (data & 1)) {
			atariDrawTo(atariLine() + 1);
			board.bank = data & 1;
		}
		break;
	case 0xFEE000 >> 13: atariKeptUnlock(); break;
	case 0xFFC000 >> 13:
		if (at < 0xFFC400 && mask & 0xFF00) {
			atari.palette[at >> 1 & (PALETTE - 1)] = data & 0xFF00;
		}
		break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in & 0x80);
}

static void blank(void) {
	for (unsigned n = 0; n < PLAYERS; n++) {
		board.pedal[n] = (uint8_t) (board.pedal[n] - !(*hw.pedals >> n & 1));
	}
	atariAsk(0, 1, true);
}
static void line(int now) {
	if (now < HEIGHT && now % SOUND_LINES == 0) {
		atariJsaAsk();
	}
}

// --- Picture ---

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + row * COLUMNS + column];
	return (struct ArcCell) { (data & 0x1FFFu) + (data & BANK && board.bank ? BANK : 0), &atariPens[(data >> 13) * 16], false, false };
}

static const struct AtariMoWiring objectsWiring = {
	.split = true, .colors = OBJECT_COLORS, .link = { 0x3F }, .tile = { 0x0FFF }, .color = { 0, 0, 0, 7 }, .x = { 0, 0, 0, 0xFF80 }, .y = { 0, 0xFF80 },
	.height = { 0, 0x0F }, .priority = { 0, 0, 0, 8 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = atari.video + OBJECTS };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, 0, 0, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i];
		if (object != ATARI_NO_OBJECT && (object >> ATARI_PRIORITY || !(c->dots[i] & 8))) {
			c->dots[i] = object & ATARI_COLOR;
		}
	}
}

static void color(unsigned at, uint32_t* colors) {  // (each half of a color is a word's upper half)
	colors[at / 2] = atariColor((uint16_t) (atari.palette[at & ~1u] | atari.palette[at | 1] >> 8));
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
}

static bool spritesLoad(void) {
	const struct ArcMemory* const from = arcMemory("sprites");
	if (!from) {
		return false;
	}
	struct ArcLayout l = { .width = 16, .height = 8, .planes = 4, .count = from->size / 64, .step = 512, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i * 4, l.y[i & 7] = (i & 7) * 64;
	}
	return arcTilesLoad(&hw.sprites, from, &l);
}

static void loaded(void) {
	board.bank &= 1;
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !atariPackedLoad(&hw.tiles, "tiles") || !spritesLoad()) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	hw.in = arcPort("FE4000"), hw.wheel[0] = arcPort("FE6000"), hw.wheel[1] = arcPort("FE6002"), hw.pedals = arcPort("PEDALS");
	arc68kMap(&atariBus[0], 0x000000, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0xFFE000, 0xFFFFFF, atari.video, atari.video);
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0xFFF200 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, 0xFFE000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (WORK - OBJECTS) * 2, 0xFFF000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0xFFC000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
}
static void reset(void) {
	board.pedal[0] = board.pedal[1] = REST;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_BADLANDS, .sides = ATARI_JSA_ONE, .noSamples = true, .gain = 0.5, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine badlandsMachine = {
	.name = "badlands", .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262,
	.mains = 1, .kept = 0x800, .sound = &soundWiring, .soundLevel = 2, .palette = PALETTE, .color = color, .draw = draw, .load = load, .read = read,
	.write = write, .unload = unload, .power = power, .reset = reset, .blank = blank, .every = 1, .line = line,
};
