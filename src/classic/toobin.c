/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/toobin.cpp (BSD-3-Clause). */

// The board of 1988 with a finer picture, of 512 x 384 dots: a 68010 of 8 MHz, a map of 128 x 64 tiles, some of which stand before the objects, and
// an interrupt at any line that the program likes. Half of the colors can be darkened together.

#include "atarigen.h"

#include <string.h>

enum { HERTZ = 16000000, WIDTH = 512, HEIGHT = 384, LINE_DOTS = 640, LINES = 416, PROGRAM = 0x80000 };
enum { MAP = 0, LETTERS = 0x4000, OBJECTS = 0x4C00, VIDEO = 0x5000, WORK = 0x2000 };  // words of the memory at C00000; and those of the other
enum { COLUMNS = 128, ROWS = 64, LETTER_COLUMNS = 64, LETTER_ROWS = 48, PALETTE = 0x400, BEFORE = 0x4000, BRIGHTEST = 31 };

static struct {
	int64_t asking;                            // when the line begins that the program wants an interrupt at
	uint16_t askingLine, x, y, first;          // that line, the scrolls (in 64ths of a dot), and the objects' list
	uint8_t bright, spare[7];                  // of the colors that are darkened
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites, letters;
	struct AtariMo objects;
	const uint32_t* in[2];
} hw;
static uint16_t before[16][16];                // the colors of tiles that stand before objects with their upper eight

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	if ((at & 0x820000) != 0x820000) {
		return (at & 0xC38000) == 0xC10000 ? atari.palette[at >> 1 & (PALETTE - 1)] : 0;
	}
	switch (at >> 11 & 0x1F) {
	case 0x8000 >> 11: return (at & 0xFFC0) == 0x8380 ? board.first : 0;
	case 0x8800 >> 11: return (uint16_t) *hw.in[0];
	case 0x9000 >> 11: {
		unsigned const taken = (atariLineBlank() ? 0x2000 : 0) | (atariBlank() ? 0x4000 : 0) | (atari.sound.commandWaits ? 0x8000 : 0);
		return (uint16_t) ((*hw.in[1] | 0xE000) & ~taken);
	}
	case 0x9800 >> 11: return atariSoundAnswer(mask);
	case 0xA000 >> 11: case 0xA800 >> 11: case 0xB000 >> 11: case 0xB800 >> 11: return atariKeptRead(at & 0x3FF);
	default: return 0;
	}
}

// What changes the picture from here on: the lines up to this one are drawn as it was
static void change(uint16_t* to, uint16_t data, uint16_t mask) {
	uint16_t now = *to;
	atariPut(&now, data, mask);
	if (now != *to) {
		atariDrawTo(atariLine() + 1);
		*to = now;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if ((at & 0x820000) != 0x820000) {
		if ((at & 0xC38000) == 0xC10000) {
			atariPut(&atari.palette[at >> 1 & (PALETTE - 1)], data, mask);
		}
		return;
	}
	switch (at >> 8 & 0xFF) {
	case 0x80: atariKick(); break;
	case 0x81: atariSoundCommand(data, mask); break;
	case 0x83:
		switch (at >> 6 & 3) {
		case 0:
			if (mask & 0xFF && board.bright != (~data & BRIGHTEST)) {
				board.bright = ~data & BRIGHTEST;
				atariColorsOld();
			}
			break;
		case 1: {
			uint16_t line = board.askingLine;
			atariPut(&line, data, mask);
			if (line != board.askingLine) {
				board.askingLine = line;
				board.asking = atariNext(line & 0x1FF, 0);
				atariStop();
			}
			break;
		}
		case 2: change(&board.first, data, mask); break;
		default: atariAsk(0, 1, false); break;
		}
		break;
	case 0x84: atariSoundReset(); break;
	case 0x85: atariKeptUnlock(); break;
	case 0x86: change(&board.x, data, mask); break;
	case 0x87: change(&board.y, data, mask); break;
	default:
		if ((at & 0xE000) == 0xA000) {
			atariKeptWrite(at & 0x3FF, data, mask);
		}
		break;
	}
}

static bool tested(void) {
	return !(*hw.in[1] & 0x1000);
}

// --- The interrupt ---

static int64_t next(void) {
	return board.asking;
}
static void happen(int64_t now) {
	(void) now;
	atariAsk(0, 1, true);
	board.asking += atariFrame();
}

// --- Picture ---

static struct ArcCell tile(unsigned column, unsigned row) {
	const uint16_t* const cell = atari.video + MAP + (row * COLUMNS + column) * 2;
	unsigned const color = cell[0] & 0x0F;
	return (struct ArcCell) { cell[1] & 0x3FFF, cell[0] & 0x30 ? before[color] : &atariPens[color * 16], cell[1] >> 14 & 1, cell[1] >> 15 };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * LETTER_COLUMNS + column];
	return (struct ArcCell) { data & 0x3FF, atariLetters[0][data >> 12], data >> 10 & 1, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .byColumns = true, .band = 1024, .colors = 0x100,
	.link = { 0, 0, 0xFF }, .tile = { 0, 0x3FFF }, .color = { 0, 0, 0, 0x0F }, .x = { 0, 0, 0, 0xFFC0 }, .y = { 0x7FC0 },
	.width = { 7 }, .height = { 0x38 }, .flipX = { 0, 0x4000 }, .flipY = { 0, 0x8000 }, .still = { 0x8000 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = &board.first, .x = board.x >> 6, .y = board.y >> 6 & 0x1FF };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x >> 6, board.y >> 6, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		if (o->dots[i] != ATARI_NO_OBJECT && !(c->dots[i] & BEFORE)) {
			c->dots[i] = o->dots[i];
		}
	}
	arcMap(c, &hw.letters, LETTER_COLUMNS, LETTER_ROWS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	unsigned const c = atari.palette[at];
	float const bright = c >> 15 ? 1.0f : (float) (board.bright / (double) BRIGHTEST);
	uint32_t made = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned const level = (c >> (10 - i * 5) & 31) * 224 >> 5;
		made = made << 8 | (uint32_t) ((float) (level ? level + 38 : 0) * bright);
	}
	colors[at] = made;
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.letters);
}

