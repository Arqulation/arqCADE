/* Copyright (c) Ernesto Corvi, Nicola Salmoria, David Haywood, Pierpaolo Prazzoli, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/jailbrek.cpp, gberet.cpp, scotrsht.cpp and k005849.cpp (BSD-3-Clause). */

#include "k5849.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// All of it comes from 18.432 MHz, dots of 6.144 MHz too. The 005849 has a map of 64 x 32 tiles, whose rows or columns move each by itself, and 48
// sprites of 16 x 16 dots; two bytes to a tile, and four to a sprite. It asks for up to three kinds of interrupts.
enum { MAIN_HERTZ = 1536000, SPEECH_HERTZ = 3579545, BLANK = 240, ROWS = 32 };
enum { MAIN, SECOND };                                // processors
enum { P1, P2, SYSTEM, DSW1, DSW2, DSW3 };            // ports
enum { BANK, LATCH, COLOR_BANK };                     // small.registers
enum { HOW = 0x0000, NUMBERS = 0x0800, SPRITES = 0x1000, SOUND_RAM = 0x2000, OTHER_RAM = 0x2000, RAM_ALL = 0x2400 };  // small.ram
enum { ROLL_HOW = 2, TILE_BANK = 3, LINES = 4, REGISTERS = 8 };  // the chip's registers, of which 0 and 1 are always 0
enum { ASKS_NMI = 1, ASKS_IRQ = 2, ASKS_FIRQ = 4, TURNS = 8 };   // LINES
enum { SPRITE_LIST = 0xC0, SETS = 128 };

static struct {
	uint8_t registers[REGISTERS];
	uint8_t scrolls[2 * ROWS];                        // then the upper bits
	uint64_t phase;                                   // of gberetb's clock for NMIs
	uint8_t lines;                                    // that ask
	uint8_t odd;                                      // every second blank
	uint8_t spare[6];
} board;
static struct {
	struct ArcTiles tiles, sprites;
	uint16_t tilePens[SETS][16], frontPens[SETS][16], spritePens[SETS][16];
	bool front;                                       // tiles go before the sprites, but for those that say otherwise
} hw;

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static void turned(void) {
	smallHw.turnX = smallHw.turnY = board.registers[LINES] >> 3 & 1;
}

