/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/skullxbo.cpp (BSD-3-Clause). */

// The board of 1989 whose picture has twice as many dots in a line as its map and letters need: only the objects use them. As on vindictr's board, the
// columns of the letters' map that aren't seen give orders, here for the scroll and for an interrupt.

#include "atarigen.h"

#include <string.h>

enum { WIDTH = 672, HEIGHT = 240, LINE_DOTS = 912, PROGRAM = 0x80000, PALETTE = 0x800, PLANES = 5 };
enum { MAP = 0, KINDS = 0x1000, LETTERS = 0x2000, BANDS = 0x27C0, OBJECTS = 0x2800, WORK = 0x3000, VIDEO = 0x4000 };  // words of the memory at FF8000
enum { COLUMNS = 64, ROWS = 64, ORDERS = 42, LETTERS_ALL = 0x7C0, SCROLLS = 0x1FF, OBJECT_BANK = 0x400 };
enum { MAP_COLORS = 0x200, LETTER_COLORS = 0x300, SHADOW = 0x400, NO_KIND = 0x100 };

static struct {
	int64_t asksAt;                            // when the interrupt comes that an order wants
	uint16_t x, y, yLast;                      // the scrolls, and what was written last for the second
	uint16_t kind;                             // what goes into the second half of the map's memory with each write to the first; NO_KIND: nothing
	uint8_t bank, spare[7];                    // of the objects
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites, letters;
	struct AtariMo objects;
	const uint32_t* in[2];
} hw;

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	if (at >= 0xFF6000 && at < 0xFF7000) {
		return atariKeptRead(at);
	}
	switch (at) {
	case 0xFF5000: return atariSoundAnswer(mask);
	case 0xFF5800: return (uint16_t) *hw.in[0];
	case 0xFF5802:
		return (uint16_t) ((*hw.in[1] & 0xFF8F) | (atariLineBlank() ? 0x10 : 0) | (atariBlank() ? 0x20 : 0) | (atari.sound.commandWaits ? 0 : 0x40));
	default: return 0;
	}
}

static void yWrite(uint16_t data, uint16_t mask) {
	int const line = atariLine();
	uint16_t now = board.yLast;
	atariPut(&now, data, mask);
	if (now != board.yLast) {
		atariDrawTo(line + 1);
	}
	board.y = (uint16_t) ((now >> 7) - (line < HEIGHT ? line : 0)) & SCROLLS;
	board.yLast = now;
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0xFF8000 && at < 0xFFA000) {
		unsigned const word = at >> 1 & 0xFFF;
		atariPut(&atari.video[MAP + word], data, mask);
		if (board.kind != NO_KIND) {
			atariPut(&atari.video[KINDS + word], board.kind, 0xFF);
		}
		return;
	} else if (at >= 0xFF6000 && at < 0xFF7000) {
		atariKeptWrite(at, data, mask);
		return;
	} else if (at >= 0xFF4000 && at < 0xFF4800) {
		yWrite(data, mask);
		return;
	} else if (at < 0xFF0000 || at >= 0xFF2000) {
		return;
	}
	switch (at >> 10 & 7) {
	case 0: case 1:
		atariDrawTo(atariLine() + 1);
		board.bank = at >> 10 & 1;
		break;
	case 2: atariHaltToBlank(); break;
	case 3: atariKeptUnlock(); break;
	case 4: atariAsk(0, 2, false); break;
	case 5: atariSoundCommand(data, mask); break;
	case 6: atariSoundReset(); break;
	default:
		switch (at >> 7 & 3) {
		case 0: board.kind = data & 0xFF; break;
		case 1: {
			uint16_t now = board.x;
			atariPut(&now, data, mask);
			if (now != board.x) {
				atariDrawTo(atariLine() + 1);
				board.x = now;
			}
			break;
		}
		case 2: atariAsk(0, 1, false); break;
		default: atariKick(); break;
		}
		break;
	}
}

static bool tested(void) {
	return !(*hw.in[1] & 0x80);
}
static void blank(void) {
	atariAsk(0, 2, true);
}

static int64_t next(void) {
	return board.asksAt;
}
static void happen(int64_t now) {
	(void) now;
	board.asksAt = ATARI_NEVER;
	atariAsk(0, 1, true);
}

// --- Picture ---

