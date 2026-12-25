/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/xmen.cpp (BSD-3-Clause). */

// Konami's boards for xmen, of 1992: a 68000, the 052109 with codes of 16 bits for its tiles, and the 053246's sprites. xmen6p has a cabinet with
// two screens side by side: its chips draw their pictures in turns, out of memories of their own.

#include "xmen.h"
#include "k16.h"

#include <string.h>

enum { TILES_LEVEL = 3, LIST_LEVEL = 5 };          // interrupts
enum Own { CONTROL, FIELD, TUNE, OKI_BANK_AT, PAGE_0 };  // the first three are registers, too
enum { CONTROL_SAVE_DATA = 0x04, CONTROL_SAVE_CLOCK = 0x08, CONTROL_SAVE_SELECT = 0x10, CONTROL_LIST = 0x20, CONTROL_PAGES = 0x80, CONTROL_SPRITE_ROMS = 0x100,
	CONTROL_TILE_ROMS = 0x200, CONTROL_ASK = 0x400, CONTROL_SOUND = 0x800 };
enum { WORK = 0x4000, PAGES = 4, PAGE_WORDS = 0x6000, PAGE_SET = 0x3000 / 2, TILES_ASK = 0x1D00 };
enum { HALF_WIDTH = 288, RIGHT_FROM = 32 };        // what each of xmen6p's screens shows

static struct K053251Order order;                  // made for each picture

static struct {                                    // xmen6p's, a part of its state
	uint16_t page[PAGES][PAGE_WORDS];               // what the 052109 is given for the left screen and the right one, two of each
	uint16_t shown[2][HALF_WIDTH * K16_SEEN];       // the last picture of both
} pair;
static struct KonamiPicture halves[2];

// --- The registers ---

static void controlWrite(uint16_t data, uint16_t mask) {
	k16.registers[CONTROL] = k16Mixed(k16.registers[CONTROL], data, mask);
	if (mask & 0xFF) {
		k16SaveWrite((data & CONTROL_SAVE_DATA ? 1 : 0) | (data & CONTROL_SAVE_SELECT ? 2 : 0) | (data & CONTROL_SAVE_CLOCK ? 4 : 0));
		if (!(data & CONTROL_LIST)) {
			k16Hold(0, LIST_LEVEL, false);
		}
	}
	if (mask & 0xFF00) {
		k16.packed.romRead = (data & CONTROL_SPRITE_ROMS) != 0;
		k16TilesRead(data & CONTROL_TILE_ROMS);
		k16SoundAskOn(data & CONTROL_ASK, true);
		k16SoundTo();
		konamiSoundMute(!(data & CONTROL_SOUND));
	}
}

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	(void) at, (void) mask;
	return n == TUNE && !arcMameLike ? k16.registers[TUNE] : 0;  // (MAME hasn't got this word of RAM, so that xmenabl's tunes aren't repeated)
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	if (n == CONTROL) {
		controlWrite(data, mask);
	} else if (n == OKI_BANK_AT) {
		if (mask & 0xFF) {
			k16SoundTo();
			konamiSoundOkiBank((data & 0xFF) + 3);
		}
	} else if (n == TUNE) {
		k16.registers[TUNE] = k16Mixed(k16.registers[TUNE], data, mask);
	} else {
		if (at == TILES_ASK - PAGE_SET && (mask & 0xFF)) {  // (this one goes to the chip at once)
			k052109Write(&k16.tiles, &k16Hw.tiles, TILES_ASK, (uint8_t) data);
			mask &= 0xFF00;
		}
		pair.page[0][PAGE_SET + at] = k16Mixed(pair.page[0][PAGE_SET + at], data, mask);
	}
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_EEPROM ? (uint16_t) ((value & ~0xC0u) | k16Save() << 6) : value;
}

static uint16_t pairPort(unsigned n, uint16_t value) {
	return n == K16_EEPROM ? (uint16_t) ((value & ~0x80C0u) | k16Save() << 6 | (unsigned) k16.registers[FIELD] << 15) : value;
}

static void line(unsigned line) {
	if (line == 0 && (k16.registers[CONTROL] & CONTROL_LIST) && k053246Takes(&k16.packed)) {  // the 053246 has copied its list
		k16Hold(0, LIST_LEVEL, true);
	}
}

// xmenabl is a copy whose sprites are made without the 053246. Its program has been given a part that turns the sizes in the list into a mask of 48
// bits, which it writes in place of three words, and marks the sprite with the bit that says that both directions have the same size. The mask has three
// bits for each of a block's 16 dots, and as many of them are ones as the dot is drawn times. The list may have 192 sprites, twice as far apart as the
// chip's. (MAME takes the masks for sizes.)
static void copyLine(unsigned lineNow) {
	enum { SPRITES = 192, APART = 2 * K053247_WORDS, FIRST = sizeof(k16.packed.ram) / (2 * APART), SHOWN = 0x8000, MASKED = 0x4000, SAME_SIZE = 0x40 };
	line(lineNow);
	if (lineNow != K16_BLANK || arcMameLike) {
		return;
	}
	memset(k16.shown, 0, sizeof(k16.shown));
	for (unsigned i = 0; i < SPRITES; i++) {
		uint16_t* const to = k16.shown + K053247_WORDS * i;
		memcpy(to, i < FIRST ? k16.packed.ram + APART * i : k16.ram + WORK / 2 + APART * (i - FIRST), 2 * K053247_WORDS);
		if ((to[0] & (SHOWN | MASKED)) == (SHOWN | MASKED)) {
			unsigned const times = (unsigned) (__builtin_popcount(to[4]) + __builtin_popcount(to[5]) + __builtin_popcount(to[7]));
			to[0] = times ? to[0] : 0;
			to[4] = (uint16_t) (times ? 16 * SAME_SIZE / times : 0), to[7] = 0;
		}
	}
}