static void reset(void) {
	memset(board.registers, 0, sizeof(board.registers));
	board.lines = 0;
	turned();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

// --- The 005849 ---

static void linesSet(uint8_t lines) {
	bool const z80 = smallHw.machine->cpus[MAIN].kind == SMALL_Z80;  // whose board has both of them on one line
	board.lines = lines;
	smallNmi(MAIN, lines & ASKS_NMI);
	smallIrq(MAIN, lines & (z80 ? ASKS_IRQ | ASKS_FIRQ : ASKS_IRQ));
}

static void chipWrite(uint16_t at, uint8_t data) {
	if (at < 2 * ROWS) {
		board.scrolls[at] = data;
	} else if (at < 2 * ROWS + REGISTERS) {
		board.registers[at & 7] = data;
		if ((at & 7) == LINES) {
			linesSet(board.lines & data);  // (one that is switched off no longer asks)
			turned();
		}
	}
}

static void chipLine(unsigned n) {
	uint8_t const how = board.registers[LINES];
	uint8_t asks = n % 32 == 16 ? ASKS_NMI : 0;
	if (n == BLANK) {
		asks |= ASKS_IRQ | (board.odd ? ASKS_FIRQ : 0);
		board.odd ^= 1;
	}
	if (how & asks) {
		linesSet(board.lines | (how & asks));
	}
}

static int16_t scrollOf(unsigned n) {
	return (int16_t) (board.scrolls[n] | (board.scrolls[n + ROWS] & 1) << 8);
}

static const uint8_t* mapOf(unsigned column, unsigned row) {
	return small.ram + HOW + row * 64 + column;
}

static bool chipLoad(const char* tiles, const char* sprites) {
	arcStatePart(&board, sizeof(board), NULL);
	arcWatched[0] = (struct ArcWork) { small.ram + HOW, 0x800, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + NUMBERS, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + SPRITES, 0x1000, 0 };
	arcWatched[3] = (struct ArcWork) { board.scrolls, sizeof(board.scrolls), 0 };
	return smallTiles8(&hw.tiles, tiles, 0, 0) && smallTiles16(&hw.sprites, sprites, 0, 0);
}

// The colors of dots out of a PROM; those for which it has a 0 aren't there in sprites, nor in tiles before them.
static void pensLoad(unsigned bank, const uint8_t* tiles, unsigned firstTile, const uint8_t* sprites, unsigned firstSprite) {
	for (unsigned i = 0; i < 256; i++) {
		unsigned const set = bank * 16 + i / 16, dot = i % 16, a = tiles[i] & 15, b = sprites[i] & 15;
		hw.tilePens[set][dot] = (uint16_t) (firstTile | a);
		hw.frontPens[set][dot] = a ? (uint16_t) (firstTile | a) : ARC_CLEAR;
		hw.spritePens[set][dot] = b ? (uint16_t) (firstSprite | b) : ARC_CLEAR;
	}
}

static const uint8_t* prom(size_t size) {
	const struct ArcMemory* const m = arcMemory("proms");
	return m && m->size >= size ? m->data : NULL;
}

static void spritesDraw(struct KonamiPicture* p, const uint8_t* list, unsigned size) {
	for (unsigned at = 0; at < size; at += 4) {
		uint8_t const how = list[at + 1];
		if (!hw.front || list[at + 3]) {
			smallSprite(p, &hw.sprites, list[at] + ((how & 0x40u) << 2), hw.spritePens[small.registers[COLOR_BANK] * 16 + (how & 15)], how & 0x10,
				how & 0x20, list[at + 2] - (how & 0x80 ? 256 : 0), list[at + 3]);
		}
	}
}

// --- jailbrek: a KONAMI-1, an SN76489A and a VLM5030 ---

enum { JAILBREK_SN, JAILBREK_VLM };

static uint8_t jailbrekRead(uint16_t at) {
	if (at >= 0x2000 && at < 0x2000 + 2 * ROWS) {
		return board.scrolls[at & 0x3F];
	}
	switch (at) {
	case 0x3100: return smallPort(DSW2);
	case 0x3200: return smallPort(DSW3);
	case 0x3300: return smallPort(SYSTEM);
	case 0x3301: return smallPort(P1);
	case 0x3302: return smallPort(P2);
	case 0x3303: return smallPort(DSW1);
	case 0x6000: return smallSoundRead(JAILBREK_VLM, 0);
	default: return 0;
	}
}

static void jailbrekWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFF00) == 0x2000) {
		chipWrite(at & 0xFF, data);
		return;
	}
	switch (at) {
	case 0x3100:
		smallSoundWrite(JAILBREK_SN, 0, data);
		break;
	case 0x3300:
		smallWatchdog();
		break;
	case 0x4000:
		smallSoundWrite(JAILBREK_VLM, 1, data >> 1 & 1);
		smallSoundWrite(JAILBREK_VLM, 2, data >> 2 & 1);
		break;
	case 0x5000:
		smallSoundWrite(JAILBREK_VLM, 0, data);
		break;
	default: break;
	}
}

static bool motorolaMap(uint32_t from) {
	const uint8_t* const rom = smallRom(MAIN, from, 0x10000 - from);
	smallMap(MAIN, 0x0000, 0x1FFF, small.ram, small.ram);
	smallMap(MAIN, from, 0xFFFF, rom, NULL);
	return rom != NULL;
}

static bool jailbrekLoad(void) {
	const uint8_t* const from = prom(0x240);
	if (!from || !chipLoad("tiles", "sprites")) {
		return false;
	}
	for (unsigned i = 0; i < 0x20; i++) {
		smallHw.colors[i] = (from[i] & 15u) * 0x110000 | (uint32_t) (from[i] >> 4) * 0x1100 | (from[i + 0x20] & 15u) * 0x11;
	}
	pensLoad(0, from + 0x40, 0x10, from + 0x140, 0);
	return motorolaMap(0x8000);
}

