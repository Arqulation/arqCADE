/* Copyright (c) Phil Stroffolino, Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/combatsc.cpp and combatsc_v.cpp (BSD-3-Clause). */

// A copy of the board of combatsc (k121.c) with common parts where that has Konami's: two maps of 32 by 32 tiles, each of whose rows has a
// scroll of its own, a third for the letters, two lists of sprites, and an MSM5205 for the speech, which the Z80 gives each nibble in an
// interrupt that comes when the one before has been taken. How the picture's order comes about isn't known: this is what MAME has.

#include "combatscb.h"
#include "small.h"

#include <string.h>

enum { HERTZ = 3000000, SPEECH_HERTZ = 384000, SPEECH_EACH = 96 };
enum { MAIN, SOUND };                                    // processors
enum { FM, SPEECH };                                     // the sound side's chips
enum { BANK, VIEW, FRONT, TILES, LATCH, SPEECH_BANK };   // small.registers
enum { COLORS = 0x0600, WORK = 0x0800, VIEWS = 0x2000, VIEW_SIZE = 0x2000, SOUND_RAM = 0x6000, SCROLLS = 0x6800, RAM_ALL = 0x6900 };  // small.ram
enum { BANK_SIZE = 0x4000, FIXED = 0x28000, SPEECH_ROM = 0x8000, IO = 0x1F, WIDTH = 256, SPRITES = 0x1000, SPRITES_SIZE = 0x400 };
enum { IN0, IN1, DSW1, DSW2 };

static struct {
	struct ArcTiles tiles[2], sprites[2];
	const uint8_t* looks;                                // for each color and dot of a sprite: its color's low four bits, turned over
} pictures;

static uint8_t* view(unsigned n) {
	return small.ram + VIEWS + n * VIEW_SIZE;
}

// --- The 6309 ---

static void map(void) {
	uint8_t* const seen = view(small.registers[VIEW] & 1);
	unsigned const data = small.registers[BANK], bank = data & 0x10 && data != IO ? data >> 1 & 7 : 8 + (data & 1);
	const uint8_t* const rom = smallRom(MAIN, bank * BANK_SIZE, BANK_SIZE);
	smallMap(MAIN, 0x0000, 0x04FF, small.ram, small.ram);
	smallMap(MAIN, 0x0600, 0x06FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x0800, 0x1FFF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x2000, 0x3FFF, seen, seen);
	smallMap(MAIN, 0x4000, 0x7FFF, rom, NULL);
	if (data == IO) {
		smallMap(MAIN, 0x4400, 0x44FF, NULL, NULL);      // (the ports; what is written goes to mainWrite in any case)
	}
	smallMap(MAIN, 0x8000, 0xFFFF, smallRom(MAIN, FIXED, 0x8000), NULL);
	smallMap(SOUND, 0x0000, 0x7FFF, smallRom(SOUND, 0, 0x8000), NULL);
	smallMap(SOUND, 0x8000, 0x87FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	smallMap(SOUND, 0xC000, 0xFFFF, smallRom(SOUND, SPEECH_ROM + (small.registers[SPEECH_BANK] & 1) * BANK_SIZE, BANK_SIZE), NULL);
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0x4400: return smallPort(IN0);
	case 0x4401: return smallPort(IN1);
	case 0x4402: return smallPort(DSW1);
	case 0x4403: return smallPort(DSW2);
	default: return at >= 0x4400 && at < 0x4500 ? smallRom(MAIN, (8 + 1) * BANK_SIZE, BANK_SIZE)[at & 0x3FFF] : 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at == 0x0500) {
		small.registers[VIEW] = data >> 6 & 1, small.registers[BANK] = data & 0x1F;
		map();
	} else if (at >= 0x4000 && at < 0x8000 && small.registers[BANK] == IO) {
		if (at == 0x4400) {
			small.registers[FRONT] = data >> 5 & 1, small.registers[VIEW] = data >> 6 & 1;
			map();
		} else if (at == 0x4800) {
			smallTo(SOUND);
			small.registers[LATCH] = data;
			smallNmi(SOUND, true);
		} else if (at == 0x4C00) {
			small.registers[TILES] = data;
		} else if (at < 0x4080) {
			small.ram[SCROLLS + (at & 0x7F)] = data;
		}
	}
}

// --- The Z80 ---

