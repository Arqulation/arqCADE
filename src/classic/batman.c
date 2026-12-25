/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/thunderj.cpp and batman.cpp (BSD-3-Clause). */

// The two boards of 1990 and 1991 with a VAD (atarivad.h), two maps and a map of letters: one with two 68000s that share 64 KB of memory, the other
// with one of twice the speed.

#include "atarivad.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0xC0000, EXTRA = 0x80000 };
// Words of the video memory, which both have in the same order
enum { SECOND = 0, FIRST = 0x1000, KINDS = 0x2000, OBJECTS = 0x3000, LETTERS = 0x4000, ENDS = 0x4780, BANDS = 0x47C0, WORK = 0x4800, VIDEO = 0x8000 };
enum { COLUMNS = 64, ROWS = 64, LETTER_ROWS = 30, SHARED = 0x8000, PALETTE = 0x800 };
enum { MAPS = 0x200, FROM_SECOND = 0x4000 };   // the maps' first color; and a mark for the second one's dots, with the priority of either in these bits:
enum { AGAINST = 12 };

static struct {
	struct AtariVad vad;
	uint16_t latch;
	uint8_t letters, spare[5];                 // the bank of the upper half of the letters
} board;
static struct {
	bool hasTwo;
	uint16_t rom[PROGRAM / 2], extra[EXTRA / 2];
	struct ArcTiles tiles, sprites, small;
	struct AtariMo objects;
	const uint32_t* in[3];
} hw;
static uint16_t pens[2][4][16][16];            // the colors of both maps' tiles by their priority

static const struct AtariVadWiring near = { .ends = atari.video + ENDS, .letters = atari.video + LETTERS, .first = 0, .second = 4 };
static const struct AtariVadWiring far = { .ends = atari.video + ENDS, .letters = atari.video + LETTERS, .first = 2, .second = 6 };
static const struct AtariVadWiring* wiring(void) {
	return hw.hasTwo ? &near : &far;
}

// --- Memory ---

static uint16_t waits(uint16_t port, unsigned blank, unsigned answer, unsigned command) {  // bits that are low while something is so
	unsigned const low = (atariBlank() ? blank : 0) | (atari.sound.answerWaits ? answer : 0) | (atari.sound.commandWaits ? command : 0);
	return (uint16_t) ((port | blank | answer | command) & ~low);
}

static void lettersSet(unsigned bank) {
	if (board.letters != bank) {
		atariDrawTo(atariLine() + 1);
		board.letters = (uint8_t) bank;
	}
}

// The video memory's first quarter and the controller, at an address of theirs
static void videoWrite(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned const word = at >> 1 & 0x7FFF;
	if (at & 0x10000) {
		bool const isFirst = word >= FIRST;
		atariVadCell(&board.vad, &atari.video[word], &atari.video[KINDS + word % FIRST], !isFirst, data, mask);
	} else if ((at & 0xFFC0) == 0xFFC0) {
		atariVadWrite(&board.vad, at, data, mask);
	}
}

static uint16_t readTwo(uint32_t at, uint16_t mask) {
	if (at >= 0x0E0000 && at < 0x0E1000) {
		return atariKeptRead(at);
	} else if (at >= 0x3EFFC0 && at < 0x3F0000) {
		return atariVadRead(&board.vad, at);
	}
	switch (at) {
	case 0x260010: return (uint16_t) *hw.in[1];
	case 0x260012: return waits((uint16_t) (*hw.in[2] ^ 0x10), 1, 4, 8);
	case 0x260030: return atariSoundAnswer(mask);
	default: return at >> 4 == 0x26000 ? (uint16_t) *hw.in[0] : 0;
	}
}
static void writeTwo(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x3E0000) {
		videoWrite(at, data, mask);
	} else if (at >= 0x1F0000 && at < 0x200000) {
		atariKeptUnlock();
	} else if (at >= 0x0E0000 && at < 0x0E1000) {
		atariKeptWrite(at, data, mask);
	}
	switch (at) {
	case 0x2E0000: atariKick(); break;
	case 0x360010:
		if (mask & 0xFF) {
			atariHold(1, !(data & 1));
			lettersSet(data >> 2 & 7);
		}
		break;
	case 0x360020: atariSoundReset(); break;
	case 0x360030: atariSoundCommand(data, mask); break;
	default: break;
	}
}