static struct ArcCell jailbrekCell(unsigned column, unsigned row) {
	const uint8_t* const map = mapOf(column, row);
	return (struct ArcCell) { map[NUMBERS] + ((map[0] & 0xC0u) << 2), hw.tilePens[map[0] & 15], false, false };
}

static void jailbrekShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, 64, ROWS, jailbrekCell };
	bool const columns = board.registers[ROLL_HOW] & 4;
	int16_t own[64];
	for (unsigned i = 0; i < 64; i++) {  // (MAME has its columns 16 dots wide here, but not on scotrsht, which has the same chip)
		own[i] = scrollOf((columns && arcMameLike ? i / 2 : i) % ROWS);
	}
	if (columns) {
		smallLayerColumns(p, NULL, &map, 0, own);
	} else {
		smallLayerRows(p, NULL, &map, own, 0);
	}
	spritesDraw(p, small.ram + SPRITES, SPRITE_LIST);
}

static const struct SmallChip jailbrekChips[] = {
	{ .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 1.0 },
	{ .kind = SMALL_S_VLM, .hertz = SPEECH_HERTZ, .gain = 1.0, .rom = "vlm", .most = 0x2000 }, { .kind = SMALL_S_END },
};

// --- gberet: a Z80 and an SN76489A; mrgoemon has more of a program, in banks ---
// gberetb, a bootleg of it, has other sprites, only a scroll for all rows of the middle, and its color PROMs in another way.

enum { GBERETB_SPRITES = 0x100, GBERETB_NMI = 0x8000, GBERETB_CRYSTAL = 20000000 };
enum { EXTRA = 0xC000, EXTRA_BANK = 0x800 };

static uint8_t gberetRead(uint16_t at) {
	if (at >= 0xE000 && at < 0xE000 + 2 * ROWS) {
		return board.scrolls[at & 0x3F];
	}
	switch (at) {
	case 0xF200: return smallPort(DSW2);
	case 0xF400: return smallPort(DSW3);
	case 0xF600: return smallPort(DSW1);
	case 0xF601: return smallPort(P2);
	case 0xF602: return smallPort(P1);
	case 0xF603: return smallPort(SYSTEM);
	default: return 0;
	}
}

static void gberetMap(void) {
	smallMap(MAIN, 0xF800, 0xFFFF, smallRom(MAIN, EXTRA + small.registers[BANK] * EXTRA_BANK, EXTRA_BANK), NULL);
}

static void gberetWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFF00) == 0xE000) {
		chipWrite(at & 0xFF, data);
		return;
	}
	switch (at) {
	case 0xF000:
		small.registers[BANK] = data >> 5;
		gberetMap();
		break;
	case 0xF200:
		small.registers[LATCH] = data;
		break;
	case 0xF400:
		smallSoundWrite(0, 0, small.registers[LATCH]);
		break;
	case 0xF600:
		smallWatchdog();
		break;
	default: break;
	}
}

static void gberetColors(const uint8_t* from) {
	smallColorsRound(from, 0x20, false);
	pensLoad(0, from + 0x20, 0x10, from + 0x120, 0);
}

static bool gberetLoad(void) {
	const uint8_t* const from = prom(0x220);
	const uint8_t* const rom = smallRom(MAIN, 0, 0xC000);
	if (!from || !rom || !chipLoad("tiles", "sprites")) {
		return false;
	}
	gberetColors(from);
	hw.front = true;
	smallMap(MAIN, 0x0000, 0xBFFF, rom, NULL);
	smallMap(MAIN, 0xC000, 0xDFFF, small.ram, small.ram);
	arcWork = (struct ArcWork) { small.ram, 0x2000, 0xC000 };
	return true;
}

static struct ArcCell gberetCell(unsigned column, unsigned row) {
	const uint8_t* const map = mapOf(column, row);
	return (struct ArcCell) { map[NUMBERS] + ((map[0] & 0x40u) << 2), hw.tilePens[map[0] & 15], map[0] & 0x10, map[0] & 0x20 };
}