static void loaded(void) {
	board.asking = board.asking < 0 ? ATARI_NEVER : board.asking;
	board.bright &= BRIGHTEST;
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites || tiles->size < 32 || sprites->size < 128) {
		return false;
	}
	uint32_t const half = (uint32_t) (tiles->size / 2) * 8, halfSprites = (uint32_t) (sprites->size / 2) * 8;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 4 * 8 + i % 4, l.y[i] = i * 16;
	}
	struct ArcLayout large = l;
	large.width = large.height = 16, large.count = halfSprites / 512, large.step = 512, large.plane[0] = halfSprites, large.plane[1] = halfSprites + 4;
	for (unsigned i = 0; i < 16; i++) {
		large.y[i] = i * 32;
	}
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !arcTilesLoad(&hw.tiles, tiles, &l) || !arcTilesLoad(&hw.sprites, sprites, &large) ||
		!atariLettersLoad(&hw.letters, "chars", 0x200)) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	for (unsigned i = 0; i < 0x100; i++) {
		before[i / 16][i % 16] = (uint16_t) (i | (i & 8 ? BEFORE : 0));
	}
	hw.in[0] = arcPort("FF8800"), hw.in[1] = arcPort("FF9000");
	// (The bits 19 to 21 of an address count nowhere)
	for (uint32_t at = 0; at < 0x400000; at += PROGRAM) {
		arc68kMap(&atariBus[0], at, at + PROGRAM - 1, hw.rom, NULL);
	}
	for (uint32_t at = 0; at < 0x1000000; at += 0x2000) {
		uint32_t const seen = at & 0xC7FFFF;
		if (seen >= 0xC00000 && seen < 0xC08000) {
			arc68kMap(&atariBus[0], at, at + 0x1FFF, atari.video + (seen & 0x7FFF) / 2, atari.video + (seen & 0x7FFF) / 2);
		} else if ((seen & 0xC38000) == 0xC08000) {
			arc68kMap(&atariBus[0], at, at + 0x1FFF, atari.video + LETTERS, atari.video + LETTERS);
		} else if ((seen & 0x82C000) == 0x82C000) {
			arc68kMap(&atariBus[0], at, at + 0x1FFF, atari.ram + (seen & 0x2000) / 2, atari.ram + (seen & 0x2000) / 2);
		}
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) atari.ram, WORK * 2, 0x82C000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (LETTERS - MAP) * 2, 0xC00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (OBJECTS - LETTERS) * 2, 0xC08000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (VIDEO - OBJECTS) * 2, 0xC09800 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0xC10000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.asking = ATARI_NEVER;
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	(void) sums, (void) n;
	board.asking -= board.asking == ATARI_NEVER ? 0 : frame;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_I, .sides = ATARI_JSA_STEREO, .hasPokey = true, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine toobinMachine = {
	.name = "toobin", .pace = { .second = (int64_t) HERTZ * ATARI_JSA_CRYSTAL, .dot = ATARI_JSA_CRYSTAL, .main = ATARI_JSA_CRYSTAL * 2, .sound = HERTZ * 2 },
	.mame = { .second = HERTZ * 447443ll, .dot = 447443, .main = 447443 * 2, .sound = HERTZ / 4 },
	.dots = HERTZ, .width = WIDTH, .height = HEIGHT, .lineDots = LINE_DOTS, .lines = LINES,
	.isTen = true, .mains = 1, .levelsAdd = true, .dog = 8, .kept = 0x200, .sound = &soundWiring, .soundLevel = 2, .colorsAtOnce = true,
	.palette = PALETTE, .color = color, .draw = draw, .load = load, .read = read, .write = write, .unload = unload, .power = power,
	.next = next, .happen = happen, .mix = mix,
};