// --- The picture ---

static void tile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	(void) bank;
	c->color = order.colors[layer] + (layer == 0 ? c->color >> 4 : c->color >> 2 & 0x1F);
}

static void sprite(struct K053247Cell* c) {
	c->is.under = k053251Under(&order, (c->is.color & 0xE0) >> 4);
	c->is.color = order.sprites + (c->is.color & 0x1F);
}

static void show(struct KonamiPicture* p) {
	static const uint8_t sources[K053251_MAPS] = { 3, 0, 2 };
	k053251Order(&order, &k16.order, sources);
	konamiPictureFill(p, 16 * k053251Colors(&k16.order, 4) + 1);  // (the color behind everything is the second of its sixteen)
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		k052109Draw(&k16.tiles, &k16Hw.tiles, p, order.map[i], K052109_ALL, false, (uint8_t) (1 << i));
	}
	k053247Draw(&k16.packed, &k16Hw.packed, p);
}

// --- Two screens ---

static void halfShow(int from, int to) {
	struct KonamiPicture half = halves[k16.registers[FIELD]];
	half.from = from, half.to = to;
	show(&half);
}

static void pairShow(struct KonamiPicture* p) {
	if (!arcMameLike) {
		halfShow(p->from, p->to);
	}
	for (int y = p->from; y < p->to; y++) {
		for (unsigned i = 0; i < 2; i++) {
			memcpy(p->dots + y * p->width + (int) i * HALF_WIDTH, pair.shown[i] + y * HALF_WIDTH, HALF_WIDTH * sizeof(uint16_t));
		}
	}
}

// Of the registers those that say how the maps lie are the left screen's for both.
static void pageTake(void) {
	unsigned const field = k16.registers[FIELD], page = field + (k16.registers[CONTROL] & CONTROL_PAGES ? 2 : 0);
	for (unsigned i = 0; i < PAGE_WORDS; i++) {
		if (i != TILES_ASK && (page == 0 || (i != 0x1C00 && i != 0x1C80 && i != 0x1E80))) {
			k052109Write(&k16.tiles, &k16Hw.tiles, i, (uint8_t) pair.page[page][i]);
		}
	}
	if (arcMameLike || k053246Takes(&k16.packed)) {
		memcpy(k16.packed.ram, k16.ram + (WORK + 0x2000 * field) / 2, sizeof(k16.packed.ram));
		memcpy(k16.shown, k16.packed.ram, sizeof(k16.shown));
	}
}

static void pairLine(unsigned lineNow) {
	line(lineNow);
	if (lineNow == K16_BLANK) {
		k16.registers[FIELD] ^= 1;
		pageTake();
		if (arcMameLike) {  // (it draws the picture that is to come now, and shows it at the next blank)
			k052109Begins(&k16.tiles);
			halfShow(0, K16_SEEN);
		}
	}
}

static bool pairLoad(void) {
	for (unsigned i = 0; i < PAGES; i++) {
		k16Hw.memory[i] = (struct K16Memory) { pair.page[i], sizeof(pair.page[i]) };
	}
	arcStatePart(&pair, sizeof(pair), NULL);
	for (unsigned i = 0; i < 2; i++) {
		halves[i] = (struct KonamiPicture) { .left = i ? RIGHT_FROM : 0, .top = K16_FIRST, .width = HALF_WIDTH, .height = K16_SEEN, .dots = pair.shown[i] };
	}
	return true;
}

static void pairPower(void) {
	memset(&pair, 0, sizeof(pair));
}

static void pairLoaded(void) {
	k16.registers[FIELD] &= 1;
	for (unsigned i = 0; i < 2; i++) {
		halves[i].marks = k16Hw.picture.marks;
	}
}

// --- The machines ---

#define FIRST_SPOTS \
	{ 0x000000, 0x0FFFFF, .what = K16_ROM }, \
	{ 0x100000, 0x100FFF, .what = K16_PACKED }, \
	{ 0x101000, 0x101FFF, .what = K16_WORK, .from = WORK }
#define CHIP_SPOTS \
	{ 0x104000, 0x104FFF, .what = K16_SCREEN }, \
	{ 0x108000, 0x108001, .what = K16_OWN, .n = CONTROL }, \
	{ 0x108020, 0x108027, .what = K16_PACKED_SET, .half = K16_EACH }