static uint8_t soundRead(uint16_t at) {
	switch (at) {
	case 0x9000: case 0x9001: case 0x9008: case 0x9009: return smallSoundRead(FM, at & 1);
	case 0xA000:
		smallNmi(SOUND, false);
		return small.registers[LATCH];
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x9000: case 0x9001:
		smallSoundWrite(FM, at & 1, data);
		break;
	case 0x9800:
		smallSoundWrite(SPEECH, 0, (uint8_t) ((data & 0x10) << 3 | (data & 15)));
		if (small.registers[SPEECH_BANK] != data >> 7) {
			small.registers[SPEECH_BANK] = data >> 7;
			map();
		}
		break;
	case 0xA800:
		smallIrq(SOUND, false);
		break;
	default:
		break;
	}
}

static void nibbleTaken(void) {
	smallIrq(SOUND, true);
}

static void line(unsigned n) {
	if (n == smallHw.blank) {
		smallIrqOnce(MAIN);
	}
}

static void reset(void) {
	small.registers[TILES] = 0xFF;
}

// --- The picture ---

static void colors(uint32_t* to) {
	uint16_t words[128];
	for (unsigned i = 0; i < 128; i++) {
		words[i] = (uint16_t) (small.ram[COLORS + 2 * i] | small.ram[COLORS + 2 * i + 1] << 8);
	}
	konamiColorsBgr(words, 128, to);
}

static void mapDraw(struct KonamiPicture* p, unsigned n, bool opaque) {
	const uint8_t *const cells = view(n), *const scrolls = small.ram + SCROLLS + n * 0x20;
	int const chosen = 4 * (((small.registers[TILES] >> 4 * n) & 15) - 1), first = chosen < 0 ? 0 : chosen;
	unsigned const right = n ? 3 : 5;                    // (how far each is moved)
	for (int y = p->from; y < p->to; y++) {
		unsigned const down = (unsigned) (y + p->top + scrolls[0] + 1) & 0xFF, row = down >> 3;
		unsigned const across = small.ram[SCROLLS + 0x40 + n * 0x20 + row] + right;
		uint16_t* const dots = p->dots + y * p->width;
		for (int x = -(int) (across & 7); x < p->width; x += 8) {
			unsigned const at = row * 32 + ((unsigned) (x + (int) across) >> 3 & 31);
			uint8_t const looks = cells[at];
			int const bank = (looks & 0xB0 ? first : 0) + (looks >> 7) + (looks >> 3 & 2) + (looks >> 3 & 4);
			unsigned const color = (n * 4 + (bank == 0 || bank >= 0x1C || looks & 0x40 ? 1 : 3)) * 16;
			const uint8_t* const tile = pictures.tiles[n].dots + ((cells[at + 0x400] + 256u * (unsigned) bank) % pictures.tiles[n].count) * 64 + (down & 7) * 8;
			for (int i = x < 0 ? -x : 0; i < 8 && x + i < p->width; i++) {
				if (tile[i] || opaque) {
					dots[x + i] = (uint16_t) (color + tile[i]);
				}
			}
		}
	}
}

static void lettersDraw(struct KonamiPicture* p) {
	for (int y = p->from; y < p->to; y++) {
		unsigned const down = (unsigned) (y + p->top) & 0xFF;
		const uint8_t* const cells = view(0) + 0xC00 + (down >> 3) * 32;
		uint16_t* const dots = p->dots + y * p->width;
		for (int x = 0; x < p->width; x++) {
			uint8_t const dot = pictures.tiles[1].dots[cells[x >> 3] * 64u + (down & 7) * 8 + (unsigned) (x & 7)];
			dots[x] = dot ? 0x10 + dot : dots[x];
		}
	}
}