static struct ArcCell gberetFront(unsigned column, unsigned row) {
	struct ArcCell cell = gberetCell(column, row);
	uint8_t const how = *mapOf(column, row);
	cell.pens = how & 0x80 ? smallNothing : hw.frontPens[how & 15];
	return cell;
}

static void gberetDraw(struct KonamiPicture* p, const uint8_t* list, unsigned size, const int16_t* scrolls) {
	const struct SmallLayer back = { &hw.tiles, 64, ROWS, gberetCell }, front = { &hw.tiles, 64, ROWS, gberetFront };
	smallLayerRows(p, NULL, &back, scrolls, 0);
	spritesDraw(p, list, size);
	smallLayerRows(p, NULL, &front, scrolls, 0);
}

static void gberetShow(struct KonamiPicture* p) {
	int16_t own[ROWS];
	for (unsigned i = 0; i < ROWS; i++) {
		own[i] = scrollOf(i);
	}
	gberetDraw(p, small.ram + SPRITES + (board.registers[TILE_BANK] & 8 ? 0 : 0x100), SPRITE_LIST, own);
}

static uint8_t gberetbRead(uint16_t at) {
	switch (at) {
	case 0xF200: return smallPort(DSW2);
	case 0xF600: return smallPort(P2);
	case 0xF601: return smallPort(DSW1);
	case 0xF602: return smallPort(P1);
	case 0xF603: return smallPort(SYSTEM);
	case 0xF800:
		smallIrq(MAIN, false);
		return 0xFF;
	default: return at >= 0xE000 && at < 0xE000 + 2 * ROWS ? board.scrolls[at & 0x3F] : 0;
	}
}

static void gberetbWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xE000 + 2 * ROWS) {
		board.scrolls[at & 0x3F] = data;
		return;
	}
	switch (at) {
	case 0xE044:
		board.registers[LINES] = data & TURNS;
		turned();
		break;
	case 0xF400:
		smallSoundWrite(0, 0, data);
		break;
	case 0xF800:
		smallNmi(MAIN, false);
		break;
	case 0xF900: case 0xF901:
		board.registers[0] = data, board.registers[1] = at & 1;
		break;
	default: break;
	}
}

// The copy has the original's colors, but turned over: the palette's sixteens, the numbers in the tables, and the sprites' dots that go into theirs. The
// characters' table is the last PROM and has dot and color exchanged. (MAME takes the second PROM for the characters, the third for the sprites and
// all as they are. These two are the sprites' table twice, the outputs' order turned round in one.)
static const uint8_t* gberetbColors(const uint8_t* from) {
	enum { SPRITES_AT = 0x20, CHARACTERS_AT = 0x320 };
	static uint8_t own[0x220];
	for (unsigned i = 0; i < 0x20; i++) {
		own[i] = from[i ^ 15];
	}
	for (unsigned i = 0; i < 0x100; i++) {
		own[0x20 + i] = from[CHARACTERS_AT + ((i & 15) << 4 | i >> 4)] ^ 15;
		own[0x120 + i] = from[SPRITES_AT + (i ^ 15)] ^ 15;
	}
	return own;
}

static bool gberetbLoad(void) {
	const uint8_t* const from = prom(0x420);
	const uint8_t* const rom = smallRom(MAIN, 0, 0xC000);
	const struct ArcMemory* const tiles = arcMemory("tiles");
	const struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 4, .count = 0x200, .step = 256, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 4, .count = 0x200, .step = 256, .plane = { 0, 0x20000, 0x40000, 0x60000 } };
	for (unsigned i = 0; i < 16; i++) {
		sprite.x[i] = i % 8 + i / 8 * 128, sprite.y[i] = 8 * i;
		if (i < 8) {
			tile.x[i] = (i + 6) % 8 * 4, tile.y[i] = 32 * i;
		}
	}
	if (!from || !rom || !tiles || !sprites || !chipLoad("tiles", "sprites")) {
		return false;
	}
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	gberetColors(arcMameLike ? from : gberetbColors(from));
	hw.front = true;
	smallMap(MAIN, 0x0000, 0xBFFF, rom, NULL);
	smallMap(MAIN, 0xC000, 0xDFFF, small.ram, small.ram);
	smallMap(MAIN, 0xE800, 0xE9FF, small.ram + OTHER_RAM, small.ram + OTHER_RAM);
	arcWork = (struct ArcWork) { small.ram, 0x2000, 0xC000 };
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.sprites, sprites, &sprite);
}

