/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/eprom.cpp (BSD-3-Clause). */

// The board of 1989 with two 68000s, that share 64 KB of memory, and with levers that a converter reads; the same board with only one of them and
// another sound board, on which prototypes were made; and one more like that, whose map and objects have ROMs of their own.

#include "atarigen.h"
#include "../adc0808.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0xA0000, EXTRA = 0x80000, SHARED = 0x8000, SYNC = 0xCC00 / 2 };
enum { MAP = 0, OBJECTS = 0x1000, LETTERS = 0x2000, BANDS = 0x27C0, WORK = 0x2800, KINDS = 0x4000, VIDEO = 0x5000 };  // words of the video memory
enum { COLUMNS = 64, ROWS = 64, LETTER_ROWS = 31, PLACES = 0x780, SCROLLS = 0x1FF, PALETTE = 0x800, BLACK = 0x800 };
enum { ADC_CLOCK = 8, ADC_FIRST = 2, STICKS = 4 };  // the converter's clock, in the 68000s' cycles; and how many of them it takes to begin

static struct {
	struct Adc0808 adc;
	uint16_t x, y;                             // the scrolls, taken from the letters' map as the picture begins
	uint8_t dark, isOff, spare[2];             // how much darker all of the picture is; and whether it is off
} board;
static struct {
	bool isGuts, hasTwo, hasAdc;
	uint16_t rom[PROGRAM / 2], extra[EXTRA / 2];
	struct ArcTiles tiles, sprites, letters;
	struct AtariMo objects;
	const uint32_t *in[2], *stick[STICKS];
} hw;

// --- Memory (of either processor) ---

static int64_t adcClocks(unsigned clocks) {
	return (int64_t) clocks * ADC_CLOCK * atariPace()->main;
}

static uint16_t read(uint32_t at, uint16_t mask) {
	if (at >= 0x0E0000 && at < 0x0E0400) {
		return atariKeptRead(at);
	}
	switch (at >> 4) {
	case 0x26000: return (uint16_t) *hw.in[0];
	case 0x26001: {
		bool const converts = board.adc.busy && atariNow() >= board.adc.done - adcClocks(ADC0808_CLOCKS - ADC_FIRST);
		unsigned const taken = (atariBlank() ? 1 : 0) | (atari.sound.answerWaits ? 4 : 0) | (atari.sound.commandWaits ? 8 : 0);
		return (uint16_t) (((*hw.in[1] | 0x0D | (hw.hasAdc ? 0x10 : 0)) & ~taken) & ~(hw.hasAdc && converts ? 0x10u : 0u));
	}
	case 0x26002: {
		if (!(mask & 0xFF)) {
			return 0;
		}
		uint8_t const data = hw.hasAdc ? adc0808Read(&board.adc) : 0xFF;
		if (hw.hasAdc) {
			adc0808Start(&board.adc, at >> 1 & 3, atariNow(), adcClocks(ADC0808_CLOCKS));
			atariStop();
		}
		return data;
	}
	case 0x26003: return at == 0x260030 ? atariSoundAnswer(mask) : 0;
	default: return 0;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x1F0000 && at < 0x200000) {
		atariKeptUnlock();
	} else if (at >= 0x0E0000 && at < 0x0E0400) {
		atariKeptWrite(at, data, mask);
	} else if (at >= 0x16C000 && at < 0x16D000) {
		uint16_t* const to = &atari.ram[at >> 1 & (SHARED - 1)];
		uint16_t const before = *to;
		atariPut(to, data, mask);
		if (to == &atari.ram[SYNC] && (before ^ *to) & 0xFF00) {
			atariStop();                       // (the two wait for one another by this word)
		}
	}
	switch (at) {
	case 0x2E0000: atariKick(); break;
	case 0x360000:
		atariAsk(0, 4, false);
		if (hw.hasTwo) {
			atariAsk(1, 4, false);
			atariStop();
		}
		break;
	case 0x360010:
		if (mask & 0xFF && !hw.isGuts) {
			if (hw.hasTwo) {
				atariHold(1, !(data & 1));
			}
			if (board.dark != (data >> 1 & 15)) {
				board.dark = data >> 1 & 15;
				atariColorsOld();
			}
			board.isOff = data >> 5 & 1;
		}
		break;
	case 0x360020: atariSoundReset(); break;
	case 0x360030: atariSoundCommand(data, mask); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[1] & 2);
}

