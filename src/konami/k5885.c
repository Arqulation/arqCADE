/* Copyright (c) Curt Coder, Manuel Abadia, Nicola Salmoria, Mirko Buffoni, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/jackal.cpp, ddribble.cpp, finalizr.cpp and ironhors.cpp (BSD-3-Clause). */

#include "k5885.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// All of it comes from 18.432 MHz: 6809s of 1.536 MHz and dots of 6.144 MHz. A 005885 has 4 KB of RAM for its map, two bytes to a tile, 4 KB for two
// lists of sprites of five bytes each, 64 bytes for scrolling, and five registers.
enum { MAIN_HERTZ = 1536000, SOUND_HERTZ = 3579545, BLANK = 240, FIRST = 16, TILE = 8, SIDE = 40 };
enum { MAIN, SECOND, THIRD };                         // processors
enum { BANK, LATCH, COLOR_BANK, ENABLES };            // small.registers
enum {                                                // small.ram
	SHARED = 0x0000, COLORS = 0x2100, VIDEO = 0x2800, OBJECTS = 0x3800, CHIP = 0x2000, SOUND_RAM = 0x6800, OWN = 0x7000, RAM_ALL = 0x7800,
};
enum { SCROLL_DOWN, SCROLL_RIGHT, SCROLL_HOW, TILE_BANK, LINES };  // a chip's registers
enum { SPRITE_BYTES = 5, LIST = 0x800, SETS = 128 };

static struct {
	uint8_t registers[2][8];
	uint8_t scrolls[2][0x40];
	uint8_t odd;                                      // every second blank
	uint8_t spare[3];
	uint32_t random;                                  // MAME's, for the MAME-like mode
} board;
static struct {
	struct ArcTiles tiles[2], sprites[2], halves[2];  // of 8 x 8 dots, of 16 x 16, and the second kind as four of the first
	uint16_t many[256];                               // the colors of dots with eight bits
	uint16_t tilePens[SETS][16], spritePens[2][SETS][16];
	bool other;                                       // farwest,
	bool clocked;                                     // finalizrb: its 8749 has a clock at T1
} hw;

// --- What they share ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.random = 0x9D14ABD7;
}

static void turned(void) {
	smallHw.turnX = smallHw.turnY = board.registers[0][LINES] >> 3 & 1;
}

static void reset(void) {
	memset(board.registers, 0, sizeof(board.registers));
	small.mcs.clocked = hw.clocked;
	turned();
}

