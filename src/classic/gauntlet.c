/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/gauntlet.cpp (BSD-3-Clause). */

// The board of 1985: a 68010 with a part of its program behind a SLAPSTIC, a map, objects and letters, and the sound's 6502 on the same board (atarijsa.h),
// which the main program holds until it needs it. vindctr2 of 1988 runs on it too.

#include "atarigen.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x80000, GUARDED = 0x38000, BANK = 0x2000, WORK = 0x1000, PALETTE = 0x400 };
enum { MAP = 0, OBJECTS = 0x1000, OTHER = 0x2000, LETTERS = 0x2800, SCROLL = 0x2FB7, BANDS = 0x2FC0, VIDEO = 0x3000 };  // words of the memory at 900000
enum { COLUMNS = 64, ROWS = 64, LETTER_ROWS = 31, TURNED = 0x800, SHADOW = 0x80 };
enum { ROM_MIRROR = 0x280000, SCRAMBLED = 0x88000, SCRAMBLED_SIZE = 0x8000 };

static struct {
	uint16_t x;                                // the map's scroll; the other one is among the letters
	uint8_t soundRuns, spare;
} board;
static struct {
	bool isSecond;                             // vindctr2
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, letters;
	struct AtariMo objects;
	struct AtariGuard guard;
	const uint32_t* in[5];
} hw;

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	unsigned const block = at >> 20 & 0x0D;
	if (block == 8 && at & 0x2000) {
		if (!(at & 0x1000)) {
			return atariKeptRead(at & 0x3FF);
		} else if (at & 0x100) {
			return 0xFFFF;
		}
		unsigned const which = at >> 1 & 7;
		if (which < 4) {
			return (uint16_t) *hw.in[which];
		} else if (which == 4) {
			return (uint16_t) ((*hw.in[4] & 0xFF8F) | (atari.sound.answerWaits ? 0x10 : 0) | (atari.sound.commandWaits ? 0x20 : 0) | (atariBlank() ? 0 : 0x40));
		}
		return which == 7 ? atariSoundAnswer(mask) : 0xFFFF;
	} else if (block == 9 && (at >> 16 & 3) == 1) {
		return atari.palette[at >> 1 & (PALETTE - 1)];
	}
	return 0xFFFF;
}

static void scrolls(uint16_t* to, uint16_t data, uint16_t mask) {
	uint16_t now = *to;
	atariPut(&now, data, mask);
	if (now != *to) {
		atariDrawTo(atariLine() + 1);
		*to = now;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned const block = at >> 20 & 0x0D;
	if (block == 8 && (at & 0x3000) == 0x2000) {
		atariKeptWrite(at & 0x3FF, data, mask);
	} else if (block == 8 && (at & 0x3100) == 0x3100) {
		switch (at >> 4 & 7) {
		case 0: atariKick(); break;
		case 2:
			if ((at >> 1 & 7) == 7 && mask & 0xFF && board.soundRuns != (data & 1)) {
				board.soundRuns = data & 1;
				atariSoundHold(!board.soundRuns, false);
			}
			break;
		case 4: atariAsk(0, 4, false); break;
		case 5: atariKeptUnlock(); break;
		case 7: atariSoundCommand(data, mask); break;
		default: break;
		}
	} else if (block == 9) {
		unsigned const part = at >> 16 & 3, word = at >> 1 & 0x3FFF;
		if (part == 0 && word == SCROLL) {
			scrolls(&atari.video[SCROLL], data, mask);
		} else if (part == 0 && word < VIDEO) {
			atariPut(&atari.video[word], data, mask);
		} else if (part == 1) {
			atariPut(&atari.palette[word & (PALETTE - 1)], data, mask);
		} else if (part == 3) {
			scrolls(&board.x, data, mask);
		}
	}
}

static bool tested(void) {
	return !(*hw.in[4] & 8);
}
static void blank(void) {
	atariAsk(0, 4, true);
}
static void line(int now) {
	if (now & 32) {
		atariJsaAsk();
	}
}

// --- Picture ---

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + column * ROWS + row];
	unsigned const bank = atari.video[SCROLL] & 3u, colors = hw.isSecond ? 0x200 : 0x280;
	return (struct ArcCell) { (bank * 0x1000 + (data & 0xFFF)) ^ TURNED, &atariPens[colors + (data >> 12 & 7) * 16], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x3FF, atariLetters[data >> 15][(data >> 10 & 0x0F) | (data >> 9 & 0x20)], false, false };
}