static void gberetbLine(unsigned n) {
	if (n == BLANK) {
		smallIrq(MAIN, true);
	}
	uint64_t const round = (uint64_t) smallHw.hertz * GBERETB_NMI;
	board.phase += (uint64_t) smallHw.dots * GBERETB_CRYSTAL;
	if (board.phase >= round) {
		board.phase -= round;
		smallNmi(MAIN, true);
	}
}

static void gberetbShow(struct KonamiPicture* p) {
	enum { FIRST = 6, LAST = 28, RIGHT = 56 };
	// Where the original's program writes 240 - y for a sprite, the copy's writes y + 1. (MAME has its sprites a line higher.)
	int const bottom = arcMameLike ? 240 : 241;
	uint8_t list[GBERETB_SPRITES];
	int16_t own[ROWS] = { 0 };
	for (unsigned i = FIRST; i <= LAST; i++) {
		own[i] = (int16_t) ((board.registers[0] | (board.registers[1] & 1) << 8) + RIGHT);
	}
	for (unsigned at = 0; at < GBERETB_SPRITES; at += 4) {  // the first is in front
		const uint8_t* const from = small.ram + OTHER_RAM + 0x100 + sizeof(list) - 4 - at;
		list[at] = from[0], list[at + 1] = from[3], list[at + 2] = from[2], list[at + 3] = from[1] ? (uint8_t) (bottom - from[1]) : 0;
	}
	gberetDraw(p, list, sizeof(list), own);
}

static const struct SmallChip gberetChips[] = { { .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_END } };
static const struct SmallChip gberetbChips[] = { { .kind = SMALL_S_SN, .hertz = GBERETB_CRYSTAL / 12, .gain = 1.0 }, { .kind = SMALL_S_END } };

// --- scotrsht: a 6809 twice as fast, a Z80 with a YM2203, and eight sets of colors ---

static uint8_t scotrshtRead(uint16_t at) {
	switch (at) {
	case 0x3100: return smallPort(DSW2);
	case 0x3200: return smallPort(DSW3);
	case 0x3300: return smallPort(SYSTEM);
	case 0x3301: return smallPort(P1);
	case 0x3302: return smallPort(P2);
	case 0x3303: return smallPort(DSW1);
	default: return at >= 0x2000 && at < 0x2000 + ROWS ? board.scrolls[at & 0x1F] : 0;
	}
}

static void scotrshtWrite(uint16_t at, uint8_t data) {
	if (at >= 0x2000 && at < 0x2000 + ROWS) {
		board.scrolls[at & 0x1F] = data;
		return;
	}
	switch (at) {
	case 0x2043:
		board.registers[TILE_BANK] = data;
		break;
	case 0x2044:
		board.registers[LINES] = data;
		turned();
		break;
	case 0x3000:
		small.registers[COLOR_BANK] = data >> 4 & 7;
		break;
	case 0x3100:
		smallTo(SECOND);
		small.registers[LATCH] = data;
		smallIrq(SECOND, true);
		break;
	case 0x3300:
		smallWatchdog();
		break;
	default: break;
	}
}

static uint8_t scotrshtSoundRead(uint16_t at) {
	if (at != 0x8000) {
		return 0;
	}
	smallIrq(SECOND, false);
	return small.registers[LATCH];
}

static uint8_t scotrshtSoundIn(uint16_t port) {
	return (port & 0xFE) == 0 ? smallSoundRead(0, port & 1) : 0;
}

static void scotrshtSoundOut(uint16_t port, uint8_t data) {
	if ((port & 0xFE) == 0) {
		smallSoundWrite(0, port & 1, data);
	}
}