static void line(int now) {
	int const at = now / 8 * COLUMNS + ORDERS;
	if (at >= LETTERS_ALL) {
		return;
	}
	if (atari.video[LETTERS + at] & 0x8000) {
		board.asksAt = atariNext(now + 6, LINE_DOTS * 9 / 10);
	}
	if (!now) {
		board.y = board.yLast >> 7;
	}
	for (int i = 0; i < COLUMNS - ORDERS; i++) {
		uint16_t const order = atari.video[LETTERS + at + i];
		if ((order & 0x0F) == 0x0D) {
			atariDrawTo(now);
			board.y = (uint16_t) ((order >> 7) - now) & SCROLLS;
			board.yLast = order;
		}
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	unsigned const at = column * ROWS + row;
	uint16_t const data = atari.video[MAP + at];
	return (struct ArcCell) { data & 0x7FFF, &atariPens[MAP_COLORS + (atari.video[KINDS + at] & 0x0F) * 16], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { (data ^ 0x400) & 0x7FF, atariLetters[data >> 15][data >> 11 & 0x0F], false, false };
}

static void look(uint32_t* of, unsigned* color, const struct ArcTiles** tiles) {
	(void) of, (void) tiles;
	*color *= 2;                               // (32 colors each)
}
static const struct AtariMoWiring objectsWiring = {
	.linked = true, .band = 8, .link = { 0xFF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFFC0 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 0x0F }, .flipX = { 0, 0x8000 }, .priority = { 0, 0, 0x30 },
};

static bool isSeen(uint16_t object, uint16_t map) {  // (the map's colors and dots with their highest bits set stand before some objects)
	unsigned const priority = object >> ATARI_PRIORITY, colors = map >> 4 & 0x0F;
	return !(map & 8) || (!priority ? (map & 0xC8) != 0xC8 : priority == 1 ? !(colors & 8) : !(colors & 0x0C));
}
static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	unsigned const x = 2u * (board.x >> 7);
	struct AtariMoView const view = { .list = atari.video + OBJECTS + board.bank * OBJECT_BANK, .bands = atari.video + BANDS, .x = (int) x, .y = board.y };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, x, board.y, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i], map = c->dots[i];
		if (object != ATARI_NO_OBJECT && isSeen(object, map)) {
			c->dots[i] = (object & 0x1F) == 1 ? map | SHADOW : object & ATARI_COLOR;
		}
	}
	arcMap(c, &hw.letters, COLUMNS, LETTERS_ALL / COLUMNS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

static bool tilesLoad(void) {
	const struct ArcMemory *const maps = arcMemory("playfield"), *const objects = arcMemory("sprites"), *const letters = arcMemory("chars");
	if (!maps || !objects || !letters) {
		return false;
	}
	uint32_t const half = maps->size / 2, part = objects->size / PLANES;
	struct ArcLayout m = { .width = 16, .height = 8, .planes = 4, .count = half / 16, .step = 128, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout l = { .width = 16, .height = 8, .planes = 2, .count = letters->size / 16, .step = 128, .plane = { 0, 1 } };
	struct ArcLayout s = { .width = 16, .height = 8, .planes = PLANES, .count = part / 16, .step = 128 };
	for (unsigned i = 0; i < PLANES; i++) {
		s.plane[i] = (PLANES - 1 - i) * part * 8;
	}
	for (unsigned i = 0; i < 16; i++) {            // (a dot of the first two is two of the picture's)
		unsigned const dot = i / 2;
		m.x[i] = (dot & 2 ? 0 : half * 8) + (dot & 4) * 2 + (dot & 1) * 4, l.x[i] = dot * 2, s.x[i] = i;
	}
	for (unsigned i = 0; i < 8; i++) {
		m.y[i] = l.y[i] = s.y[i] = i * 16;
	}
	atariLettersSet(LETTER_COLORS);
	return arcTilesLoad(&hw.tiles, maps, &m) && arcTilesLoad(&hw.sprites, objects, &s) && arcTilesLoad(&hw.letters, letters, &l);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.letters);
}

static void loaded(void) {
	board.y &= SCROLLS, board.bank &= 1, board.kind = board.kind > NO_KIND ? NO_KIND : board.kind;
	board.asksAt = board.asksAt < 0 ? ATARI_NEVER : board.asksAt;
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !tilesLoad()) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	hw.objects.look = look;
	hw.in[0] = arcPort("FF5800"), hw.in[1] = arcPort("FF5802");
	arc68kMap(&atariBus[0], 0x000000, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0xFF2000, 0xFF2FFF, atari.palette, atari.palette);
	arc68kMap(&atariBus[0], 0xFF8000, 0xFFFFFF, atari.video, atari.video);
	arc68kMap(&atariBus[0], 0xFF8000, 0xFF9FFF, atari.video + MAP, NULL);
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0xFFE000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (LETTERS - MAP) * 2, 0xFF8000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (WORK - OBJECTS) * 2, 0xFFD000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (OBJECTS - LETTERS) * 2, 0xFFC000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0xFF2000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.kind = NO_KIND, board.asksAt = ATARI_NEVER;
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	(void) sums, (void) n;
	board.asksAt -= board.asksAt == ATARI_NEVER ? 0 : frame;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_II, .sides = ATARI_JSA_ONE, .gain = 0.8, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine skullxboMachine = {
	.name = "skullxbo", .pace = { .second = 14318181ll * 4, .dot = 4, .main = 8, .sound = 32 },
	.mame = { .second = 14318181ll * 7159090, .dot = 7159090, .main = 14318181, .sound = 57272734 }, .dots = 14318181,
	.width = WIDTH, .height = HEIGHT, .lineDots = LINE_DOTS, .lines = 262, .mains = 1, .kept = 0x800, .sound = &soundWiring, .soundLevel = 4,
	.palette = PALETTE, .color = color, .draw = draw, .load = load, .read = read, .write = write, .unload = unload, .power = power, .blank = blank,
	.every = 8, .line = line, .next = next, .happen = happen, .mix = mix,
};