#define LAST_SPOTS \
	{ 0x108060, 0x10807F, .what = K16_ORDER, .half = K16_LOW }, \
	{ 0x10A000, 0x10A001, .what = K16_PORT, .n = K16_P2_P4 }, \
	{ 0x10A000, 0x10A001, .what = K16_DOG }, \
	{ 0x10A002, 0x10A003, .what = K16_PORT, .n = K16_P1_P3 }, \
	{ 0x10A004, 0x10A005, .what = K16_PORT, .n = K16_EEPROM }, \
	{ 0x10A00C, 0x10A00D, .what = K16_PACKED_ROM, .half = K16_EACH }, \
	{ 0x110000, 0x113FFF, .what = K16_WORK }, \
	{ 0x18C000, 0x197FFF, .what = K16_TILES_BYTES, .half = K16_LOW }, \
	{ .what = K16_END }
static const struct K16Spot xmenSpots[] = {
	FIRST_SPOTS,
	CHIP_SPOTS,
	{ 0x108040, 0x10805F, .what = K16_BOTH, .half = K16_LOW },
	LAST_SPOTS,
};
static const struct K16Spot xmenablSpots[] = {
	FIRST_SPOTS,
	{ 0x103FFE, 0x103FFF, .what = K16_OWN, .n = TUNE },
	CHIP_SPOTS,
	{ 0x10804C, 0x10804D, .what = K16_OWN, .n = OKI_BANK_AT },
	{ 0x10804E, 0x10804F, .what = K16_OKI, .half = K16_LOW },
	LAST_SPOTS,
};
static const struct K16Spot xmen6pSpots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x080000, 0x0FFFFF, .what = K16_ROM, .from = 0x080000 },
	{ 0x100000, 0x103FFF, .what = K16_WORK, .from = WORK },
	{ 0x104000, 0x104FFF, .what = K16_SCREEN },
	{ 0x108000, 0x108001, .what = K16_OWN, .n = CONTROL },
	{ 0x108020, 0x108027, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x108040, 0x10805F, .what = K16_BOTH, .half = K16_LOW },
	{ 0x108060, 0x10807F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x10A000, 0x10A001, .what = K16_PORT, .n = K16_P2_P4 },
	{ 0x10A000, 0x10A001, .what = K16_DOG },
	{ 0x10A002, 0x10A003, .what = K16_PORT, .n = K16_P1_P3 },
	{ 0x10A004, 0x10A005, .what = K16_PORT, .n = K16_EEPROM },
	{ 0x10A006, 0x10A007, .what = K16_PORT, .n = K16_P5_P6 },
	{ 0x10A00C, 0x10A00D, .what = K16_PACKED_ROM, .half = K16_EACH },
	{ 0x110000, 0x113FFF, .what = K16_WORK },
	{ 0x18C000, 0x18EFFF, .what = K16_MEMORY, .n = 0 },
	{ 0x18F000, 0x18FFFF, .what = K16_MEMORY_READ, .n = 0, .from = 2 * PAGE_SET },
	{ 0x18F000, 0x18FFFF, .what = K16_OWN, .n = PAGE_0 },
	{ 0x190000, 0x197FFF, .what = K16_MEMORY, .n = 0, .from = 0x4000 },
	{ 0x1AC000, 0x1B7FFF, .what = K16_MEMORY, .n = 1 },
	{ 0x1CC000, 0x1D7FFF, .what = K16_MEMORY, .n = 2 },
	{ 0x1EC000, 0x1F7FFF, .what = K16_MEMORY, .n = 3 },
	{ .what = K16_END },
};

#define CHIPS .hertz = 16000000, .colors = 2048, .saves = true, .tilesLevel = TILES_LEVEL, .tilesRom = "k052109", .packedRom = "k053246", .tile = tile, \
	.packed = sprite, .spritesRight = -43, .spritesUp = -2, .read = ownRead, .write = ownWrite, .workAt = 0x110000, .workSize = WORK
static const struct K16Machine machines[] = {
	{ .name = "xmen", CHIPS, .left = 8, .width = 304, .spots = xmenSpots, .port = port, .line = line, .show = show, .sound = &konamiSoundXmen,
		.roms = { .program = "audiocpu", .adpcm = { "k054539" } } },
	{ .name = "xmenabl", CHIPS, .left = 8, .width = 304, .spots = xmenablSpots, .port = port, .line = copyLine, .show = show, .sound = &konamiSoundXmenabl,
		.roms = { .oki = "oki" } },
	{ .name = "xmen6p", CHIPS, .left = 0, .width = 2 * HALF_WIDTH, .spots = xmen6pSpots, .port = pairPort, .line = pairLine, .show = pairShow, .load = pairLoad,
		.power = pairPower, .loaded = pairLoaded, .sound = &konamiSoundXmen, .roms = { .program = "audiocpu", .adpcm = { "k054539" } } },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	pairLoaded();
	if (k16Hw.machine->load) {
		arcOutput.aspect *= 2;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, 0x110000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { k16.tiles.ram, sizeof(k16.tiles.ram), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) k16.packed.ram, sizeof(k16.packed.ram), 0 };
	return true;
}

const struct ArcBoard xmenBoard = { "Konami's xmen", load, k16Unload, k16Power, k16Frame, k16Mode };
