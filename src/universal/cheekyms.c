/* Copyright (c) Lee Taylor
 * Copyright (c) Chris Moore
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/cheekyms.cpp (BSD-3-Clause). */

#include "cheekyms.h"
#include "../konami/layers.h"
#include "../konami/small.h"

#include <string.h>

// A Z80, a map in whose columns 8 to 11 the player's figure climbs by single dots, and eight sprites behind it. The sounds come from timers and
// amplifiers, for which recordings stand here, but for the music: that is a line of the program's.
enum { HERTZ = 2500000, DOTS_HERTZ = 5408000, DOTS = 352, LINES = 262, WIDTH = 256, FIRST = 32, SEEN = 192, BLANK = FIRST + SEEN, SOUND_HERTZ = 48000 };
enum { MAIN };                                        // the processor
enum { DSW, INPUTS, COIN };                           // ports
enum { SOUNDS, PICTURE, COIN_WAS };                   // small.registers: what was last written to ports 40 and 80, and the coin's switch
enum { MUTE = 0x01, EXTRA = 0x02, MASK = 0x04, OTHER_COLORS = 0x40, TURNED = 0x80, MUSIC = 0x80 };  // their bits
enum { RAM = 0, RAM_SIZE = 0x400, MAP = 0x400, MAP_SIZE = 0x400, SPRITES = 0x800, SPRITES_SIZE = 0x20, RAM_ALL = 0x820 };  // small.ram
enum { SIDE = 32, SETS = 32, SPRITE_SETS = 8, SPRITE_COLORS = 0x80, COLORS = 0xC0 };
enum { RECORDED, DAC };                               // sound chips
enum { COINS, CHEESE, HAMMER, MOUSE_DIES, PEST_DIES, MOUSE, PEST, RECORDINGS };

static struct {
	struct ArcTiles tiles, sprites;
	uint16_t pens[SETS][4], spritePens[SPRITE_SETS][4];
} hw;

// --- What the processor sees ---

static void sound(unsigned which, bool on, bool was) {
	if (on && !was && !(small.registers[PICTURE] & MUTE)) {
		smallSoundWrite(RECORDED, which, (uint8_t) which);
	}
}

static uint8_t mainIn(uint16_t port) {
	return (port & 0xFF) == 0 ? smallPort(DSW) : (port & 0xFF) == 1 ? smallPort(INPUTS) : 0;
}

static void mainOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port >= 0x20 && port < 0x40) {
		small.ram[SPRITES + (port & 31)] = data;
	} else if (port == 0x40) {
		uint8_t const was = small.registers[SOUNDS];
		for (unsigned i = CHEESE; i < RECORDINGS; i++) {  // (bits 6 down to 1)
			sound(i, data >> (7 - i) & 1, was >> (7 - i) & 1);
		}
		small.registers[SOUNDS] = data;
		smallSoundWrite(DAC, 0, (data & MUSIC) && !(small.registers[PICTURE] & MUTE) ? 0xFF : 0);
	} else if (port == 0x80) {
		uint8_t const was = small.registers[PICTURE];
		small.registers[PICTURE] = data;
		sound(COINS, data & EXTRA, was & EXTRA);
		if (!(data & MASK)) {
			smallIrq(MAIN, false);
		}
	}
}

// --- The picture ---

static void line(unsigned n) {
	if (n == BLANK) {
		bool const now = smallPort(COIN) & 1, was = small.registers[COIN_WAS];
		small.registers[COIN_WAS] = now;
		if (now && !was) {
			smallNmi(MAIN, true);
			smallNmi(MAIN, false);
		}
	}
	if ((n == BLANK || n == FIRST) && (small.registers[PICTURE] & MASK)) {  // (at both ends of the blank)
		smallIrq(MAIN, true);
	}
}

// Whose colors come from their column, and in two columns with numbers and in two rows from there.
static uint16_t mapDot(unsigned x, unsigned y) {
	unsigned const column = x / 8, row = y / 8, code = small.ram[MAP + row * SIDE + column], other = small.registers[PICTURE] & OTHER_COLORS ? 0x10 : 0;
	unsigned const set = column >= 30 ? (row < 12 ? 0x15 : row < 20 ? 0x16 : 0x14) : other | (row == 4 || row == 27 ? 0x0C : column / 2);
	return hw.pens[set][hw.tiles.dots[code % hw.tiles.count * 64 + y % 8 * 8 + x % 8]];
}