static uint16_t readOne(uint32_t at, uint16_t mask) {  // (its uppermost two address lines go nowhere, and most of its parts are at many places)
	if ((at & 0x3E0000) == 0x120000) {
		return atariKeptRead(at);
	} else if ((at & 0x2EFFC0) == 0x2EFFC0) {
		return atariVadRead(&board.vad, at);
	}
	switch (at & 0x2E0070) {
	case 0x260000: return (uint16_t) *hw.in[at >> 1 & 1];
	case 0x260010: return waits((uint16_t) *hw.in[2], 0x80, 0x10, 0x20);
	case 0x260030: return (uint16_t) (0xFF00 | atariSoundAnswer(mask));
	default: return 0xFFFF;
	}
}
static void writeOne(uint32_t at, uint16_t data, uint16_t mask) {
	if ((at & 0x3E0000) == 0x120000) {
		atariKeptWrite(at, data, mask);
		return;
	} else if ((at & 0x2E0000) == 0x2E0000) {
		videoWrite(at, data, mask);
		return;
	} else if ((at & 0x2E0000) == 0x2A0000) {
		atariKick();
		return;
	}
	switch (at & 0x2E0070) {
	case 0x260040: atariSoundCommand(data, mask); break;
	case 0x260050: {
		uint16_t const before = board.latch;
		atariPut(&board.latch, data, mask);
		if ((before ^ board.latch) & 0x10 || !(board.latch & 0x10)) {
			atariSoundHold(!(board.latch & 0x10), false);
		}
		lettersSet(board.latch >> 12 & 7);
		break;
	}
	case 0x260060: atariKeptUnlock(); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[2] & (hw.hasTwo ? 2 : 0x40));
}

static int64_t next(void) {
	return board.vad.asking;
}
static void happen(int64_t now) {
	(void) now;
	atariVadAsked(&board.vad);
	atariAsk(0, 4, true);
	if (hw.hasTwo) {
		atariAsk(1, 4, true);
	}
}
static void line(int now) {
	atariVadLine(&board.vad, wiring(), now);
}

// --- Picture ---

static struct ArcCell cellOf(unsigned at, unsigned kind, unsigned which) {
	uint16_t const data = atari.video[at];
	return (struct ArcCell) { data & 0x7FFF, pens[which][kind >> 4 & 3][kind & 0x0F], data >> 15, false };
}
static struct ArcCell tile(unsigned column, unsigned row) {
	unsigned const at = column * ROWS + row;
	return cellOf(FIRST + at, atari.video[KINDS + at], 0);
}
static struct ArcCell tileSecond(unsigned column, unsigned row) {
	unsigned const at = column * ROWS + row;
	return cellOf(SECOND + at, atari.video[KINDS + at] >> 8, 1);
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column], half = hw.hasTwo ? 0x200 : 0x400;
	unsigned const color = hw.hasTwo ? (data >> 10 & 0x0F) | (data >> 9 & 0x20) : data >> 11 & 0x0F;
	return (struct ArcCell) { (data & half ? board.letters * half : 0u) + (data & (half - 1u)), atariLetters[data >> 15][color], false, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .reversed = true, .band = 8, .colors = 0x100,
	.link = { 0x3FF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0x8000 }, .priority = { 0, 0, 0x70 },
};

// Whether an object's dot stands behind the map's. (An object's color 1 is a shadow in the first program, but nobody has worked out how it looks)
static bool behindTwo(uint16_t object, uint16_t map) {
	unsigned const priority = object >> ATARI_PRIORITY & 7, against = map >> AGAINST & 3;
	return (object & 0xFF) == 1 ||
	       (map & 8 && ((against == 3 && !(priority & 1)) || (against & 1 && !priority) || (against & 2 && !(priority & 2))));
}
static bool behindOne(uint16_t object, uint16_t map) {
	unsigned const against = map >> AGAINST & 3;
	return against == 3 || (map & FROM_SECOND && !(map & 8) && (object >> ATARI_PRIORITY & 7) < against);
}

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	const struct AtariVad* const v = &board.vad;
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = v->objectsX, .y = v->objectsY,
		.moved = hw.hasTwo ? 0 : -1 };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, atariVadLeft(v, wiring(), 0), v->y[0], false, false, tile);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, atariVadLeft(v, wiring(), 1), v->y[1], false, false, tileSecond);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i], map = c->dots[i];
		bool const isSeen = object != ATARI_NO_OBJECT && !(object >> ATARI_PRIORITY & 4) && !(hw.hasTwo ? behindTwo : behindOne)(object, map);
		c->dots[i] = isSeen ? object & ATARI_COLOR : map & ATARI_COLOR;
	}
	arcMap(c, &hw.small, COLUMNS, LETTER_ROWS, 0, 0, false, false, letter);
	for (int y = c->top; y < c->bottom; y++) {
		const uint16_t* const from = o->dots + y * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			if (from[x] != ATARI_NO_OBJECT && from[x] >> ATARI_PRIORITY & 4 && from[x] & 2) {
				atariMoStain(c->dots + y * WIDTH, from, x, WIDTH);
			}
		}
	}
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.small);
}

static void loaded(void) {
	atariVadLoaded(&board.vad);
	board.letters &= 7;
}