static int64_t next(void) {
	return board.adc.busy ? board.adc.done : ATARI_NEVER;
}
static void happen(int64_t now) {
	(void) now;
	adc0808Done(&board.adc, board.adc.input < STICKS ? (uint8_t) *hw.stick[board.adc.input] : 0);
}

// --- Picture ---

static void blank(void) {
	atariAsk(0, 4, true);
	if (hw.hasTwo) {
		atariAsk(1, 4, true);
	}
}
static void line(int now) {
	if (!now) {
		board.x = atari.video[LETTERS + PLACES] >> 7 & SCROLLS, board.y = atari.video[LETTERS + PLACES + 1] >> 7 & SCROLLS;
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + column * ROWS + row], kind = atari.video[KINDS + column * ROWS + row];
	return (struct ArcCell) { data & 0x7FFF, &atariPens[0x200 + (kind >> 8 & 0x0F) * 16], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { data & 0x3FF, atariLetters[data >> 15][(data >> 10 & 0x0F) | (data >> 9 & 0x20)], false, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .reversed = true, .band = 8, .colors = 0x100,
	.link = { 0x3FF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0, 0, 8 }, .priority = { 0, 0, 0x70 },
};
static const struct AtariMoWiring gutsObjects = {
	.linked = true, .band = 8, .colors = 0x100,
	.link = { 0x3FF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 0x0F }, .flipX = { 0, 0x8000 }, .priority = { 0, 0, 0x70 },
};

// What a PAL makes of an object's dot and the map's (after its equations, as MAME's source has them). An object's color 1 is a shadow
static uint16_t mixed(uint16_t object, uint16_t map) {
	unsigned const priority = object >> ATARI_PRIORITY & 7, against = map >> 4 & 3;
	bool const upper = map & 8, isShadow = (object & 0x0F) == 1;
	bool const plain = !upper && ((against == 3 && !(priority & 1)) || (against & 2 && !(priority & 2)) || (against & 1 && !priority));
	bool const behind = !(priority == 3 || upper || (!(against & 1) && priority & 2) || (!(against & 2) && priority) || (!against && !priority));
	if (!behind && !isShadow) {
		return (uint16_t) (object & ATARI_COLOR & ~(plain ? 0x70 : 0));
	}
	return (uint16_t) (map | (isShadow && object & 0xF0 && !plain ? 0x100 : 0) | (isShadow ? 0x80 : 0));
}
static uint16_t gutsMixed(uint16_t object, uint16_t map) {
	return !(map & 8) || (object >> ATARI_PRIORITY & 7) >= (map >> 5 & 3) ? object & ATARI_COLOR : map;
}

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	if (board.isOff) {
		for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
			c->dots[i] = BLACK;
		}
		return;
	}
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = board.x, .y = board.y };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x, board.y, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i];
		if (object != ATARI_NO_OBJECT && !(object >> ATARI_PRIORITY & 4)) {
			c->dots[i] = hw.isGuts ? gutsMixed(object, c->dots[i]) : mixed(object, c->dots[i]);
		}
	}
	arcMap(c, &hw.letters, COLUMNS, LETTER_ROWS, 0, 0, false, false, letter);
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
	unsigned const c = atari.palette[at], level = board.dark < 4 ? ((c >> 12) + 1) * (4u - board.dark) : 0;
	colors[at] = (c >> 8 & 15) * level / 4 << 16 | (c >> 4 & 15) * level / 4 << 8 | (c & 15) * level / 4;
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.letters);
}

