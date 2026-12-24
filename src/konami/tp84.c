/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/tp84.cpp (BSD-3-Clause). */

#include "tp84.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// 18.432 MHz for the picture and both 6809Es, dots of 6.144 MHz, and 14.31818 MHz for the sound. Two maps of 32 x 32 tiles, the front one of which is
// only seen at the left and right edges, and 24 sprites.
enum { MAIN_HERTZ = 1536000, SOUND_HERTZ = 3579545, SN_HERTZ = 1789772 };
enum { FIRST = 16, BLANK = 240, SIDE = 32, WIDTH = 256, EDGE = 16, TURNED = 240 };
enum { MAIN, SECOND, SOUND };                         // processors
enum { SYSTEM, P1, P2, DSW1, DSW2 };                  // ports
enum { LATCH, BANK, SCROLL_X, SCROLL_Y, SECOND_ASKS, SEEN_BANK, SEEN_X, SEEN_Y };  // small.registers; the last three hold for a whole picture
enum { ASKS, COUNTS_2, COUNTS_1, TURNS_X = 4, TURNS_Y };  // the switches
enum { NUMBERS = 0x0000, HOW = 0x0800, FRONT = 0x400, SHARED = 0x1000, SECOND_RAM = 0x1800, SPRITES = 0x1FA0, SOUND_RAM = 0x2000, COPY = 0x2400,
	RAM_ALL = 0x3400 };                               // small.ram
enum { LIST_LAST = 0x5C, MAPS_SIZE = 0x1000 };
enum { BANKS = 8, TILE_SETS = 64, SPRITE_SETS = 16 };  // of colors

static struct {
	struct ArcTiles tiles, sprites;
	uint16_t tilePens[BANKS * TILE_SETS][16], spritePens[BANKS * SPRITE_SETS][16];
	const uint8_t* maps;                              // what is seen of them
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0x2800: return smallPort(SYSTEM);
	case 0x2820: return smallPort(P1);
	case 0x2840: return smallPort(P2);
	case 0x2860: return smallPort(DSW1);
	case 0x3000: return smallPort(DSW2);
	default: return 0;
	}
}

static void soundAsk(void) {
	smallTo(SOUND);
	smallIrqOnce(SOUND);
}

static void soundLatch(uint8_t data) {
	smallTo(SOUND);
	small.registers[LATCH] = data;
}

static void mainWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x2000: smallWatchdog(); break;
	case 0x2800: small.registers[BANK] = data; break;
	case 0x3800: soundAsk(); break;
	case 0x3A00: soundLatch(data); break;
	case 0x3C00: small.registers[SCROLL_X] = data; break;
	case 0x3E00: small.registers[SCROLL_Y] = data; break;
	default:
		if (at >= 0x3000 && at < 0x3008 && smallSwitch(at & 7, data) && !smallIsOn(ASKS)) {
			smallIrq(MAIN, false);
		}
		break;
	}
}

static uint8_t copyRead(uint16_t at) {                // tp84b has all of it elsewhere
	switch (at) {
	case 0x1A00: case 0x1A20: case 0x1A40: case 0x1A60: return mainRead((uint16_t) (at - 0x1A00 + 0x2800));
	case 0x1C00: return mainRead(0x3000);
	default: return 0;
	}
}

static void copyWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x1800: smallWatchdog(); break;
	case 0x1A00: mainWrite(0x2800, data); break;
	case 0x1E00: soundAsk(); break;
	case 0x1E80: soundLatch(data); break;
	case 0x1F00: small.registers[SCROLL_X] = data; break;
	case 0x1F80: small.registers[SCROLL_Y] = data; break;
	default:
		if (at >= 0x1C00 && at < 0x1C08) {
			mainWrite((uint16_t) (at - 0x1C00 + 0x3000), data);
		}
		break;
	}
}