static bool loadEither(bool hasTwo) {
	memset(&hw, 0, sizeof(hw));
	hw.hasTwo = hasTwo;
	uint32_t const size = hasTwo ? 0xA0000 : PROGRAM;
	if (!atariWords(hw.rom, "maincpu", size) || (hasTwo && !atariWords(hw.extra, "extra", EXTRA)) || !atariPlanesLoad(&hw.tiles, "tiles", hasTwo) ||
		!atariPlanesLoad(&hw.sprites, "sprites", hasTwo) || !atariLettersLoad(&hw.small, "chars", 0)) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	for (unsigned i = 0; i < 2 * 4 * 16 * 16; i++) {
		unsigned const dot = i % 16, map = i / 1024, against = i / 256 % 4;
		pens[map][against][i / 16 % 16][dot] = map && !dot ? ARC_CLEAR :
			(uint16_t) ((MAPS + (map ? 0 : 0x100) + i % 256) | against << AGAINST | (map ? FROM_SECOND : 0));
	}
	static const char* const names[2][3] = { { "260000", "260002", "260010" }, { "260000", "260010", "260012" } };
	for (unsigned i = 0; i < 3; i++) {
		hw.in[i] = arcPort(names[hasTwo][i]);
	}
	for (uint32_t mirror = 0; mirror < (hasTwo ? 0x400000u : 0x1000000u); mirror += 0x400000) {
		for (uint32_t half = hasTwo ? 0x100000 : 0; half < 0x200000; half += 0x100000) {
			uint32_t const to = mirror + 0x2E0000 + half;
			arc68kMap(&atariBus[0], to, to + 0x0FFF, atari.palette, atari.palette);
			arc68kMap(&atariBus[0], to + 0x10000, to + 0x1FFFF, atari.video, NULL);
			arc68kMap(&atariBus[0], to + 0x14000, to + 0x1FFFF, atari.video + KINDS, atari.video + KINDS);
		}
		arc68kMap(&atariBus[0], mirror, mirror + size - 1, hw.rom, NULL);
		if (!hasTwo) {
			arc68kMap(&atariBus[0], mirror + 0x100000, mirror + 0x10FFFF, atari.ram, atari.ram);
			arc68kMap(&atariBus[0], mirror + 0x110000, mirror + 0x11FFFF, atari.ram, atari.ram);
		}
	}
	if (hasTwo) {
		arc68kMap(&atariBus[1], 0x00000, 0x3FFFF, hw.extra, NULL);
		arc68kMap(&atariBus[1], 0x60000, 0x7FFFF, hw.extra + 0x60000 / 2, NULL);
		for (unsigned n = 0; n < ATARI_MAINS; n++) {
			arc68kMap(&atariBus[n], 0x160000, 0x16FFFF, atari.ram, atari.ram);
		}
	}
	arcStatePart(&board, sizeof(board), loaded);
	uint32_t const video = hasTwo ? 0x3F0000 : 0x2F0000;
	arcWork = (struct ArcWork) { (uint8_t*) atari.ram, SHARED * 2, hasTwo ? 0x160000 : 0x100000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.video, OBJECTS * 2, video };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (LETTERS - OBJECTS) * 2, video + OBJECTS * 2 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (WORK - LETTERS) * 2, video + LETTERS * 2 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, video + WORK * 2 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, video - 0x10000 };
	return true;
}
static bool loadTwo(void) {
	return loadEither(true);
}
static bool loadOne(void) {
	return loadEither(false);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	atariVadPower(&board.vad);
}
static void reset(void) {
	atariVadPower(&board.vad);
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	(void) sums, (void) n;
	atariVadFrame(&board.vad, frame);
}

static const struct AtariJsaWiring samplesWiring = {
	.kind = ATARI_JSA_II, .sides = ATARI_JSA_ONE, .gain = 0.8, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
static const struct AtariJsaWiring laterWiring = {
	.kind = ATARI_JSA_III, .sides = ATARI_JSA_ONE, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
#define ALL \
	.dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .kept = 0x800, .soundLevel = 6, .palette = PALETTE, \
	.color = color, .draw = draw, .unload = unload, .power = power, .reset = reset, .every = 1, .line = line, .next = next, .happen = happen, .mix = mix
const struct AtariMachine thunderjMachine = { .name = "thunderj", .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .mains = 2, .turns = 100000,
	.perfect = 1789772, .sound = &samplesWiring, .load = loadTwo, .read = readTwo, .write = writeTwo, ALL };
const struct AtariMachine batmanMachine = { .name = "batman", .pace = { .second = 14318181ll * 4, .dot = 8, .main = 4, .sound = 32 },
	.mame = { .second = 14318181ll * 7159090, .dot = 14318181, .main = 7159090, .sound = 57272740 }, .mains = 1, .open = 0xFFFF,
	.sound = &laterWiring, .load = loadOne, .read = readOne, .write = writeOne, ALL };