static void look(uint32_t* of, unsigned* color, const struct ArcTiles** tiles) {
	(void) color, (void) tiles;
	*of ^= TURNED;
}
static const struct AtariMoWiring objectsWiring = {
	.linked = true, .split = true, .band = 8, .first = 1, .colors = 0x100, .link = { 0, 0, 0, 0x3FF }, .tile = { 0x7FFF }, .color = { 0, 0x0F },
	.x = { 0, 0xFF80 }, .y = { 0, 0, 0xFF80 }, .width = { 0, 0, 0x38 }, .height = { 0, 0, 7 }, .flipX = { 0, 0, 0x40 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	int const y = atari.video[SCROLL] >> 7;
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = board.x & 0x1FF, .y = y };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x & 0x1FF, y, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i];
		if (object != ATARI_NO_OBJECT) {
			if ((object & 0x0F) != 1) {
				c->dots[i] = object & ATARI_COLOR;
			} else if (!hw.isSecond || object & 0xF0) {
				c->dots[i] ^= SHADOW;
			}
		}
	}
	arcMap(c, &hw.letters, COLUMNS, LETTER_ROWS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColorBright(atari.palette[at]);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters);
}

static bool tilesLoad(void) {                  // vindctr2 has one of its ROMs' address lines otherwise
	struct ArcMemory* const m = arcMemory("spr_tiles");
	if (hw.isSecond && m && m->size >= SCRAMBLED + SCRAMBLED_SIZE) {
		static uint8_t was[SCRAMBLED_SIZE];
		memcpy(was, m->data + SCRAMBLED, sizeof(was));
		for (unsigned i = 0; i < SCRAMBLED_SIZE; i++) {
			m->data[SCRAMBLED + i] = was[(i & 0x4000) | (i << 11 & 0x3800) | (i >> 3 & 0x07FF)];
		}
	}
	return atariPlanesLoad(&hw.tiles, "spr_tiles", true) && atariLettersLoad(&hw.letters, "chars", 0);
}

static bool load(void) {
	static const struct { const char* machine; uint8_t chip; } guards[] = { { "gauntlet", 104 }, { "gaunt2p", 107 }, { "gauntlet2", 106 }, { "vindctr2", 118 } };
	memset(&hw, 0, sizeof(hw));
	hw.isSecond = !strcmp(arcGame.set->machine, "vindctr2");
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !tilesLoad()) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.tiles);
	hw.objects.look = look;
	static const char* const names[] = { "803000", "803002", "803004", "803006", "803008" };
	for (unsigned i = 0; i < 5; i++) {
		hw.in[i] = arcPort(names[i]);
	}
	struct Arc68kBus* const b = &atariBus[0];
	for (unsigned page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t const at = page << ARC_68K_PAGE, bare = at & ~(uint32_t) ROM_MIRROR, end = at + (1 << ARC_68K_PAGE) - 1;
		unsigned const block = page >> 8 & 0x0D, part = page >> 4 & 3, small = page & 7;
		if (bare < PROGRAM && (bare < GUARDED || bare >= GUARDED + 4 * BANK)) {
			arc68kMap(b, at, end, (uint8_t*) hw.rom + bare, NULL);
		} else if (block == 8 && !(page & 2)) {
			arc68kMap(b, at, end, (uint8_t*) atari.ram + ((page & 1) << ARC_68K_PAGE), (uint8_t*) atari.ram + ((page & 1) << ARC_68K_PAGE));
		} else if (block == 9 && !part && small < 6) {
			uint8_t* const memory = (uint8_t*) atari.video + (small << ARC_68K_PAGE);
			arc68kMap(b, at, end, memory, small < 5 ? memory : NULL);
		}
	}
	for (unsigned i = 0; i < 4; i++) {
		if (!strcmp(guards[i].machine, arcGame.set->machine)) {
			hw.guard = (struct AtariGuard) { { .chip = guards[i].chip, .start = GUARDED, .end = GUARDED + 4 * BANK - 1, .mirror = ROM_MIRROR, .isWide = true },
				hw.rom + GUARDED / 2, BANK };
		}
	}
	atariGuard(&hw.guard);
	arcStatePart(&board, sizeof(board), NULL);
	arcWork = (struct ArcWork) { (uint8_t*) atari.ram, WORK * 2, 0x800000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (OTHER - OBJECTS) * 2, 0x902000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + OTHER), (VIDEO - OTHER) * 2, 0x904000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x910000 };
	return true;
}

static void reset(void) {
	board.soundRuns = 0;
}
static void power(void) {
	memset(&board, 0, sizeof(board));
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_GAUNTLET, .sides = ATARI_JSA_CROSSED, .hasPokey = true, .hasSpeech = true, .gain = 0.8, .tested = tested, .answers = atariSoundAnswers,
	.asks = atariSoundAsks,
};
#define MACHINE(NAME) { \
	.name = NAME, .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, \
	.isTen = true, .mains = 1, .dog = 8, .kept = 0x200, .open = 0xFFFF, .sound = &soundWiring, .soundLevel = 6, .palette = PALETTE, \
	.color = color, .draw = draw, .load = load, .read = read, .write = write, .unload = unload, .power = power, .reset = reset, .blank = blank, .every = 32, \
	.line = line, \
}
const struct AtariMachine gauntletMachine = MACHINE("gauntlet"), gauntletTwo = MACHINE("gaunt2p"), gauntletSecond = MACHINE("gauntlet2");
const struct AtariMachine vindctr2Machine = MACHINE("vindctr2");