// The second one puts sprites that the beam has passed further down.
static uint8_t secondRead(uint16_t at) {
	unsigned const line = smallLine();                // (of the 264, the first eight count as F8 to FF)
	return at == 0x2000 ? (uint8_t) (line < 256 ? line : line - 8) : 0;
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at == 0x4000) {
		small.registers[SECOND_ASKS] = data & 1;
		if (!(data & 1)) {
			smallIrq(SECOND, false);
		}
	} else if (at >> 8 == 0x67) {
		if (at >= 0x67A0) {
			smallDraw();
		}
		small.ram[SECOND_RAM + (at & 0x7FF)] = data;
	}
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x6000 ? small.registers[LATCH] : at == 0x8000 ? smallCycles(SOUND) / 1024 & 15 : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xC001: smallSoundWrite(0, 0, data); break;
	case 0xC003: smallSoundWrite(1, 0, data); break;
	case 0xC004: smallSoundWrite(2, 0, data); break;
	default:
		if (at >= 0xA000 && at < 0xA200) {            // lines of the address switch the filters' capacitors
			smallSoundFilter(0, 0, at >> 3 & 3);
			smallSoundFilter(1, 0, at >> 7 & 1);
			smallSoundFilter(2, 0, at >> 8 & 1);
		}
		break;
	}
}

static bool colorsLoad(void) {
	static const uint32_t ohms[4] = { 1000, 470, 220, 100 };
	enum { TILE_TABLE = 0x300, SPRITE_TABLE = 0x400, ALL = 0x500, FOR_TILES = 0x80 };
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < ALL) {
		return false;
	}
	smallColors444(proms->data, ohms, 470);
	for (unsigned bank = 0; bank < BANKS; bank++) {
		smallPens(&hw.tilePens[TILE_SETS * bank], proms->data + TILE_TABLE, TILE_SETS, 4, FOR_TILES | bank << 4, SMALL_CLEAR_NONE);
		smallPens(&hw.spritePens[SPRITE_SETS * bank], proms->data + SPRITE_TABLE, SPRITE_SETS, 16, bank << 4, SMALL_CLEAR_COLOR);
	}
	return true;
}

static bool boardLoad(unsigned at) {                  // where the first program has the maps, and behind them what it shares
	const uint8_t* const rom = smallRom(MAIN, 0x8000, 0x8000), * const second = smallRom(SECOND, 0xE000, 0x2000), * const sound = smallRom(SOUND, 0, 0x4000);
	uint8_t* const ram = small.ram;
	arcWatched[0] = (struct ArcWork) { ram + NUMBERS, 0x800, 0 };
	arcWatched[1] = (struct ArcWork) { ram + HOW, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { ram + SPRITES, 0x60, 0 };
	arcWatched[3] = (struct ArcWork) { ram + SHARED, 0x800, 0 };
	arcWork = (struct ArcWork) { ram + SHARED, 0x800, (uint16_t) (at + SHARED) };
	hw.maps = ram + (arcMameLike ? COPY : NUMBERS);
	if (!rom || !second || !sound) {
		return false;
	}
	smallMap(MAIN, at, at + 0x17FF, ram + NUMBERS, ram + NUMBERS);
	smallMap(MAIN, 0x8000, 0xFFFF, rom, NULL);
	smallMap(SECOND, 0x6000, 0x66FF, ram + SECOND_RAM, ram + SECOND_RAM);
	smallMap(SECOND, 0x6700, 0x67FF, ram + SECOND_RAM + 0x700, NULL);
	smallMap(SECOND, 0x8000, 0x87FF, ram + SHARED, ram + SHARED);
	smallMap(SECOND, 0xE000, 0xFFFF, second, NULL);
	smallMap(SOUND, 0x0000, 0x3FFF, sound, NULL);
	smallMap(SOUND, 0x4000, 0x43FF, ram + SOUND_RAM, ram + SOUND_RAM);
	return colorsLoad() && smallTilesFours(&hw.tiles, "tiles", 0, 0, 8, false) && smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, true);
}

static bool firstLoad(void) {
	return boardLoad(0x4000);
}

static bool copyLoad(void) {
	return boardLoad(0x0000);
}

static void latch(void) {                             // what holds until the picture's end
	small.registers[SEEN_BANK] = small.registers[BANK];
	small.registers[SEEN_X] = small.registers[SCROLL_X], small.registers[SEEN_Y] = small.registers[SCROLL_Y];
	smallHw.turnX = smallIsOn(TURNS_X), smallHw.turnY = smallIsOn(TURNS_Y);
}