static bool scotrshtLoad(void) {
	const uint8_t* const from = prom(0x500);
	const uint8_t* const sound = smallRom(SECOND, 0, 0x4000);
	if (!from || !sound || !chipLoad("tiles", "sprites")) {
		return false;
	}
	for (unsigned i = 0; i < 0x100; i++) {
		smallHw.colors[i] = (from[i] & 15u) * 0x110000 | (from[i + 0x100] & 15u) * 0x1100 | (from[i + 0x200] & 15u) * 0x11;
	}
	for (unsigned bank = 0; bank < 8; bank++) {
		pensLoad(bank, from + 0x300, 0x80 | bank << 4, from + 0x400, bank << 4);
	}
	smallMap(SECOND, 0x0000, 0x3FFF, sound, NULL);
	smallMap(SECOND, 0x4000, 0x43FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return motorolaMap(0x4000);
}

static void scotrshtLine(unsigned n) {
	if (n == BLANK && (board.registers[LINES] & ASKS_IRQ)) {
		smallIrqOnce(MAIN);
	}
}

static struct ArcCell scotrshtCell(unsigned column, unsigned row) {
	const uint8_t* const map = mapOf(column, row);
	uint8_t const how = map[0];
	return (struct ArcCell) { map[NUMBERS] + ((how & 0x40u) << 2) + ((board.registers[TILE_BANK] & 1u) << 9),
		hw.tilePens[small.registers[COLOR_BANK] * 16 + (how & 15)], how & 0x10, how & 0x20 };
}

static void scotrshtShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, 64, ROWS, scotrshtCell };
	int16_t own[64] = { 0 };
	for (unsigned i = 0; i < ROWS; i++) {
		own[i] = board.scrolls[i];
	}
	smallLayerColumns(p, NULL, &map, 0, own);
	spritesDraw(p, small.ram + SPRITES, SPRITE_LIST);
}

static const struct SmallChip scotrshtChips[] = {
	{ .kind = SMALL_S_OPN, .hertz = 2 * MAIN_HERTZ, .gain = 0.40, .music = 0.40 }, { .kind = SMALL_S_END },
};

// --- The machines ---

#define MACHINE .first = 16, .seen = 224, .ram = RAM_ALL, .unload = unload, .power = power, .reset = reset, .loaded = turned, \
	.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "jailbrek", .hertz = SMALL_HERTZ_18, .left = 8, .width = 240,
		.cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", jailbrekRead, jailbrekWrite, NULL, NULL, false } }, .chips = jailbrekChips,
		.load = jailbrekLoad, .line = chipLine, .show = jailbrekShow },
	{ MACHINE, .name = "gberet", .hertz = SMALL_HERTZ_18, .left = 8, .width = 240,
		.cpus = { { SMALL_Z80, 2 * MAIN_HERTZ, "maincpu", gberetRead, gberetWrite, NULL, NULL, false } }, .chips = gberetChips,
		.load = gberetLoad, .map = gberetMap, .line = chipLine, .show = gberetShow },
	{ MACHINE, .name = "gberetb", .hertz = 5771330, .lines = 256, .left = 8, .width = 240,  // (58.709 pictures a second; the rest is a guess)
		.cpus = { { SMALL_Z80, GBERETB_CRYSTAL / 6, "maincpu", gberetbRead, gberetbWrite, NULL, NULL, false } }, .chips = gberetbChips,
		.load = gberetbLoad, .line = gberetbLine, .show = gberetbShow },
	{ MACHINE, .name = "scotrsht", .hertz = SMALL_HERTZ_18, .width = 256, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES,
		.cpus = { { SMALL_6809, 2 * MAIN_HERTZ, "maincpu", scotrshtRead, scotrshtWrite, NULL, NULL, false },
			{ SMALL_Z80, 2 * MAIN_HERTZ, "audiocpu", scotrshtSoundRead, NULL, scotrshtSoundIn, scotrshtSoundOut, false } }, .chips = scotrshtChips,
		.load = scotrshtLoad, .line = scotrshtLine, .show = scotrshtShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard k5849Board = { "Konami 005849", load, smallUnload, smallPower, smallFrame, smallMode };