static void unload(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.tiles[i]);
		arcTilesFree(&hw.sprites[i]);
		arcTilesFree(&hw.halves[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static uint8_t* video(unsigned chip) {
	return small.ram + VIDEO + chip * CHIP;
}

static uint8_t* objects(unsigned chip) {
	return small.ram + OBJECTS + chip * CHIP;
}

static void commonLoad(void) {
	arcStatePart(&board, sizeof(board), NULL);
	arcWatched[0] = (struct ArcWork) { small.ram + SHARED, 0x2000, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + COLORS, 0x400, 0 };
	for (unsigned i = 0; i < 2; i++) {
		arcWatched[2 + 2 * i] = (struct ArcWork) { video(i), 0x1000, 0 };
		arcWatched[3 + 2 * i] = (struct ArcWork) { objects(i), 0x1000, 0 };
	}
}

static const uint8_t* prom(size_t size) {
	const struct ArcMemory* const m = arcMemory("proms");
	return m && m->size >= size ? m->data : NULL;
}

static bool programsMap(unsigned cpu, unsigned start, uint32_t from) {  // from there to the end of its memory
	const uint8_t* const rom = smallRom(cpu, from, 0x10000 - start);
	smallMap(cpu, start, 0xFFFF, rom, NULL);
	return rom != NULL;
}

enum Halves { HALVES, HALVES_LEFT, NO_HALVES };  // what the sizes under 16 x 16 are; with the last, 32 x 16 and 16 x 32 (MAME has not seen ddribble use them)
struct Sprites {
	unsigned chip, count;
	int right;                   // where they begin
	enum Halves halves;
	bool high, up;               // the number has a third upper bit; those far down begin above the top
};

// A sprite is 32 x 32 dots, 16 x 16, 16 x 8, 8 x 16 or 8 x 8.
static void spriteDraw(struct KonamiPicture* p, const struct Sprites* s, const uint8_t* from) {
	uint8_t const how = from[4], size = how & 0x1C;
	unsigned const c = s->chip;
	const uint16_t* const pens = hw.spritePens[c][small.registers[COLOR_BANK] * 16 + (from[1] >> 4)];
	bool const flipX = how & 0x20, flipY = how & 0x40;
	int const x = s->right + from[3] - (how & 1 ? 256 : 0), y = from[2] - (s->up && from[2] > BLANK ? 256 : 0);
	unsigned number = from[0] | (from[1] & (s->high ? 7u : 3u)) << 8;
	bool const whole = s->halves == NO_HALVES;
	if (size == 0x10 || (s->halves == HALVES && size > 0x10) || (whole && (size == 4 || size == 8))) {
		int const wide = size == 8 ? 1 : 2, high = size == 4 ? 1 : 2;
		number &= whole ? ~(size == 0x10 ? 3u : size == 8 ? 2u : 1u) : ~0u;
		for (int i = 0; i < 4; i++) {
			int const column = i & 1, row = i >> 1;
			if (column < wide && row < high) {
				int const left = flipX && wide == 2 ? 1 - column : column, top = flipY && high == 2 ? 1 - row : row;
				smallSprite(p, &hw.sprites[c], number + (unsigned) i, pens, flipX, flipY, x + left * 16, y + top * 16);
			}
		}
		return;
	}
	if (!size || whole) {
		smallSprite(p, &hw.sprites[c], number, pens, flipX, flipY, x, y);
		return;
	}
	const struct ArcTiles* const t = &hw.halves[c];
	unsigned const block = number * 4 + (from[1] >> 2 & 3);
	int const shift = size & 0x0C;
	if (s->halves == HALVES_LEFT) {  // (MAME's way for jackal)
		int const down = shift == 8 ? TILE : 0;
		smallSprite(p, t, block, pens, flipX, flipY, x, y + down);
		if (shift != 0x0C) {
			smallSprite(p, t, shift == 8 ? block - 2 : block + 1, pens, flipX, flipY, shift == 8 ? x : x - TILE, y);
		}
	} else if (shift == 4) {
		smallSprite(p, t, block & ~1u, pens, flipX, flipY, flipX ? x + TILE : x, y);
		smallSprite(p, t, block | 1, pens, flipX, flipY, flipX ? x : x + TILE, y);
	} else if (shift == 8) {
		smallSprite(p, t, block & ~2u, pens, flipX, flipY, x, flipY ? y + TILE : y);
		smallSprite(p, t, block | 2, pens, flipX, flipY, x, flipY ? y : y + TILE);
	} else {
		smallSprite(p, t, block, pens, flipX, flipY, x, y);
	}
}

static void spritesDraw(struct KonamiPicture* p, const struct Sprites* s, const uint8_t* list) {
	for (unsigned i = 0; i < s->count; i++) {
		spriteDraw(p, s, list + i * SPRITE_BYTES);
	}
}

static void pensPlain(uint16_t pens[16], unsigned first, bool clear) {
	for (unsigned dot = 0; dot < 16; dot++) {
		pens[dot] = dot || !clear ? (uint16_t) (first + dot) : ARC_CLEAR;
	}
}

// 256 bytes of a PROM: for each of 16 sets the colors of its dots, of which 0 isn't drawn of a sprite
static void pensProm(uint16_t (*pens)[16], const uint8_t* from, unsigned first, bool clear) {
	for (unsigned i = 0; i < 256; i++) {
		pens[i / 16][i % 16] = i % 16 || !clear ? (uint16_t) (first | (from[i] & 15)) : ARC_CLEAR;
	}
}

static bool spritesLoad(unsigned chip, const char* tag, uint32_t from, uint32_t size) {
	return smallTiles16(&hw.sprites[chip], tag, from, size) && smallTiles8(&hw.halves[chip], tag, from, size);
}

static void latch(uint8_t data) {  // for the second processor
	smallTo(SECOND);
	small.registers[LATCH] = data;
}

// --- jackal: two 6809s; the tiles of both chips together have eight bits a dot, and a map of the first ---

enum { JACKAL_IN0, JACKAL_IN1, JACKAL_IN2, JACKAL_DSW1, JACKAL_DSW2, JACKAL_DIALS };
enum { JACKAL_COLORS = 0x200, SPRITES_SECOND = 0x08, CHIP_SECOND = 0x10, PROGRAM_SECOND = 0x20 };

static uint8_t* jackalScrolls(void) {
	return board.scrolls[small.registers[BANK] & CHIP_SECOND ? 1 : 0];
}

static uint8_t dialRead(unsigned n) {  // a lever that can be turned to eight places, each of which pulls a line low
	uint32_t const place = *smallHw.port[JACKAL_DIALS + n];
	return (uint8_t) ~(place == 0xFFFFFFFF ? 1u : 1u << (place & 7));
}

static uint8_t jackalRead(uint16_t at) {
	if (at >= 0x60) {
		return at < 0x100 ? small.ram[SHARED + at] : 0;
	}
	if (at >= 0x20) {
		return jackalScrolls()[at - 0x20];
	}
	switch (at) {
	case 0x00: case 0x01: case 0x02: case 0x03: return board.registers[0][at];
	case 0x10: return smallPort(JACKAL_DSW1);
	case 0x11: return smallPort(JACKAL_IN1);
	case 0x12: return smallPort(JACKAL_IN2);
	case 0x13: return smallPort(JACKAL_IN0);
	case 0x14: case 0x15: return dialRead(at & 1);
	case 0x18: return smallPort(JACKAL_DSW2);
	default: return 0;
	}
}

static void jackalMap(void) {
	uint8_t const bank = small.registers[BANK];
	uint8_t* const map = video(bank & CHIP_SECOND ? 1 : 0);
	uint8_t* const lists = objects(bank & SPRITES_SECOND ? 1 : 0);
	smallMap(MAIN, 0x2000, 0x2FFF, map, map);
	smallMap(MAIN, 0x3000, 0x3FFF, lists, lists);
	smallMap(MAIN, 0x4000, 0xBFFF, smallRom(MAIN, bank & PROGRAM_SECOND ? 0xC000 : 0x4000, 0x8000), NULL);
}

static void jackalWrite(uint16_t at, uint8_t data) {
	if (at >= 0x60 && at < 0x100) {
		small.ram[SHARED + at] = data;
	} else if (at >= 0x20 && at < 0x60) {
		jackalScrolls()[at - 0x20] = data;
	} else if (at <= LINES) {
		board.registers[0][at] = data;
		turned();
	} else if (at == 0x19) {
		smallWatchdog();
	} else if (at == 0x1C) {
		small.registers[BANK] = data;
		jackalMap();
	}
}

static uint8_t jackalSecondRead(uint16_t at) {
	return (at & 0xFFFE) == 0x2000 ? smallSoundRead(0, at & 1) : at >= 0x6000 && at < 0x6060 ? small.ram[OWN + (at & 0xFF)]
		: at >= 0x6060 && at < 0x6100 ? small.ram[SHARED + (at & 0xFF)] : 0;
}

static void jackalSecondWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0x2000) {
		smallSoundWrite(0, at & 1, data);
	} else if (at >= 0x6000 && at < 0x6100) {
		small.ram[(at < 0x6060 ? OWN : SHARED) + (at & 0xFF)] = data;
	}
}

static bool jackalTilesLoad(void) {
	const struct ArcMemory* const rom = arcMemory("gfx");
	struct ArcLayout layout = { .width = TILE, .height = TILE, .planes = 8, .count = 0x1000, .step = 256 };
	for (unsigned i = 0; i < TILE; i++) {
		layout.plane[i] = i % 4 + (i < 4 ? 0 : 0x40000 * 8), layout.x[i] = 4 * i, layout.y[i] = 32 * i;
	}
	return rom && rom->size >= 0x80000 && arcTilesLoad(&hw.tiles[0], rom, &layout);
}