static void spritesDraw(struct KonamiPicture* p, unsigned n) {
	const uint8_t *const list = view(n) + SPRITES, *const ends = small.ram + 0xC0 + 2 * n;
	int const most = (0x3400 - (ends[0] << 8 | ends[1])) / 8;  // where the program says that its list begins
	int const first = most >= 0 && most <= 0x80 ? SPRITES_SIZE / 8 - most : 0;
	for (int i = SPRITES_SIZE / 8 - 1; i > first; i--) {
		const uint8_t* const s = list + i * 8;
		uint8_t const looks = s[3];
		int const left = s[2] - 71 + (looks & 1) * 256, top = 242 - s[1] - p->top;
		unsigned const number = ((s[0] & 2u) << 1 | (s[0] & 4u) >> 1 | (s[0] & ~6u)) + 256 * ((s[4] & 3u) | (looks & 0x40u) >> 4);
		const uint8_t *const dots = pictures.sprites[n].dots + number % pictures.sprites[n].count * 256, *const shades = pictures.looks + (s[4] & 0xF0);
		for (int y = top < p->from ? p->from - top : 0; y < 16 && top + y < p->to; y++) {
			uint16_t* const to = p->dots + (top + y) * p->width;
			for (int x = left < 0 ? -left : 0; x < 16 && left + x < p->width; x++) {
				uint8_t const dot = dots[y * 16 + (looks & 0x10 ? 15 - x : x)];
				if (dot != 15) {
					to[left + x] = (uint16_t) (n * 0x40 + (~shades[dot] & 15));
				}
			}
		}
	}
}

static void show(struct KonamiPicture* p) {
	unsigned const front = small.registers[FRONT] ? 1 : 0;
	mapDraw(p, !front, true);
	spritesDraw(p, 0);
	mapDraw(p, front, false);
	spritesDraw(p, 1);
	lettersDraw(p);
}

// --- Loading ---

static void unload(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&pictures.tiles[i]), arcTilesFree(&pictures.sprites[i]);
	}
	memset(&pictures, 0, sizeof(pictures));
}

static bool pictureLoad(void) {
	enum { HALF = 0x40000, PLANE = 0x10000 * 8 };
	struct ArcLayout tile = { 8, 8, 4, 0x2000, 64, { 0, PLANE, 2 * PLANE, 3 * PLANE }, { 0 }, { 0 } };
	struct ArcLayout sprite = { 16, 16, 4, 0x800, 256, { 3 * PLANE, 2 * PLANE, PLANE, 0 }, { 0 }, { 0 } };
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const sprites = arcMemory("gfx2"), *const proms = arcMemory("proms");
	if (!tiles || !sprites || !proms || tiles->size < 2 * HALF || sprites->size < 2 * HALF || proms->size < 0x100
			|| !smallRom(MAIN, FIXED, 0x8000) || !smallRom(SOUND, 0, 0x10000)) {
		return false;
	}
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i, tile.y[i] = i * 8;
		sprite.x[i] = (i & 7) + (i >> 3) * 128, sprite.y[i] = i * 8;
	}
	pictures.looks = proms->data;
	arcWatched[0] = (struct ArcWork) { small.ram + WORK, VIEWS - WORK, WORK };
	arcWatched[1] = (struct ArcWork) { small.ram + COLORS, 0x100, COLORS };
	arcWatched[2] = (struct ArcWork) { view(0), VIEW_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { view(1), VIEW_SIZE, 0 };
	for (unsigned i = 0; i < 2; i++) {
		struct ArcMemory halves[2] = { *tiles, *sprites };
		for (unsigned k = 0; k < 2; k++) {
			halves[k].data += i * HALF, halves[k].size = HALF;
		}
		if (!arcTilesLoad(&pictures.tiles[i], &halves[0], &tile) || !arcTilesLoad(&pictures.sprites[i], &halves[1], &sprite)) {
			return false;
		}
	}
	return true;
}

static const struct SmallChip chips[] = {
	{ .kind = SMALL_S_OPN, .hertz = HERTZ, .gain = 0.20, .music = 0.20 },
	{ .kind = SMALL_S_ADPCM, .hertz = SPEECH_HERTZ, .gain = 0.70 }, { .kind = SMALL_S_END },
};

static const struct SmallMachine machines[] = {
	{ .name = "combatscb", .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES, .width = WIDTH, .first = 16, .seen = 224, .ram = RAM_ALL, .ramAt = WORK,
		.cpus = { { SMALL_6809, HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false },
			{ SMALL_Z80, HERTZ, "audiocpu", soundRead, soundWrite, NULL, NULL, false, .beats = HERTZ / (SPEECH_HERTZ / SPEECH_EACH), .beat = nibbleTaken } },
		.ports = { "IN0", "IN1", "DSW1", "DSW2" }, .chips = chips,
		.load = pictureLoad, .unload = unload, .reset = reset, .map = map, .line = line, .colors = colors, .show = show },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, 1, problem, size);
}

const struct ArcBoard combatscbBoard = { "A copy of Konami's board with two 007121s", load, smallUnload, smallPower, smallFrame, smallMode };
