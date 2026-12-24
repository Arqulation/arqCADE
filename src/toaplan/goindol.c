/* Copyright (c) Jarek Parchanski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's suna/goindol.cpp (BSD-3-Clause). */

// SunA's board of 1987 (goindol): two maps of 256 by 256 dots, the front one of which moves, two lists of 16 sprites with 8 by 16 dots, and 8 colors a tile out
// of PROMs. A second Z80 has a YM2203.

#include "goindol.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 256, HEIGHT = 224, TOP = 16, ROWS = 256, BANKED = 0x10000, BANK = 0x4000, BANKS = 4, COLORS = 256, SPRITES = 0x40, CRYSTAL = 12000000 };
enum { FRONT, BACK };

static struct {
	const uint8_t *rom, *proms;
	struct ArcTiles tiles[2];
	const uint32_t *dial, *players[2], *switches[2];
} hw;
static struct {
	uint8_t ram[0x800];
	uint8_t list[2][0x800];                // the sprites are the first of each
	uint8_t map[2][0x800];
	uint8_t bank, tileBank, turned, toggles;
	uint8_t scroll[2];                     // of the front map
	uint8_t spare[2];
} board;

// --- The main Z80 ---

static void bankSet(void) {
	arcZ80Map(&plainBus, 0x8000, 0xBFFF, hw.rom + BANKED + board.bank * BANK, NULL);
}

static uint8_t readOther(uint16_t address) {
	switch (address) {
	case 0xC820: return (uint8_t) *hw.dial;
	case 0xC830: return (uint8_t) *hw.players[0];
	case 0xC834: return (uint8_t) *hw.players[1];
	case 0xF000: return (uint8_t) *hw.switches[0];
	case 0xF422: return board.toggles ^= 0x80;
	case 0xF800: return (uint8_t) *hw.switches[1];
	default: return 0;
	}
}

// The block beside the Z80 writes into its RAM when it is asked: MAME's answers, found by what the program expects
static void guardWrite(uint16_t address) {
	switch (address) {
	case 0xFC44: board.ram[0x419] = 0x5B, board.ram[0x41A] = 0x3F, board.ram[0x41B] = 0x6D; break;
	case 0xFC66: board.ram[0x423] = 0x06; break;
	case 0xFCB0: board.ram[0x425] = 0x06; break;
	case 0xFD99: board.ram[0x421] = 0x3F; break;
	default: break;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xC800: sideCommand(plainNow(), data); break;
	case 0xC810:
		board.bank = data & (BANKS - 1), board.tileBank = data >> 4 & 1, board.turned = data >> 5 & 1;
		bankSet();
		break;
	case 0xC820: board.scroll[1] = data; break;
	case 0xC830: board.scroll[0] = data; break;
	default: guardWrite(address); break;
	}
}

// --- The sound ---

static uint8_t soundRead(uint16_t address) {
	return address == 0xD800 ? sideTake() : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFFFE) == 0xA000) {
		sideChipWrite(sideNow(), 0, address & 1, data);
	}
}

// --- The picture ---

static uint16_t pens[32][8], solid[32][8];

static struct ArcCell cellOf(unsigned map, unsigned column, unsigned row, uint16_t colors[32][8]) {
	const uint8_t* const cell = board.map[map] + (row * 32 + column) * 2;
	return (struct ArcCell) { cell[1] | (cell[0] & 7u) << 8 | (uint32_t) board.tileBank << 11, colors[cell[0] >> 3], false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(BACK, column, row, solid);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(FRONT, column, row, pens);
}

static void spritesDraw(struct ArcCanvas* c, const uint8_t* list, const struct ArcTiles* tiles) {
	bool const turned = board.turned;
	for (unsigned at = 0; at < SPRITES; at += 4) {
		const uint8_t* const s = list + at;
		int const x = turned ? 248 - s[0] : s[0], y = turned ? 8 + s[1] : 240 - s[1];
		if (s[1] >> 3 && x < 248) {
			uint32_t const tile = (s[3] | (s[2] & 7u) << 8) * 2;
			arcDraw(c, tiles, tile, pens[s[2] >> 3], turned, turned, x, y);
			arcDraw(c, tiles, tile + 1, pens[s[2] >> 3], turned, turned, x, turned ? y - 8 : y + 8);
		}
	}
}

static uint32_t weighed(uint8_t bits) {        // (four resistors to a color)
	return (bits & 1) * 0x0Eu + (bits >> 1 & 1) * 0x1Fu + (bits >> 2 & 1) * 0x43u + (bits >> 3 & 1) * 0x8Fu;
}

static void draw(void) {
	static uint16_t dots[WIDTH * ROWS];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = ROWS };
	for (unsigned i = 0; i < COLORS; i++) {
		colors[i] = weighed(hw.proms[i]) << 16 | weighed(hw.proms[i + 256]) << 8 | weighed(hw.proms[i + 512]);
		solid[i >> 3][i & 7] = (uint16_t) i, pens[i >> 3][i & 7] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles[BACK], 32, 32, 0, 0, board.turned, board.turned, backCell);
	arcMap(&canvas, &hw.tiles[FRONT], 32, 32, board.scroll[0], board.scroll[1], board.turned, board.turned, frontCell);
	spritesDraw(&canvas, board.list[0], &hw.tiles[BACK]);
	spritesDraw(&canvas, board.list[1], &hw.tiles[FRONT]);
	arcCanvasShow(&canvas, 0, TOP, colors);
}