static void line(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		smallIrq(MAIN, true);
	}
	if (n == BLANK && small.registers[SECOND_ASKS]) {
		smallIrq(SECOND, true);
	}
	if (n == FIRST && !arcMameLike) {
		latch();
	}
}

static struct ArcCell cell(unsigned at) {
	uint8_t const how = hw.maps[HOW + at], bank = small.registers[SEEN_BANK];
	unsigned const set = (bank & 7u) << 6 | (bank & 0x18u) << 1 | (how & 15);
	return (struct ArcCell) { hw.maps[NUMBERS + at] | (how & 0x30u) << 4, hw.tilePens[set], how & 0x40, how & 0x80 };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(row * SIDE + column);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT + row * SIDE + column);
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer back = { &hw.tiles, SIDE, SIDE, backCell }, front = { &hw.tiles, SIDE, SIDE, frontCell };
	if (arcMameLike && !p->from) {                    // (there it holds from when the first lines are drawn, and so do the maps)
		latch();
		memcpy(small.ram + COPY, small.ram + NUMBERS, MAPS_SIZE);
	}
	bool const turnX = smallHw.turnX, turnY = smallHw.turnY;  // (of the maps only: the program puts its sprites elsewhere by itself)
	unsigned const bank = small.registers[BANK] & 7u;
	smallLayer(p, NULL, &back, small.registers[SEEN_X], small.registers[SEEN_Y]);
	for (const uint8_t* s = small.ram + SPRITES + LIST_LAST; s >= small.ram + SPRITES; s -= 4) {
		int const x = s[0], y = 240 - s[3];
		smallSprite(p, &hw.sprites, s[1], hw.spritePens[bank << 4 | (s[2] & 15)], !(s[2] & 0x40) != turnX, (s[2] & 0x80) != (turnY ? 0x80 : 0),
			turnX ? TURNED - x : x, turnY ? TURNED - y : y);
	}
	struct KonamiClip clip = konamiClip(p);
	clip.right = EDGE;
	smallLayer(p, &clip, &front, 0, 0);
	clip.left = WIDTH - EDGE, clip.right = WIDTH;
	smallLayer(p, &clip, &front, 0, 0);
}

static void loaded(void) {
	small.registers[SECOND_ASKS] &= 1;
	smallHw.turnX = smallIsOn(TURNS_X), smallHw.turnY = smallIsOn(TURNS_Y);
}

// --- The machines ---

#define FILTERED .kind = SMALL_S_SN, .hertz = SN_HERTZ, .gain = 0.75, .ohms = 1000.0 * 3200 / 4200
static const struct SmallChip chips[] = {
	{ FILTERED, .farads = { 47e-9, 470e-9 } }, { FILTERED, .farads = { 470e-9 } }, { FILTERED, .farads = { 470e-9 } }, { .kind = SMALL_S_END },
};

#define MACHINE .hertz = SMALL_HERTZ_18, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES, .width = WIDTH, .first = FIRST, .seen = BLANK - FIRST, \
	.dogWaits = true, .ram = RAM_ALL, .ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" }, .chips = chips, .unload = unload, \
	.line = line, .show = show, .loaded = loaded
#define OTHERS { SMALL_6809, MAIN_HERTZ, "sub", secondRead, secondWrite, NULL, NULL, false }, \
	{ SMALL_Z80, SOUND_HERTZ, "audiocpu", soundRead, soundWrite, NULL, NULL, false }

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "tp84", .cpus = { { SMALL_6809, MAIN_HERTZ, "cpu1", mainRead, mainWrite, NULL, NULL, false }, OTHERS }, .load = firstLoad },
	{ MACHINE, .name = "tp84b", .cpus = { { SMALL_6809, MAIN_HERTZ, "cpu1", copyRead, copyWrite, NULL, NULL, false }, OTHERS }, .load = copyLoad },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard tp84Board = { "Konami tp84", load, smallUnload, smallPower, smallFrame, smallMode };
