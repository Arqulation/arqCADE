/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/vindictr.cpp (BSD-3-Clause). */

// The board of 1988: a 68010, whose picture has the colors in eight brightnesses, and whose letters' map gives orders to what makes the picture in
// the columns that aren't seen.

#include "atarigen.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x60000, SPACE = 0x400000 };
enum { MAP = 0, OBJECTS = 0x1000, LETTERS = 0x2000, BANDS = 0x27C0, WORK = 0x2800, VIDEO = 0x4000 };  // words of the memory at 3F0000
enum { COLUMNS = 64, ROWS = 64, ORDERS = 42, LETTERS_ALL = 0x7C0, SCROLLS = 0x1FF, PALETTE = 0x800, BRIGHT = 8 };

static struct {
	uint16_t x, y, objectsX;                   // the scrolls
	uint8_t bank, spare;                       // of the map's tiles
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, letters;
	struct AtariMo objects;
	const uint32_t* in[3];
} hw;

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	at &= SPACE - 2;
	if (at >= 0x0E0000 && at < 0x0E0400) {
		return atariKeptRead(at);
	}
	switch (at >> 4) {
	case 0x26000: return (uint16_t) *hw.in[0];
	case 0x26001: {
		unsigned const taken = (atariBlank() ? 1 : 0) | (atari.sound.answerWaits ? 4 : 0) | (atari.sound.commandWaits ? 8 : 0);
		return (uint16_t) (((*hw.in[1] | 0x0D) & ~taken) ^ 0x10);
	}
	case 0x26002: return (uint16_t) *hw.in[2];
	case 0x26003: return at == 0x260030 ? atariSoundAnswer(mask) : 0xFFFF;
	default: return 0xFFFF;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	at &= SPACE - 2;
	if (at >= 0x1F0000 && at < 0x200000) {
		atariKeptUnlock();
	} else if (at >= 0x0E0000 && at < 0x0E0400) {
		atariKeptWrite(at, data, mask);
	}
	switch (at) {
	case 0x2E0000: atariKick(); break;
	case 0x360000: atariAsk(0, 4, false); break;
	case 0x360020: atariSoundReset(); break;
	case 0x360030: atariSoundCommand(data, mask); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[1] & 2);
}

// --- Picture ---

static void line(int now) {
	int const at = (now >= 8 ? now / 8 - 1 : ROWS / 2 - 2) * COLUMNS;
	if (at >= LETTERS_ALL) {
		return;
	}
	for (unsigned column = ORDERS; column < COLUMNS; column++) {
		uint16_t const order = atari.video[LETTERS + at + (int) column], value = order & SCROLLS;
		uint16_t* to = NULL;
		uint16_t scroll = value;
		switch (order >> 9 & 7) {
		case 2:
			if (board.bank != (order & 7)) {
				atariDrawTo(now);
				board.bank = order & 7;
			}
			break;
		case 3: to = &board.x; break;
		case 4: to = &board.objectsX; break;
		case 6: atariAsk(0, 4, true); break;
		case 7: to = &board.y, scroll = (uint16_t) ((value - (now >= HEIGHT ? now - HEIGHT : now)) & SCROLLS); break;
		default: break;
		}
		if (to && *to != scroll) {
			atariDrawTo(now);
			*to = scroll;
		}
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + column * ROWS + row];
	return (struct ArcCell) { board.bank * 0x1000u + (data & 0xFFF), &atariPens[0x200 + (data >> 12 & 7) * 0x20], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x3FF, atariLetters[data >> 15][(data >> 10 & 0x0F) | (data >> 9 & 0x20)], false, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .band = 8, .colors = 0x100,
	.link = { 0, 0, 0, 0x3FF }, .tile = { 0x7FFF }, .color = { 0, 0x0F }, .x = { 0, 0xFF80 }, .y = { 0, 0, 0xFF80 },
	.width = { 0, 0, 0x38 }, .height = { 0, 0, 7 }, .flipX = { 0, 0, 0x40 }, .priority = { 0, 0x70 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = board.objectsX, .y = board.y };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x, board.y, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i];
		if (object != ATARI_NO_OBJECT && !(object >> ATARI_PRIORITY & 4)) {
			if ((object & 0x0F) != 1) {
				c->dots[i] = object & ATARI_COLOR;
			} else if (object & 0xF0) {
				c->dots[i] |= 0x100;               // (its shadow)
			}
		}
	}
	arcMap(c, &hw.letters, COLUMNS, LETTERS_ALL / COLUMNS, 0, 0, false, false, letter);
	for (int y = c->top; y < c->bottom; y++) {
		uint16_t *const to = c->dots + y * WIDTH, *const from = o->dots + y * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			if (from[x] != ATARI_NO_OBJECT && from[x] >> ATARI_PRIORITY & 4) {
				if (from[x] & 2) {
					atariMoStain(to, from, x, WIDTH);
				}
				if (from[x] & 8) {
					to[x] |= (uint16_t) ((~from[x] & 0xE0) << 6);
				}
			}
		}
	}
}

static void color(unsigned at, uint32_t* colors) {
	unsigned const c = atari.palette[at];
	for (unsigned i = 0; i < BRIGHT; i++) {
		unsigned const step = ((c >> 12) + i * 2) & 15, level = step ? step + 2 : 0;
		colors[at + i * PALETTE] = (c >> 8 & 15) * level << 16 | (c >> 4 & 15) * level << 8 | (c & 15) * level;
	}
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters);
}

static void loaded(void) {
	board.x &= SCROLLS, board.y &= SCROLLS, board.objectsX &= SCROLLS, board.bank &= 7;
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !atariPlanesLoad(&hw.tiles, "sprites_pf", false) || !atariLettersLoad(&hw.letters, "chars", 0)) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.tiles);
	hw.in[0] = arcPort("260000"), hw.in[1] = arcPort("260010"), hw.in[2] = arcPort("260020");
	for (uint32_t at = 0; at < 0x1000000; at += SPACE) {
		arc68kMap(&atariBus[0], at, at + PROGRAM - 1, hw.rom, NULL);
		arc68kMap(&atariBus[0], at + 0x3E0000, at + 0x3E0FFF, atari.palette, atari.palette);
		arc68kMap(&atariBus[0], at + 0x3F0000, at + 0x3F7FFF, atari.video, atari.video);
		arc68kMap(&atariBus[0], at + 0x3F8000, at + 0x3FFFFF, atari.video, atari.video);
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) atari.video, VIDEO * 2, 0x3F0000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0x3F5000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, 0x3F0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (LETTERS - OBJECTS) * 2, 0x3F2000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (WORK - LETTERS) * 2, 0x3F4000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x3E0000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_I, .sides = ATARI_JSA_STEREO, .hasPokey = true, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine vindictrMachine = {
	.name = "vindictr", .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262,
	.isTen = true, .mains = 1, .kept = 0x200, .open = 0xFFFF, .sound = &soundWiring, .soundLevel = 6, .palette = PALETTE, .color = color, .draw = draw,
	.load = load, .read = read, .write = write, .unload = unload, .power = power, .every = 8, .line = line,
};