static void map(struct KonamiPicture* p) {
	enum { LEFT = 8 * 8, RIGHT = 12 * 8, TOP = 5 * 8, BOTTOM = 27 * 8 };  // where the player's figure is
	struct KonamiClip const c = konamiClip(p);
	bool const turned = small.registers[PICTURE] & TURNED;
	int const climbed = small.registers[PICTURE] >> 3 & 7;
	int const left = turned ? WIDTH - RIGHT - 8 : LEFT, right = turned ? WIDTH - LEFT : RIGHT;  // (a column more there: so MAME has it)
	for (int y = c.top; y < c.bottom; y++) {
		for (int x = c.left; x < c.right; x++) {
			int const from = x >= left && x < right && y > TOP && y < BOTTOM ? y + climbed : y;
			uint16_t const dot = from != y && from >= BOTTOM ? ARC_CLEAR : turned ? mapDot((unsigned) (WIDTH - 1 - x), (unsigned) (255 - from))
				: mapDot((unsigned) x, (unsigned) from);
			if (dot != ARC_CLEAR) {
				p->dots[(y - p->top) * p->width + x - p->left] = dot;
			}
		}
	}
}

static void show(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	for (unsigned i = 0; i < SPRITES_SIZE; i += 4) {
		const uint8_t* const s = small.ram + SPRITES + i;
		if (!(s[3] & 8)) {
			continue;
		}
		const uint16_t* const pens = hw.spritePens[~s[3] & 7];
		int const x = 256 - s[2], y = s[1];
		unsigned const code = (~s[0] & 15u) << 1;
		if (s[0] & 0x80) {
			smallSprite(p, &hw.sprites, code | !(small.registers[PICTURE] & TURNED), pens, false, false, x, y);
		} else {                                      // (two of them, side by side or one below the other)
			smallSprite(p, &hw.sprites, code | 0x20, pens, false, false, x, y);
			smallSprite(p, &hw.sprites, code | 0x21, pens, false, false, s[0] & 2 ? x + 16 : x, s[0] & 2 ? y : y + 16);
		}
	}
	map(p);
}

// --- Loading ---

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool boardLoad(void) {
	static const struct ArcLayout letters = { 8, 8, 2, 256, 64, { 0x4000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout shapes = { 16, 16, 2, 64, 256, { 0x4000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
		{ 0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240 } };
	const uint8_t* const rom = smallRom(MAIN, 0, 0x2000);
	const struct ArcMemory* const proms = arcMemory("proms");
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + MAP, MAP_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0x3000 };
	if (!rom || !proms || proms->size < 0x60 || !arcTilesLoad(&hw.tiles, arcMemory("chars"), &letters) || !arcTilesLoad(&hw.sprites, arcMemory("sprites"), &shapes)) {
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {           // (a bit each for red, green and blue; what the fourth is for isn't known)
		unsigned const c = proms->data[(i / 64) * 32 + i % 32] >> (i / 32 & 1 ? 4 : 0);
		smallHw.colors[i] = (c & 1 ? 0xFF0000u : 0) | (c & 2 ? 0x00FF00u : 0) | (c & 4 ? 0x0000FFu : 0);
	}
	for (unsigned i = 0; i < 4 * SETS; i++) {
		hw.pens[i / 4][i % 4] = i % 4 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 4 * SPRITE_SETS; i++) {
		hw.spritePens[i / 4][i % 4] = i % 4 ? (uint16_t) (SPRITE_COLORS + i) : ARC_CLEAR;
	}
	smallMap(MAIN, 0x0000, 0x1FFF, rom, NULL);
	smallMap(MAIN, 0x3000, 0x33FF, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, 0x3800, 0x3BFF, small.ram + MAP, small.ram + MAP);
	return true;
}

static const char* const names[] = { "coin", "eating cheese", "hammer", "mouse dead", "mystery dead", "mouse squeek", "mystery squeek", NULL };
static const struct SmallChip chips[] = {
	[RECORDED] = { .kind = SMALL_S_RECORDED, .hertz = SOUND_HERTZ, .gain = 0.5, .rom = "cheekyms", .names = names },
	[DAC] = { .kind = SMALL_S_DAC, .hertz = 32 * SOUND_HERTZ, .gain = 0.25 }, { .kind = SMALL_S_END },
};
static const struct SmallMachine machines[] = {
	{ .name = "cheekyms", .hertz = DOTS_HERTZ, .dots = DOTS, .lines = LINES, .left = 0, .width = WIDTH, .first = FIRST, .seen = SEEN, .ram = RAM_ALL,
		.load = boardLoad, .unload = unload, .line = line, .show = show, .soundRate = SOUND_HERTZ, .chips = chips, .ports = { "DSW", "INPUTS", "COIN" },
		.cpus = { { SMALL_Z80, HERTZ, "maincpu", NULL, NULL, mainIn, mainOut, false } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard cheekymsBoard = { "Universal cheekyms", load, smallUnload, smallPower, smallFrame, smallMode };
