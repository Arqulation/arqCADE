/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/cbasebal.cpp (BSD-3-Clause). */

// The board of 1989 that Capcom had one game on: a Kabuki, a map of tiles behind up to 127 objects behind characters on a picture of 384 dots by
// 224, a YM2413, an MSM6295 and a serial EEPROM.

#include "cbasebal.h"
#include "kabuki.h"
#include "../eeprom.h"
#include "../oki6295.h"
#include "../tiles.h"
#include "../ym2413.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 384, LEFT = 64, TOP = 16, HEIGHT = 224, LINES = 256,  // a frame starts with the blank, behind the last line that is seen
	FRAMES = 60, LINE = 10000, TICKS_FRAME = LINES * LINE, BASE = FRAMES * TICKS_FRAME, BLANK = BASE / 400,  // (2.5 ms)
	CPU_HERTZ = 6000000, CHIP_HERTZ = 3579545, OKI_HERTZ = 1056000,
	RAM = 0x2000, LIST = 0x1E00, OBJECTS = 0x200, MAP = 0x1000, TEXT = 0x1000, COLORS = 0x400, BANK = 0x4000, BANKS = 32,
	TEXT_COLORS = 0x100, OBJECT_COLORS = 0x200, MAP_COLORS = 0x300, VOICES = 0x80000,
};
enum { TURNED = 0x02, MAP_HALF = 0x08, OBJECTS_HALF = 0x10, NO_TEXT = 0x20, NO_MAP = 0x40, NO_OBJECTS = 0x80 };  // of `control`

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, chipClock, okiClock;
	struct Ym2413 opll;
	struct Oki6295 oki;
	uint8_t ram[RAM], map[MAP], text[TEXT], colors[2 * COLORS];
	uint8_t scroll[4];                                       // across and down, the lower byte first
	uint8_t bank, control;                                   // the program's 16 KB, and in the upper two bits which RAM is at C000
	uint8_t lines;                                           // the EEPROM's: select, clock, data
	uint8_t late;
} board;
static struct Eeprom eeprom;
static struct {
	const uint8_t* program;
	uint8_t* codes;
	const uint32_t *in[2], *system;
	uint32_t blank, ready;
	bool blankLow;
	struct Oki6295Rom rom;
	struct ArcTiles characters, tiles, objects;
	uint16_t pens[3][16][16];                                // of the characters, the map and the objects
	uint32_t shades[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream music, said;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static int32_t microseconds(void) {
	return (int32_t) (nowTicks() * 1000000 / BASE);
}

static void soundTo(uint64_t ticks) {
	ym2413To(&board.opll, arcCycles(&board.chipClock, ticks), &music);
	oki6295To(&board.oki, &hw.rom, arcCycles(&board.okiClock, ticks), &said);
}

static void banksSet(void) {
	uint32_t const at = 0x10000 + board.bank % BANKS * BANK;
	uint8_t* const ram = (board.bank >> 6) == 2 ? board.text : board.map;
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + at, NULL);
	for (unsigned page = 0; page < BANK >> 8; page++) {
		bus.fetch[0x80 + page] = hw.codes + at + (page << 8);
	}
	arcZ80Map(&bus, 0xC000, 0xCFFF, ram, ram);
	if (board.bank >> 6 == 1) {
		arcZ80Map(&bus, 0xC000, 0xC7FF, board.colors, NULL);
		arcZ80Map(&bus, 0xC800, 0xCFFF, NULL, NULL);
	}
}

static void shadeSet(unsigned n) {
	unsigned const color = board.colors[2 * n] | board.colors[2 * n + 1] << 8;
	hw.shades[n] = ((color >> 4 & 15) << 16 | (color & 15) << 8 | (color >> 8 & 15)) * 0x11;
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (board.bank >> 6 == 1 && at >= 0xC000 && at < 0xC800) {
		board.colors[at - 0xC000] = data;
		shadeSet((unsigned) (at - 0xC000) >> 1);
	}
}

static uint8_t portIn(uint16_t port) {
	unsigned const n = port & 0xFF;
	if (n == 0x12) {
		bool const blank = nowTicks() < BLANK;
		return (uint8_t) ((*hw.system & ~(hw.blank | hw.ready)) | (blank != hw.blankLow ? hw.blank : 0) | (eepromOut(&eeprom, microseconds()) ? hw.ready : 0));
	}
	return n == 0x10 || n == 0x11 ? (uint8_t) *hw.in[n & 1] : 0;
}

static void eepromLine(unsigned line, bool on) {
	board.lines = (uint8_t) ((board.lines & ~line) | (on ? line : 0));
	eepromSet(&eeprom, board.lines & 1, board.lines & 2, board.lines & 4, microseconds());
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const n = port & 0xFF;
	switch (n) {
	case 0x00:
		board.bank = data;
		banksSet();
		break;
	case 0x01: eepromLine(1, data & 0x10); break;
	case 0x02: eepromLine(2, !(data & 0x20)); break;
	case 0x03: eepromLine(4, data & 0x40); break;
	case 0x05:
		soundTo(nowTicks());
		oki6295Write(&board.oki, &hw.rom, data);
		break;
	case 0x06: case 0x07:
		soundTo(nowTicks());
		ym2413Write(&board.opll, n & 1, data);
		break;
	case 0x08: case 0x09: case 0x0A: case 0x0B:
		board.scroll[n - 0x08] = data;
		break;
	case 0x13:
		board.control = data;
		break;
	case 0x14:
		arcCoinLocks(3, ~data >> 2 & 3);
		break;
	default:
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell mapTile(unsigned column, unsigned row) {
	const uint8_t* const at = board.map + 2 * (row * 64 + column);
	return (struct ArcCell) { at[0] | (at[1] & 7u) << 8 | (board.control & MAP_HALF ? 0x800u : 0), hw.pens[1][at[1] >> 4], at[1] & 8, false };
}

static struct ArcCell character(unsigned column, unsigned row) {
	const uint8_t* const at = board.text + row * 64 + column;
	return (struct ArcCell) { at[0] | (at[0x800] & 0xF0u) << 4, hw.pens[0][at[0x800] & 7], at[0x800] & 8, false };
}

static void show(void) {
	bool const turn = board.control & TURNED;
	arcCanvasStart(&canvas, MAP_COLORS);
	if (!(board.control & NO_MAP)) {
		arcMap(&canvas, &hw.tiles, 64, 32, LEFT + (board.scroll[0] | board.scroll[1] << 8), TOP + (board.scroll[2] | board.scroll[3] << 8), turn, turn, mapTile);
	}
	for (int i = OBJECTS - 8; i >= 0 && !(board.control & NO_OBJECTS); i -= 4) {  // (the list's last place isn't an object)
		const uint8_t* const o = board.ram + LIST + i;
		int const x = o[3] + (o[1] << 4 & 0x100), y = ((o[2] + 8) & 0xFF) - 8;
		unsigned const tile = o[0] | (o[1] & 0xE0u) << 3 | (board.control & OBJECTS_HALF ? 0x800u : 0);
		arcDraw(&canvas, &hw.objects, tile, hw.pens[2][o[1] & 7], !(o[1] & 8) == turn, turn, (turn ? 496 - x : x) - LEFT, (turn ? 240 - y : y) - TOP);
	}
	if (!(board.control & NO_TEXT)) {
		arcMap(&canvas, &hw.characters, 64, 32, LEFT, TOP, turn, turn, character);
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("text"), *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	if (!text || !tiles || !objects) {
		return false;
	}
	uint32_t const half = (uint32_t) tiles->size * 4;        // (in bits)
	struct ArcLayout small = { 8, 8, 2, (uint32_t) text->size / 16, 128, { 0, 4 }, { 11, 10, 9, 8, 3, 2, 1, 0 }, { 0 } };
	struct ArcLayout large = { 16, 16, 4, (uint32_t) tiles->size / 128, 512, { half + 4, half, 4, 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		small.y[i % 8] = i % 8 * 16;
		large.x[i] = i / 8 * 256 + i % 8 / 4 * 8 + i % 4, large.y[i] = i * 16;
	}
	return tiles->size == objects->size && arcTilesLoad(&hw.characters, text, &small) && arcTilesLoad(&hw.tiles, tiles, &large)
		&& arcTilesLoad(&hw.objects, objects, &large);
}

static void clocksSet(void) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE);
	arcClockSet(&board.chipClock, CHIP_HERTZ, BASE);
	arcClockSet(&board.okiClock, OKI_HERTZ, (uint64_t) BASE * oki6295Clocks(true));
}

static void stateLoaded(void) {
	uint64_t const rests[3] = { board.clock.rest, board.chipClock.rest, board.okiClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE, board.chipClock.rest = rests[1] % BASE, board.okiClock.rest = rests[2] % ((uint64_t) BASE * oki6295Clocks(true));
	arcZ80Loaded(&board.cpu);
	ym2413Loaded(&board.opll);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&music);
	arcStreamLoaded(&said);
	eepromLoaded(&eeprom);
	board.late &= 1;
	banksSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	free(hw.codes);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const voices = arcMemory("oki");
	const struct KabukiKey* const key = kabukiKey(arcGame.set->init);
	memset(&hw, 0, sizeof(hw));
	bool const good = program && program->size >= 0x10000 + BANKS * BANK && voices && voices->size >= VOICES && key;
	hw.codes = good ? kabukiProgram(key, program->data, BANKS) : NULL;
	if (!hw.codes || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = program->data;
	hw.rom = (struct Oki6295Rom) { voices->data, VOICES, 0 };
	hw.in[0] = arcPort("P1"), hw.in[1] = arcPort("P2"), hw.system = arcPort("SYSTEM");
	struct ArcPortLine lines[4];
	unsigned const count = arcPortLines("SYSTEM", lines, 4);
	for (unsigned i = 0; i < count && i < 4; i++) {
		if (strstr(lines[i].name, "vblank")) {
			hw.blank = lines[i].mask, hw.blankLow = lines[i].low;
		} else if (strstr(lines[i].name, "do_read")) {
			hw.ready = lines[i].mask;
		}
	}
	for (unsigned color = 0; color < 16; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[0][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (TEXT_COLORS + color % 8 * 4 + dot % 4);
			hw.pens[1][color][dot] = (uint16_t) (MAP_COLORS + color * 16 + dot);
			hw.pens[2][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (OBJECT_COLORS + color % 8 * 16 + dot);
		}
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	for (unsigned page = 0; page < 0x80; page++) {
		bus.fetch[page] = hw.codes + (page << 8);
	}
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);

	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) CHIP_HERTZ / YM2413_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.text, sizeof(board.text), 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStreamPart(&music);
	arcStreamPart(&said);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	ym2413Power(&board.opll);
	oki6295Power(&board.oki, true);
	eepromPower(&eeprom, true);
	arcStreamSet(&music, arcOutput.soundRate, arcOutput.soundRate, YM2413_LEVEL);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(true), arcOutput.soundRate, 0.50 * 16);
	board.control = NO_TEXT | NO_MAP | NO_OBJECTS;
	banksSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	unsigned const n = music.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&music, sums, n);
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	ym2413Frame(&board.opll, arcClockFrame(&board.chipClock, TICKS_FRAME));
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
	eepromFrame(&eeprom, 1000000 / FRAMES);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard cbasebalBoard = { "Capcom's Kabuki board of 1989", load, unload, power, frame, mode };