static void loaded(void) {
	board.x &= SCROLLS, board.y &= SCROLLS, board.dark &= 15, board.isOff &= 1, board.adc.busy &= 1;
}

static bool loadOne(bool hasTwo, bool hasAdc, bool isGuts) {
	memset(&hw, 0, sizeof(hw));
	hw.hasTwo = hasTwo, hw.hasAdc = hasAdc, hw.isGuts = isGuts;
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || (hasTwo && !atariWords(hw.extra, "extra", EXTRA)) || !atariLettersLoad(&hw.letters, "chars", 0) ||
		!atariPlanesLoad(&hw.tiles, isGuts ? "tiles" : "spr_tiles", false) || (isGuts && !atariPlanesLoad(&hw.sprites, "sprites", false))) {
		return false;
	}
	atariMoLoad(&hw.objects, isGuts ? &gutsObjects : &objectsWiring, isGuts ? &hw.sprites : &hw.tiles);
	hw.in[0] = arcPort("260000"), hw.in[1] = arcPort("260010");
	static const char* const sticks[STICKS] = { "ADC0", "ADC1", "ADC2", "ADC3" };
	for (unsigned i = 0; i < STICKS; i++) {
		hw.stick[i] = arcPort(sticks[i]);
	}
	uint32_t const first = isGuts ? 0xFF8000 : 0x3F0000, kinds = isGuts ? 0xFF0000 : 0x3F8000;
	arc68kMap(&atariBus[0], 0, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0x3E0000, 0x3E0FFF, atari.palette, atari.palette);
	arc68kMap(&atariBus[0], first, first + 0x7FFF, atari.video, atari.video);
	arc68kMap(&atariBus[0], kinds, kinds + 0x1FFF, atari.video + KINDS, atari.video + KINDS);
	arc68kMap(&atariBus[1], 0, EXTRA - 1, hw.extra, NULL);
	for (unsigned n = 0; n < ATARI_MAINS; n++) {
		arc68kMap(&atariBus[n], 0x160000, 0x16FFFF, atari.ram, atari.ram);
		arc68kMap(&atariBus[n], 0x16C000, 0x16CFFF, atari.ram + 0x6000, NULL);
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) atari.ram, SHARED * 2, 0x160000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, first };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (LETTERS - OBJECTS) * 2, first + OBJECTS * 2 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (WORK - LETTERS) * 2, first + LETTERS * 2 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (KINDS - WORK) * 2, first + WORK * 2 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) (atari.video + KINDS), (VIDEO - KINDS) * 2, kinds };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x3E0000 };
	return true;
}
static bool load(void) {
	return loadOne(true, true, false);
}
static bool loadKlax(void) {
	return loadOne(false, false, false);
}
static bool loadGuts(void) {
	return loadOne(false, true, true);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static void reset(void) {
	atari.ram[SYNC] = 0;
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	(void) sums, (void) n;
	board.adc.done = board.adc.busy ? board.adc.done - frame : 0;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_I, .sides = ATARI_JSA_ONE, .hasSpeech = true, .gain = 0.4, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
static const struct AtariJsaWiring sampledWiring = {
	.kind = ATARI_JSA_II, .sides = ATARI_JSA_ONE, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
#define ALL \
	.pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .kept = 0x200, \
	.soundLevel = 6, .palette = PALETTE, .color = color, .draw = draw, .read = read, .write = write, .unload = unload, .power = power, .reset = reset, \
	.blank = blank, .every = ATARI_STRIP, .line = line, .next = next, .happen = happen, .mix = mix
const struct AtariMachine epromMachine = { .name = "eprom", .mains = 2, .turns = 6000, .load = load, .sound = &soundWiring, ALL };
const struct AtariMachine epromKlax = { .name = "klaxp", .mains = 1, .turns = 600, .load = loadKlax, .sound = &sampledWiring, ALL };
const struct AtariMachine epromGuts = { .name = "guts", .mains = 1, .turns = 600, .load = loadGuts, .sound = &sampledWiring, ALL };