// --- Loading ---

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const third = from ? (uint32_t) (from->size / 3 * 8) : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 3, .count = third / 64, .step = 64, .plane = { 0, third, 2 * third } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	return from && arcTilesLoad(to, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	board.bank &= BANKS - 1, board.tileBank &= 1, board.turned &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool partsLoad(void) {
	// MAME takes out the questions of the program to the block whose answers nobody knows, and so does this
	static const struct { uint16_t at; uint8_t to; } changed[] = { { 0x18E9, 0x18 }, { 0x1964, 0 }, { 0x1965, 0 }, { 0x1966, 0 }, { 0x063F, 0x18 }, { 0x0B30, 0 },
		{ 0x1BDF, 0x18 }, { 0x04A7, 0xC9 }, { 0x0831, 0xC9 }, { 0x3365, 0 }, { 0x0C13, 0xC9 }, { 0x134E, 0xC9 }, { 0x333D, 0xC9 } };
	struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	struct Plain const with = {              // (the frames a second are MAME's guess)
		.z80 = true, .hertz = CRYSTAL / 2, .ticks = 60 * 256 * 390, .line = 390, .lines = 256, .bottom = 240, .width = WIDTH, .height = HEIGHT, .rom = BANKED,
		.asks = { { 240, PLAIN_INT } },
		.side = { .hertz = CRYSTAL / 2, .chip = SIDE_2203, .chips = 1, .beats = 240, .chipHertz = CRYSTAL / 8, .gain = 0.25, .psgGain = 0.25 },
		.draw = draw,
	};
	if (strcmp(arcGame.set->machine, "goindol") || !rom || rom->size < BANKED + BANKS * BANK || !sound || sound->size < 0x8000 || !proms ||
		proms->size < 3 * COLORS || !tilesLoad(&hw.tiles[FRONT], "fg_chars") || !tilesLoad(&hw.tiles[BACK], "bg_chars") || !plainLoad(&with)) {
		return false;
	}
	if (!strcmp(arcGame.set->init, "goindol")) {
		for (unsigned i = 0; i < sizeof(changed) / sizeof(changed[0]); i++) {
			rom->data[changed[i].at] = changed[i].to;
		}
	}
	hw.rom = rom->data, hw.proms = proms->data, hw.dial = arcPort("DIAL");
	hw.players[0] = arcPort("P1"), hw.players[1] = arcPort("P2"), hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	arcZ80Map(&plainBus, 0x0000, 0x7FFF, hw.rom, NULL);
	arcZ80Map(&plainBus, 0xC000, 0xC7FF, board.ram, board.ram);
	arcZ80Map(&plainBus, 0xD000, 0xD7FF, board.list[0], board.list[0]);
	arcZ80Map(&plainBus, 0xD800, 0xDFFF, board.map[BACK], board.map[BACK]);
	arcZ80Map(&plainBus, 0xE000, 0xE7FF, board.list[1], board.list[1]);
	arcZ80Map(&plainBus, 0xE800, 0xEFFF, board.map[FRONT], board.map[FRONT]);
	plainBus.readOther = readOther, plainBus.writeOther = writeOther;
	arcZ80Map(&sideBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&sideBus, 0xC000, 0xC7FF, sideRam, sideRam);
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.list[0], sizeof(board.list[0]), 0 };
	arcWatched[2] = (struct ArcWork) { board.map[BACK], sizeof(board.map[0]), 0 };
	arcWatched[3] = (struct ArcWork) { board.list[1], sizeof(board.list[1]), 0 };
	arcWatched[4] = (struct ArcWork) { board.map[FRONT], sizeof(board.map[0]), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
	bankSet();
}

static void mode(void) {
}

const struct ArcBoard goindolBoard = { "SunA's board of 1987", load, unload, power, plainFrame, mode };