static bool jackalLoad(void) {
	const uint8_t* const from = prom(0x200);
	if (!from || !jackalTilesLoad() || !spritesLoad(0, "gfx", 0x20000, 0x20000) || !spritesLoad(1, "gfx", 0x60000, 0x20000)) {
		return false;
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.many[i] = (uint16_t) (0x100 + i);
	}
	pensProm(hw.spritePens[0], from, 0, true);
	pensProm(hw.spritePens[1], from + 0x100, 0x10, true);
	commonLoad();
	arcWatched[0].data = small.ram + SHARED + 0x60;
	smallMap(MAIN, 0x0100, 0x1FFF, small.ram + SHARED + 0x100, small.ram + SHARED + 0x100);
	smallMap(SECOND, 0x6100, 0x7FFF, small.ram + SHARED + 0x100, small.ram + SHARED + 0x100);
	smallMap(SECOND, 0x4000, 0x43FF, small.ram + COLORS, small.ram + COLORS);
	return programsMap(MAIN, 0xC000, 0) && programsMap(SECOND, 0x8000, 0) && smallRom(MAIN, 0xC000, 0x8000);
}

static void jackalLine(unsigned n) {
	if (n == BLANK && (board.registers[0][LINES] & 2)) {
		smallIrqOnce(MAIN);
		smallNmi(SECOND, true);
		smallNmi(SECOND, false);
	}
}

static void jackalColors(uint32_t* colors) {
	uint8_t words[2 * JACKAL_COLORS];
	for (unsigned i = 0; i < sizeof(words); i++) {
		words[i] = small.ram[COLORS + (i ^ 1)];
	}
	konamiColors(words, JACKAL_COLORS, colors);
}

static struct ArcCell jackalCell(unsigned column, unsigned row) {
	const uint8_t* const map = video(0) + row * 32 + column;
	uint8_t const how = map[0];
	return (struct ArcCell) { map[0x400] | (how & 0xC0u) << 2 | (how & 0x30u) << 6, hw.many, how & 0x10, how & 0x20 };
}

static void jackalShow(struct KonamiPicture* p) {
	const uint8_t* const r = board.registers[0];
	const struct SmallLayer map = { &hw.tiles[0], 32, 32, jackalCell };
	unsigned const how = r[SCROLL_HOW] & 2 ? r[SCROLL_HOW] & 0x0C : 0, list = r[TILE_BANK] & 8 ? LIST : 0;
	int16_t own[32];
	for (unsigned i = 0; i < 32; i++) {
		own[i] = board.scrolls[0][i];
	}
	if (how & 8) {
		smallLayerRows(p, NULL, &map, own, r[SCROLL_DOWN]);
	} else if (how & 4) {
		smallLayerColumns(p, NULL, &map, r[SCROLL_RIGHT], own);
	} else {
		smallLayer(p, NULL, &map, r[SCROLL_RIGHT], r[SCROLL_DOWN]);
	}
	spritesDraw(p, &(struct Sprites) { .chip = 1, .count = 49, .halves = HALVES_LEFT, .up = true }, objects(1) + list);
	spritesDraw(p, &(struct Sprites) { .chip = 0, .count = 256, .halves = HALVES_LEFT, .up = true }, objects(0) + list);
}

static const struct SmallChip jackalChips[] = {
	{ .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .sides = true, .gain = 0.50 }, { .kind = SMALL_S_END },
};

// --- ddribble: three 6809s that share memory, two of each other's; a YM2203 whose port works a VLM5030 and the filters behind its PSG ---

enum { DDRIBBLE_P1, DDRIBBLE_P2, DDRIBBLE_SYSTEM, DDRIBBLE_DSW1, DDRIBBLE_DSW2, DDRIBBLE_DSW3 };
enum { DDRIBBLE_OPN, DDRIBBLE_VLM };

static void ddribbleMap(void) {
	smallMap(MAIN, 0x8000, 0x9FFF, smallRom(MAIN, (small.registers[BANK] & 7) * 0x2000u, 0x2000), NULL);
}

static void ddribbleWrite(uint16_t at, uint8_t data) {
	if (at <= LINES || (at >= 0x0800 && at <= 0x0800 + LINES)) {
		board.registers[at >> 11][at & 7] = data;
		turned();
	} else if (at == 0x8000) {
		small.registers[BANK] = data;
		ddribbleMap();
	}
}

static uint8_t ddribbleSecondRead(uint16_t at) {
	switch (at) {
	case 0x2800: return smallPort(DDRIBBLE_DSW1);
	case 0x2801: return smallPort(DDRIBBLE_P1);
	case 0x2802: return smallPort(DDRIBBLE_P2);
	case 0x2803: return smallPort(DDRIBBLE_SYSTEM);
	case 0x2C00: return smallPort(DDRIBBLE_DSW2);
	case 0x3000: return smallPort(DDRIBBLE_DSW3);
	default: return 0;
	}
}

static void ddribbleSecondWrite(uint16_t at, uint8_t data) {
	(void) data;
	if (at == 0x3C00) {
		smallWatchdog();
	}
}

static uint8_t ddribbleThirdRead(uint16_t at) {
	return (at & 0xFFFE) == 0x1000 ? smallSoundRead(DDRIBBLE_OPN, at & 1) : 0;
}

static void ddribbleThirdWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0x1000) {
		smallSoundWrite(DDRIBBLE_OPN, at & 1, data);
	} else if (at == 0x3000) {
		smallSoundWrite(DDRIBBLE_VLM, 0, data);
	}
}

static uint8_t ddribblePortsIn(unsigned port) {
	if (port && arcMameLike) {                        // (where a random number stands for what the speech chip says)
		board.random = 1664525 * board.random + 1013904223;
		return (uint8_t) (board.random >> 16);
	}
	return port ? smallSoundRead(DDRIBBLE_VLM, 0) : 0;
}

static void ddribblePortsOut(unsigned port, uint8_t data) {
	if (port) {
		return;
	}
	smallSoundWrite(DDRIBBLE_VLM, 2, data >> 6 & 1);
	smallSoundWrite(DDRIBBLE_VLM, 1, data >> 5 & 1);
	smallSoundWrite(DDRIBBLE_VLM, 3, data >> 4 & 1);
	smallSoundWrite(DDRIBBLE_VLM, 4, data >> 3 & 1);
	for (unsigned i = 0; i < 3; i++) {
		smallSoundFilter(DDRIBBLE_OPN, i, data >> i & 1);
	}
}

static bool ddribbleLoad(void) {
	const uint8_t* const from = prom(0x100);
	if (!from || !smallTiles8(&hw.tiles[0], "gfx1", 0, 0x20000) || !smallTiles8(&hw.tiles[1], "gfx2", 0, 0x40000)
			|| !spritesLoad(0, "gfx1", 0x20000, 0x20000) || !spritesLoad(1, "gfx2", 0x40000, 0x40000)) {
		return false;
	}
	pensPlain(hw.tilePens[0], 0x30, true);
	pensPlain(hw.tilePens[1], 0x10, false);
	for (unsigned i = 0; i < 16; i++) {
		pensPlain(hw.spritePens[0][i], 0x20, true);
	}
	pensProm(hw.spritePens[1], from, 0, true);
	commonLoad();
	smallMap(MAIN, 0x1800, 0x18FF, small.ram + COLORS, small.ram + COLORS);
	for (unsigned i = 0; i < 2; i++) {
		smallMap(MAIN, 0x2000 + i * 0x4000, 0x2FFF + i * 0x4000, video(i), video(i));
		smallMap(MAIN, 0x3000 + i * 0x4000, 0x3FFF + i * 0x4000, objects(i), objects(i));
	}
	smallMap(MAIN, 0x4000, 0x5FFF, small.ram + SHARED, small.ram + SHARED);
	smallMap(SECOND, 0x0000, 0x1FFF, small.ram + SHARED, small.ram + SHARED);
	smallMap(SECOND, 0x2000, 0x27FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	smallMap(THIRD, 0x0000, 0x07FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return programsMap(MAIN, 0xA000, 0xA000) && programsMap(SECOND, 0x8000, 0) && programsMap(THIRD, 0x8000, 0);
}

static void ddribbleLine(unsigned n) {
	for (unsigned i = 0; n == BLANK && i < 2; i++) {
		if (board.registers[i][LINES] & 2) {
			smallFirqOnce(i ? SECOND : MAIN);
		}
	}
}

static void ddribbleColors(uint32_t* colors) {
	konamiColors(small.ram + COLORS, 0x40, colors);
}

static struct ArcCell ddribbleCell(unsigned chip, unsigned column, unsigned row) {
	const uint8_t* const map = video(chip) + (column & 32) * 64 + row * 32 + (column & 31);
	uint8_t const how = map[0];
	unsigned const bank = board.registers[chip][TILE_BANK] & (chip ? 3u : 2u);
	return (struct ArcCell) { map[0x400] | (how & 0xC0u) << 2 | (how & 0x20u) << 5 | (chip ? bank << 11 : bank << 10), hw.tilePens[chip], how & 0x10, how & 0x20 };
}

static struct ArcCell ddribbleFront(unsigned column, unsigned row) {
	return ddribbleCell(0, column, row);
}

static struct ArcCell ddribbleBack(unsigned column, unsigned row) {
	return ddribbleCell(1, column, row);
}

static void ddribbleShow(struct KonamiPicture* p) {
	const struct SmallLayer front = { &hw.tiles[0], 64, 32, ddribbleFront }, back = { &hw.tiles[1], 64, 32, ddribbleBack };
	const uint8_t (*const r)[8] = board.registers;
	smallLayer(p, NULL, &back, r[1][SCROLL_RIGHT] | (r[1][SCROLL_HOW] & 1) << 8, r[1][SCROLL_DOWN]);
	spritesDraw(p, &(struct Sprites) { .chip = 0, .count = 25, .halves = NO_HALVES, .high = true }, objects(0));
	spritesDraw(p, &(struct Sprites) { .chip = 1, .count = 64, .halves = NO_HALVES, .high = true }, objects(1));
	smallLayer(p, NULL, &front, r[0][SCROLL_RIGHT] | (r[0][SCROLL_HOW] & 1) << 8, r[0][SCROLL_DOWN]);
}

static const struct SmallChip ddribbleChips[] = {
	{ .kind = SMALL_S_OPN, .hertz = SOUND_HERTZ, .gain = 0.25, .music = 0.25, .in = ddribblePortsIn, .out = ddribblePortsOut,
		.ohms = 1000.0 * 3200 / 4200, .farads = { 150e-9 } },
	{ .kind = SMALL_S_VLM, .hertz = SOUND_HERTZ, .gain = 1.0, .rom = "vlm" }, { .kind = SMALL_S_END },
};

// --- finalizr: a KONAMI-1, and an 8049 or an 8749 whose first port is a DAC ---

enum { FINALIZR_P1, FINALIZR_P2, FINALIZR_SYSTEM, FINALIZR_DSW1, FINALIZR_DSW2, FINALIZR_DSW3 };
enum { FINALIZR_SN, FINALIZR_DAC };
enum { FINALIZR_LIST = 0x200, NOT_BLANK = 0x80 };

static uint8_t finalizrRead(uint16_t at) {
	switch (at) {
	case 0x0800: return smallPort(FINALIZR_DSW3);
	case 0x0808: return smallPort(FINALIZR_DSW2);
	case 0x0810: return smallPort(FINALIZR_SYSTEM) & ~(smallLine() >= BLANK || smallLine() < FIRST ? NOT_BLANK : 0);
	case 0x0811: return smallPort(FINALIZR_P1);
	case 0x0812: return smallPort(FINALIZR_P2);
	case 0x0813: return smallPort(FINALIZR_DSW1);
	default: return 0;
	}
}

static void finalizrWrite(uint16_t at, uint8_t data) {
	if (at <= LINES) {
		board.registers[0][at] = data;
		turned();
		return;
	}
	switch (at) {
	case 0x0818:
		smallWatchdog();
		break;
	case 0x081A:
		smallSoundWrite(FINALIZR_SN, 0, data);
		break;
	case 0x081C:
		smallTo(SECOND);
		smallIrq(SECOND, true);
		break;
	case 0x081D:
		latch(data);
		break;
	default: break;
	}
}

static uint8_t finalizrLatchRead(uint16_t at) {
	(void) at;
	return small.registers[LATCH];
}

static uint8_t finalizrIn(uint16_t port) {
	return port == SMALL_T0 || port == SMALL_T1 ? 0 : 0xFF;
}

static uint8_t finalizrbIn(uint16_t port) {  // the clock that it gives out at T0 comes back at T1, as a 48th of its crystal's (MAME)
	enum { CYCLE = 15, HALF = 24 };
	return port == SMALL_T1 ? (uint8_t) (small.mcs.clock * CYCLE / HALF & 1) : finalizrIn(port);
}

static void finalizrOut(uint16_t port, uint8_t data) {
	if (port == SMALL_P1) {
		smallSoundWrite(FINALIZR_DAC, 0, data);
	} else if (port == SMALL_P2 && !(data & 0x80)) {
		smallIrq(SECOND, false);
	}
}

static bool finalizrLoad(void) {
	static const struct ArcWire wires = { 4, { 2200, 1000, 470, 220 }, 470, 0 };
	const uint8_t* const from = prom(0x240);
	uint8_t level[1][256];
	if (!from || !smallTiles8(&hw.tiles[0], "gfx1", 0, 0) || !spritesLoad(0, "gfx1", 0, 0)) {
		return false;
	}
	arcWires(&wires, 1, level);
	for (unsigned i = 0; i < 0x20; i++) {
		unsigned const green = from[i] >> 4;
		uint32_t const g = level[0][(green & 9) | (green >> 1 & 2) | (green << 1 & 4)];  // (two of its lines are crossed)
		smallHw.colors[i] = (uint32_t) level[0][from[i] & 15] << 16 | g << 8 | level[0][from[i + 0x20] & 15];
	}
	pensProm(hw.tilePens, from + 0x40, 0x10, false);
	pensProm(hw.spritePens[0], from + 0x140, 0, true);
	commonLoad();
	smallMap(MAIN, 0x2000, 0x2FFF, video(0), video(0));
	smallMap(MAIN, 0x3000, 0x3FFF, objects(0), objects(0));
	arcWork = (struct ArcWork) { objects(0), 0x1000, 0x3000 };
	return programsMap(MAIN, 0x4000, 0x4000);
}

static bool finalizrbLoad(void) {
	hw.clocked = true;
	return finalizrLoad();
}

static void finalizrLine(unsigned n) {
	uint8_t const how = board.registers[0][LINES];
	if (n == BLANK && (how & 2)) {
		smallIrqOnce(MAIN);
	} else if (n % 32 == 0 && (how & 1)) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
}

static struct ArcCell finalizrCell(unsigned at, unsigned bank) {
	const uint8_t* const map = video(0) + at;
	uint8_t const how = map[0];
	return (struct ArcCell) { map[0x400] | (how & 0xC0u) << 2 | bank << 10, hw.tilePens[how & 15], how & 0x10, how & 0x20 };
}

static struct ArcCell finalizrBack(unsigned column, unsigned row) {
	return finalizrCell(row * 32 + column, board.registers[0][TILE_BANK] & 3);
}

static struct ArcCell finalizrText(unsigned column, unsigned row) {
	return finalizrCell(0x800 + row * 32 + column, 0);
}

static void finalizrShow(struct KonamiPicture* p) {
	const struct SmallLayer back = { &hw.tiles[0], 32, 32, finalizrBack }, text = { &hw.tiles[0], 32, 32, finalizrText };
	const uint8_t* const r = board.registers[0];
	struct KonamiClip side = konamiClip(p);
	side.right = SIDE;
	smallLayer(p, NULL, &back, r[SCROLL_RIGHT] - SIDE, 0);
	spritesDraw(p, &(struct Sprites) { .chip = 0, .count = FINALIZR_LIST / SPRITE_BYTES, .right = SIDE + 1, .halves = HALVES },
		objects(0) + (r[TILE_BANK] & 8 ? LIST : 0));
	smallLayer(p, &side, &text, 0, 0);
}

static const struct SmallChip finalizrChips[] = {
	{ .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 0.75 }, { .kind = SMALL_S_DAC, .hertz = MAIN_HERTZ, .gain = 0.325 }, { .kind = SMALL_S_END },
};

// --- ironhors: a Z80 with a YM2203, whose port works the filters behind its PSG, and eight sets of colors ---
// farwest, a bootleg of it, has its program changed for a board without the 005885: the sprites have four bytes in two places. What else that board has
// is read from the program. (MAME's guesses for it make so many interrupts that it doesn't come further than its first test picture.) Every blank asks
// for a FIRQ, which a write to 0900 takes back; the program goes on at every second. An NMI comes with every row of tiles, whose place the program then
// writes to 1800; what it reads at 0B03 tells it where the rows begin. A command for the sound asks for that side's interrupt by itself.

enum { IRONHORS_P1, IRONHORS_P2, IRONHORS_SYSTEM, IRONHORS_DSW1, IRONHORS_DSW2, IRONHORS_DSW3 };
enum { IRONHORS_LIST = 0x100, NMI_LINES = 64 };
enum { FARWEST_SCROLLS = 0x01DB, FARWEST_CHARS = 0x1A01, FARWEST_LEFT = 0xC1, FARWEST_MORE = 0x200, FARWEST_ENTRY = 4 };

static void ironhorsBoard(uint16_t at, uint8_t data) {  // what is in both programs' memory
	switch (at) {
	case 0x0800:
		latch(data);
		break;
	case 0x0900:
		smallTo(SECOND);
		smallIrqOnce(SECOND);
		break;
	case 0x0B00:  // (Register 4 turns the picture elsewhere; this board has a line of its own for it.)
		board.registers[0][LINES] = ~data & 8;
		turned();
		break;
	default: break;
	}
}

static uint8_t ironhorsRead(uint16_t at) {
	if (at < 0xE0) {
		return at == LINES ? small.registers[ENABLES] : at < 8 ? board.registers[0][at] : at >= 0x20 && at < 0x40 ? board.scrolls[0][at - 0x20]
			: small.ram[OWN + at];
	}
	switch (at) {
	case 0x0900: return smallPort(IRONHORS_DSW3);
	case 0x0A00: return smallPort(IRONHORS_DSW2);
	case 0x0B00: return smallPort(IRONHORS_DSW1);
	case 0x0B01: return smallPort(IRONHORS_P2);
	case 0x0B02: return smallPort(IRONHORS_P1);
	case 0x0B03: return smallPort(IRONHORS_SYSTEM);
	default: return 0;
	}
}

static void ironhorsWrite(uint16_t at, uint8_t data) {
	if (at < 8) {
		*(at == LINES ? &small.registers[ENABLES] : &board.registers[0][at]) = data;
	} else if (at < 0xE0) {
		*(at >= 0x20 && at < 0x40 ? &board.scrolls[0][at - 0x20] : &small.ram[OWN + at]) = data;
	} else if (at == 0x0A00) {
		small.registers[COLOR_BANK] = data & 7;
	} else {
		ironhorsBoard(at, data);
	}
}

static uint8_t ironhorsSoundRead(uint16_t at) {
	return at == 0x8000 ? small.registers[LATCH] : 0;
}

static uint8_t ironhorsSoundIn(uint16_t port) {
	return (port & 0xFE) == 0 ? smallSoundRead(0, port & 1) : 0;
}

static void ironhorsSoundOut(uint16_t port, uint8_t data) {
	if ((port & 0xFE) == 0) {
		smallSoundWrite(0, port & 1, data);
	}
}

static void ironhorsPorts(unsigned port, uint8_t data) {
	if (!port) {
		smallSoundNode(NODE_11, data >> 2 & 1);
		smallSoundNode(NODE_12, data >> 1 & 1);
		smallSoundNode(NODE_13, data & 1);
	}
}

static void ironhorsPens(const uint8_t* from) {
	static const struct ArcWire wires = { 4, { 2000, 1000, 470, 220 }, 1000, 0 };
	uint8_t level[1][256];
	arcWires(&wires, 1, level);
	for (unsigned i = 0; i < 0x100; i++) {
		smallHw.colors[i] = (uint32_t) level[0][from[i] & 15] << 16 | (uint32_t) level[0][from[i + 0x100] & 15] << 8 | level[0][from[i + 0x200] & 15];
	}
	for (unsigned bank = 0; bank < 8; bank++) {
		pensProm(hw.tilePens + bank * 16, from + 0x300, bank << 5 | 0x10, false);
		pensProm(hw.spritePens[0] + bank * 16, from + 0x400, bank << 5, true);
	}
}

static bool ironhorsLoad(void) {
	const uint8_t* const from = prom(0x500);
	if (!from || !smallTiles8(&hw.tiles[0], "gfx", 0, 0) || !spritesLoad(0, "gfx", 0, 0)) {
		return false;
	}
	ironhorsPens(from);
	commonLoad();
	smallMap(MAIN, 0x2000, 0x2FFF, video(0), video(0));
	smallMap(MAIN, 0x3000, 0x3FFF, objects(0), objects(0));
	arcWork = (struct ArcWork) { objects(0), 0x1000, 0x3000 };
	smallMap(SECOND, 0x0000, 0x3FFF, smallRom(SECOND, 0, 0x4000), NULL);
	smallMap(SECOND, 0x4000, 0x43FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return programsMap(MAIN, 0x4000, 0x4000) && smallRom(SECOND, 0, 0x4000);
}

static void ironhorsLine(unsigned n) {
	uint8_t const how = small.registers[ENABLES];
	if (n == BLANK && !board.odd) {
		if (how & 4) {
			smallFirqOnce(MAIN);
		}
	} else if ((n + 16) % NMI_LINES == 0 && (how & 1)) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
	board.odd ^= n == BLANK;
}

static struct ArcCell ironhorsCell(unsigned column, unsigned row) {
	const uint8_t* const map = video(0) + row * 32 + column;
	uint8_t const how = map[0];
	unsigned const number = map[0x400] + ((how & 0x40u) << 2) + ((how & 0x20u) << 4) + ((board.registers[0][TILE_BANK] & 3u) << 10);
	bool const flips = !hw.other;
	return (struct ArcCell) { number, hw.tilePens[small.registers[COLOR_BANK] * 16 + (how & 15)], flips && (how & 0x10), flips && (how & 0x20) };
}

static void ironhorsBack(struct KonamiPicture* p, const uint8_t* scrolls) {
	const struct SmallLayer map = { &hw.tiles[0], 32, 32, ironhorsCell };
	int16_t own[32];
	for (unsigned i = 0; i < 32; i++) {
		own[i] = scrolls[i];
	}
	smallLayerRows(p, NULL, &map, own, 0);
}

static void ironhorsShow(struct KonamiPicture* p) {
	ironhorsBack(p, board.scrolls[0]);
	const uint8_t* const list = objects(0) + (board.registers[0][TILE_BANK] & 8 ? LIST : 0);
	for (unsigned at = 0; at + SPRITE_BYTES <= IRONHORS_LIST; at += SPRITE_BYTES) {
		uint8_t sprite[SPRITE_BYTES];
		memcpy(sprite, list + at, sizeof(sprite));
		sprite[4] &= 0x6C;  // (MAME looks at none of the others)
		if (arcMameLike && !(sprite[4] & 0x0C)) {
			sprite[1] &= (uint8_t) ~2u;  // (nor does it have the second half of the 1,024 large ones)
		}
		spriteDraw(p, &(struct Sprites) { .chip = 0, .halves = HALVES }, sprite);
	}
}

// Its coins and starts are on other lines, which the program puts in ironhors' order, and one is low from the blank to the end of the first row.
static uint8_t farwestSystem(void) {
	enum { UNUSED = 0x0E };
	uint8_t const port = smallPort(IRONHORS_SYSTEM);
	unsigned const line = smallLine();
	return (uint8_t) ((port & 3) << 6 | (port & 8) << 2 | (port & 0x10) | UNUSED | (line >= TILE && line < BLANK));
}

static uint8_t farwestRead(uint16_t at) {
	if (at >= 0x1A00 && at < 0x1A02) {
		return at & 1 ? board.registers[0][TILE_BANK] : small.registers[ENABLES];
	}
	switch (at) {
	case 0x0A00: case 0x0B01: return smallPort(IRONHORS_DSW2);
	case 0x0B00: return smallPort(IRONHORS_DSW1);
	case 0x0B02: return smallPort(IRONHORS_P1);
	case 0x0B03: return arcMameLike ? smallPort(IRONHORS_SYSTEM) : farwestSystem();
	default: break;
	}
	bool const ram = at < 0x03 || (at >= 0x05 && at < 0x20) || (at >= 0x40 && at < 0x100);
	return ram ? small.ram[OWN + at] : at < 0x1C00 ? smallHw.rom[MAIN][at] : 0;
}

static void farwestWrite(uint16_t at, uint8_t data) {
	if (at < 0x100) {
		small.ram[OWN + at] = data;
	} else if (at == 0x0800 && !arcMameLike) {
		latch(data);
		smallTo(SECOND);
		smallIrq(SECOND, true);
	} else if (at == 0x0900 && !arcMameLike) {
		smallFirq(MAIN, false);
	} else if (at == 0x1800 && !arcMameLike) {
		board.scrolls[0][smallLine() / TILE % 32] = (uint8_t) (data - FARWEST_LEFT);
	} else if (at == 0x1800) {
		ironhorsBoard(0x0900, data);
	} else if (at == 0x1A00) {
		small.registers[ENABLES] = data;
	} else if (at == FARWEST_CHARS) {
		board.registers[0][TILE_BANK] = data;
	} else if (at == 0x1A02) {
		small.registers[COLOR_BANK] = data & 7;
	} else {
		ironhorsBoard(at, data);
	}
}

static uint8_t farwestSoundRead(uint16_t at) {
	if (at == 0xC000 && !arcMameLike) {               // (the command itself comes by the YM2203's port)
		smallIrq(SECOND, false);
	}
	return (at & 0xFFFE) == 0x8000 ? smallSoundRead(0, at & 1) : 0;
}

static void farwestSoundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0x8000) {
		smallSoundWrite(0, at & 1, data);
	}
}

static uint8_t farwestPorts(unsigned port) {
	return port && hw.other ? small.registers[LATCH] : 0;
}

static bool farwestLoad(void) {
	const uint8_t* const from = prom(0x500);
	const struct ArcMemory* const tiles = arcMemory("tiles");
	const struct ArcMemory* const sprites = arcMemory("sprites");
	static const uint8_t pairs[TILE] = { 25, 24, 1, 0, 9, 8, 17, 16 };
	struct ArcLayout tile = { .width = TILE, .height = TILE, .planes = 4, .count = 0x800, .step = 256, .plane = { 0, 2, 4, 6 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 4, .count = 0x200, .step = 256, .plane = { 0, 0x20000, 0x40000, 0x60000 } };
	struct ArcLayout half = { .width = TILE, .height = TILE, .planes = 4, .count = 0x800, .step = 64, .plane = { 0, 0x20000, 0x40000, 0x60000 } };
	if (!arcMameLike) {                               // (compared with ironhors' sprites, the last ROM has the highest bit of a dot's number)
		static const uint32_t planes[] = { 0x60000, 0x40000, 0x20000, 0 };
		memcpy(sprite.plane, planes, sizeof(planes));
		memcpy(half.plane, planes, sizeof(planes));
	}
	for (unsigned i = 0; i < 16; i++) {
		sprite.x[i] = i % 8 + i / 8 * 128, sprite.y[i] = 8 * i;
		if (i < TILE) {
			tile.x[i] = pairs[i], tile.y[i] = 32 * i, half.x[i] = i, half.y[i] = 8 * i;
		}
	}
	if (!from || !tiles || !sprites || !arcTilesLoad(&hw.tiles[0], tiles, &tile) || !arcTilesLoad(&hw.sprites[0], sprites, &sprite)
			|| !arcTilesLoad(&hw.halves[0], sprites, &half)) {
		return false;
	}
	ironhorsPens(from);
	if (!arcMameLike) {
		// The sprites' numbers get to their color PROM turned over: its entries for a dot's highest number are those of the dots that are nothing, and the
		// colors that they give lie the other way round, too.
		uint8_t lookup[0x100];
		for (unsigned i = 0; i < sizeof(lookup); i++) {
			lookup[i] = from[0x400 + (i ^ 0xFF)];
		}
		for (unsigned bank = 0; bank < 8; bank++) {
			pensProm(hw.spritePens[0] + bank * 16, lookup, bank << 5, true);
		}
	}
	hw.other = true;
	commonLoad();
	smallMap(MAIN, 0x1C00, arcMameLike ? 0x1EFF : 0x1FFF, objects(1), objects(1));  // (MAME has half of the list)
	smallMap(MAIN, 0x2000, 0x2FFF, video(0), video(0));
	smallMap(MAIN, 0x3000, 0x3FFF, objects(0), objects(0));
	arcWork = (struct ArcWork) { objects(0), 0x1000, 0x3000 };
	smallMap(SECOND, 0x0000, 0x3FFF, smallRom(SECOND, 0, 0x4000), NULL);
	smallMap(SECOND, 0x4000, 0x43FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return programsMap(MAIN, 0x4000, 0x4000) && smallRom(SECOND, 0, 0x4000);
}

static void farwestLine(unsigned n) {
	uint8_t const how = small.registers[ENABLES];
	if (!arcMameLike && n == BLANK) {
		smallFirq(MAIN, true);
	}
	if (arcMameLike && n & 1 && how & 4) {
		smallFirqOnce(MAIN);
	} else if (n % (arcMameLike ? 2 : TILE) == 0 && how & 1) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
}

static void farwestShow(struct KonamiPicture* p) {
	const uint8_t* const list = objects(1);
	unsigned const count = (arcMameLike ? IRONHORS_LIST : FARWEST_MORE) / FARWEST_ENTRY;
	ironhorsBack(p, arcMameLike ? objects(0) + FARWEST_SCROLLS : board.scrolls[0]);
	for (unsigned i = 0; i < count; i++) {
		const uint8_t* const s = list + FARWEST_ENTRY * (arcMameLike ? i : count - 1 - i);  // (the program turns ironhors' order round)
		uint8_t const number = arcMameLike ? s[FARWEST_MORE] : (uint8_t) ((s[FARWEST_MORE] & 0xF0) | (s[3] & 3) << 2 | s[3] >> 7);
		uint8_t const sprite[SPRITE_BYTES] = { s[0], number, (uint8_t) (240 - s[1]), s[2], s[3] & 0x6C };
		spriteDraw(p, &(struct Sprites) { .chip = 0, .halves = HALVES }, sprite);
	}
}

// The board's mixer: the PSG's outputs with a capacitor each that its port A switches on, and the FM
static const discrete_mixer_desc ironhors_mixer_desc = {
	DISC_MIXER_IS_RESISTOR, { RES_K(2.2), RES_K(2.2), RES_K(2.2) }, { 0 }, { 0 }, 0, RES_K(1), 0, 0, 0, 1
};
static const discrete_mixer_desc ironhors_mixer_desc_final = {
	DISC_MIXER_IS_RESISTOR, { RES_K(0.5), RES_K(1) }, { 0 }, { CAP_U(4.7), CAP_U(4.7) }, 0, RES_K(1), 0, 0, 0, 1
};
DISCRETE_SOUND_START(ironhorsMixer)
	DISCRETE_INPUTX_STREAM(NODE_01, 0, 5.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_02, 1, 5.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_03, 2, 5.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_04, 3, 1.0, 0)

	DISCRETE_INPUT_DATA(NODE_11)
	DISCRETE_INPUT_DATA(NODE_12)
	DISCRETE_INPUT_DATA(NODE_13)

	DISCRETE_RCFILTER_SW(NODE_21, 1, NODE_01, NODE_11, 1000, CAP_U(0.22), 0, 0, 0)
	DISCRETE_RCFILTER_SW(NODE_22, 1, NODE_02, NODE_12, 1000, CAP_U(0.22), 0, 0, 0)
	DISCRETE_RCFILTER_SW(NODE_23, 1, NODE_03, NODE_13, 1000, CAP_U(0.22), 0, 0, 0)

	DISCRETE_MIXER3(NODE_30, 1, NODE_21, NODE_22, NODE_23, &ironhors_mixer_desc)

	DISCRETE_RCFILTER(NODE_31, NODE_04, RES_K(1), CAP_N(33))
	DISCRETE_MIXER2(NODE_33, 1, NODE_30, NODE_31, &ironhors_mixer_desc_final)

	DISCRETE_OUTPUT(NODE_33, 5.0)
DISCRETE_SOUND_END

static const struct SmallCircuit ironhorsCircuit = { ironhorsMixer, 1.0, false };
static const struct SmallChip ironhorsChips[] = {
	{ .kind = SMALL_S_OPN, .hertz = 2 * MAIN_HERTZ, .gain = 1.0, .music = 1.0, .out = ironhorsPorts, .in = farwestPorts, .stream = 1 },
	{ .kind = SMALL_S_END },
};

// --- The machines ---

#define MACHINE .hertz = SMALL_HERTZ_18, .first = FIRST, .seen = 224, .ram = RAM_ALL, .unload = unload, .power = power, .reset = reset, .loaded = turned
#define IRONHORS MACHINE, .left = 8, .width = 240, .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = ironhorsChips, \
	.circuit = &ironhorsCircuit

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "jackal", .left = 8, .width = 240, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", jackalRead, jackalWrite, NULL, NULL, false },
			{ SMALL_6809, MAIN_HERTZ, "slave", jackalSecondRead, jackalSecondWrite, NULL, NULL, false } },
		.ports = { "IN0", "IN1", "IN2", "DSW1", "DSW2", "DIAL0", "DIAL1" }, .chips = jackalChips,
		.load = jackalLoad, .map = jackalMap, .line = jackalLine, .colors = jackalColors, .show = jackalShow },
	{ MACHINE, .name = "ddribble", .width = 256, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", NULL, ddribbleWrite, NULL, NULL, false },
			{ SMALL_6809, MAIN_HERTZ, "subcpu", ddribbleSecondRead, ddribbleSecondWrite, NULL, NULL, false },
			{ SMALL_6809, MAIN_HERTZ, "audiocpu", ddribbleThirdRead, ddribbleThirdWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = ddribbleChips,
		.load = ddribbleLoad, .map = ddribbleMap, .line = ddribbleLine, .colors = ddribbleColors, .show = ddribbleShow },
	{ MACHINE, .name = "finalizr", .width = 288,
		.cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", finalizrRead, finalizrWrite, NULL, NULL, false },
			{ SMALL_8039, 6144000, "audiocpu", finalizrLatchRead, NULL, finalizrIn, finalizrOut, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = finalizrChips,
		.load = finalizrLoad, .line = finalizrLine, .show = finalizrShow },
	{ MACHINE, .name = "finalizrb", .width = 288,
		.cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", finalizrRead, finalizrWrite, NULL, NULL, false },
			{ SMALL_8039, 9216000, "audiocpu", finalizrLatchRead, NULL, finalizrbIn, finalizrOut, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = finalizrChips,
		.load = finalizrbLoad, .line = finalizrLine, .show = finalizrShow },
	{ IRONHORS, .name = "ironhors",
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", ironhorsRead, ironhorsWrite, NULL, NULL, false },
			{ SMALL_Z80, 2 * MAIN_HERTZ, "soundcpu", ironhorsSoundRead, NULL, ironhorsSoundIn, ironhorsSoundOut, false } },
		.load = ironhorsLoad, .line = ironhorsLine, .show = ironhorsShow },
	{ IRONHORS, .name = "farwest",
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", farwestRead, farwestWrite, NULL, NULL, false },
			{ SMALL_Z80, 2 * MAIN_HERTZ, "soundcpu", farwestSoundRead, farwestSoundWrite, NULL, NULL, false } },
		.load = farwestLoad, .line = farwestLine, .show = farwestShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard k5885Board = { "Konami 005885", load, smallUnload, smallPower, smallFrame, smallMode };
