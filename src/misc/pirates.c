/* Copyright (c) David Haywood, Nicola Salmoria, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nix/pirates.cpp (BSD-3-Clause). */

// NIX's board of 1994: a 68000 whose program, pictures and voices are all scrambled, three maps, objects, an MSM6295 and a save chip

#include "pirates.h"
#include "../eeprom.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	MICROS = 48, BASE_HERTZ = MICROS * 1000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, CPU_HERTZ = 16000000, OKI_HERTZ = 1333333,
	MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES,
	WIDTH = 288, HEIGHT = 224, TOP = 16, RAM = 0x10000, MAPS = 0x4188, OBJECTS = 0x800, COLORS = 0x2000,
	COUNTER = 0x109E98,                            // where one game counts how often its guard has failed
};
enum Port { INPUTS, SYSTEM, PORTS };
enum Layer { TEXT, FRONT, BACK, LAYERS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Oki6295 oki;
	uint16_t ram[RAM / 2], maps[0x4000 / 2], rest[0x188 / 2], objects[OBJECTS / 2], shades[COLORS];
	uint16_t scroll;
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t ready, guard;                         // bits of the second port: what the save chip says, and the guard
	bool counts;
	struct ArcTiles tiles, objects;
	struct Oki6295Rom voices;
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus;
static struct ArcStream said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() / MICROS);
}

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voices, arcCycles(&board.okiClock, ticks), &said);
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0x300000: return (uint16_t) *hw.port[INPUTS];
	case 0x400000: return (uint16_t) ((*hw.port[SYSTEM] & ~(hw.ready | hw.guard)) | (eepromOut(&eeprom, microseconds()) ? hw.ready : 0) | hw.guard);
	case 0xA00000:
		saidTo(now());
		return oki6295Read(&board.oki);
	case COUNTER: return 4;
	case COUNTER + 2: return 0;
	default:
		return at >= 0x904000 && at < 0x900000 + MAPS ? board.rest[(at - 0x904000) / 2] : at >> 16 == 0x10 ? board.ram[(at & 0xFFFE) / 2] : 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | data);
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (at >= 0x500000 && at < 0x500000 + OBJECTS) {
		put(&board.objects[(at - 0x500000) / 2], data, mask);
	} else if (at == 0x600000 && mask & 0xFF) {
		eepromSet(&eeprom, data & 1, eeprom.clock, data & 4, microseconds());
		eepromSet(&eeprom, data & 1, data & 2, data & 4, microseconds());
		saidTo(now());
		board.oki.bank = (data >> 6 & 1u) * 0x40000;
	} else if (at == 0x700000) {
		put(&board.scroll, data, mask);
	} else if (at >= 0x904000 && at < 0x900000 + MAPS) {
		put(&board.rest[(at - 0x904000) / 2], data, mask);
	} else if (at == 0xA00000 && mask & 0xFF) {
		saidTo(now());
		oki6295Write(&board.oki, &hw.voices, (uint8_t) data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// The maps are columns of 32 characters, one map behind the other in one memory.
static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static unsigned const starts[LAYERS] = { 0x180 / 2, 0x1380 / 2, 0x2A80 / 2 };
	static uint16_t pens[16];
	unsigned const at = starts[layer] + (column * 32 + row) * 2;
	unsigned const tile = at < 0x2000 ? board.maps[at] : at < MAPS / 2 ? board.rest[at - 0x2000] : 0;
	unsigned const look = at + 1 < 0x2000 ? board.maps[at + 1] : at + 1 < MAPS / 2 ? board.rest[at + 1 - 0x2000] : 0;
	unsigned const color = (look + layer * 0x80u) % (3 * 128) * 16;
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i || layer == BACK ? (uint16_t) (color + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { tile, pens, false, false };
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return cell(TEXT, column, row);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll, TOP, false, false, backCell);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll, TOP, false, false, frontCell);
	for (unsigned i = 4; i < OBJECTS / 2; i += 4) {
		const uint16_t* const o = board.objects + i;   // (its height is in the entry before)
		if (o[-1] & 0x8000) {
			break;
		}
		uint16_t pens[16] = { ARC_CLEAR };
		for (unsigned n = 1; n < 16; n++) {
			pens[n] = (uint16_t) (0x1800 + (o[0] & 0x7F) * 16 + n);
		}
		arcDraw(&canvas, &hw.objects, o[2] >> 2, pens, o[2] & 2, o[2] & 1, (int) o[1] - 32, 0xF2 - (int) o[-1] - TOP);
	}
	arcMap(&canvas, &hw.tiles, 36, 32, 0, TOP, false, false, textCell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[2] = { board.clock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockSet(&board.okiClock, OKI_HERTZ, (uint64_t) BASE_HERTZ * oki6295Clocks(false));
	board.clock.rest = rests[0] % board.clock.base, board.okiClock.rest = rests[1] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	oki6295Loaded(&board.oki);
	board.oki.bank &= 0x40000;
	eepromLoaded(&eeprom);
	arcStreamLoaded(&said);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

// `value` with its lowest `count` bits in another order: the first of `from` says which of them becomes the highest
static uint32_t mixed(uint32_t value, const uint8_t* from, unsigned count) {
	uint32_t made = value >> count;
	for (unsigned i = 0; i < count; i++) {
		made = made << 1 | (value >> from[i] & 1);
	}
	return made;
}

static uint8_t const dataWays[3][8] = { { 4, 2, 7, 1, 6, 5, 0, 3 }, { 1, 4, 7, 0, 3, 5, 6, 2 }, { 2, 3, 4, 0, 7, 5, 1, 6 } };

// Each quarter has its own order of data lines.
static bool unscramble(struct ArcMemory* m, unsigned parts, const uint8_t* lines, unsigned count, const uint8_t* ways) {
	uint8_t* const from = malloc(m->size);
	size_t const part = m->size / parts;
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	for (size_t i = 0; i < part; i++) {
		size_t const to = mixed((uint32_t) i, lines, count);
		for (unsigned n = 0; n < parts; n++) {
			m->data[n * part + to] = (uint8_t) mixed(from[n * part + i], dataWays[ways[n]], 8);
		}
	}
	free(from);
	return true;
}

static bool programUnscramble(struct ArcMemory* m) {
	static uint8_t const low[18] = { 4, 8, 3, 14, 2, 15, 17, 0, 9, 13, 10, 5, 16, 7, 12, 6, 1, 11 };
	static uint8_t const high[18] = { 4, 10, 1, 11, 12, 5, 9, 17, 14, 0, 13, 6, 15, 8, 3, 16, 7, 2 };
	uint16_t *const from = malloc(m->size), *const to = (uint16_t*) (void*) m->data;
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	for (uint32_t i = 0; i < m->size / 2; i++) {
		to[i] = (uint16_t) (mixed(from[mixed(i, high, 18)] >> 8, dataWays[1], 8) << 8 | mixed(from[mixed(i, low, 18)] & 0xFF, dataWays[0], 8));
	}
	free(from);
	return true;
}

static bool load(char* problem, size_t size) {
	static uint8_t const tileLines[18] = { 10, 2, 5, 9, 7, 13, 16, 14, 11, 4, 1, 6, 12, 17, 3, 0, 15, 8 }, tileWays[4] = { 2, 0, 1, 2 };
	static uint8_t const objectLines[18] = { 17, 5, 12, 14, 8, 3, 0, 7, 9, 16, 4, 2, 6, 11, 13, 1, 10, 15 }, objectWays[4] = { 0, 1, 2, 0 };
	static uint8_t const voiceLines[19] = { 10, 16, 13, 8, 4, 7, 11, 14, 17, 12, 6, 2, 0, 5, 18, 15, 3, 1, 9 }, voiceWays[1] = { 2 };
	static struct ArcLayout const small = { 8, 8, 4, 0x10000, 64, { 0xC00000, 0x800000, 0x400000, 0 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static struct ArcLayout const large = { 16, 16, 4, 0x4000, 256, { 0xC00000, 0x800000, 0x400000, 0 }, { 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8 },
		{ 0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240 } };
	struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	bool fine = program && program->size == 0x100000 && tiles && tiles->size == 0x200000 && objects && objects->size == 0x200000 && voices && voices->size == 0x80000;
	if (fine) {
		arcWordsToHost(program->data, program->size);
		fine = programUnscramble(program) && unscramble(tiles, 4, tileLines, 18, tileWays) && unscramble(objects, 4, objectLines, 18, objectWays)
			&& unscramble(voices, 1, voiceLines, 19, voiceWays) && arcTilesLoad(&hw.tiles, tiles, &small) && arcTilesLoad(&hw.objects, objects, &large);
	}
	if (!fine) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	// What the guards should answer isn't known. As in MAME, one game's last test of its own is passed, and the other's count of failures stands still.
	hw.counts = !strcmp(arcGame.set->init, "genix");
	if (!hw.counts) {
		((uint16_t*) (void*) program->data)[0x62C0 / 2] = 0x6006;
	}
	hw.port[INPUTS] = arcPort("INPUTS"), hw.port[SYSTEM] = arcPort("SYSTEM");
	struct ArcPortLine lines[4];
	unsigned const count = arcPortLines("SYSTEM", lines, 4);
	for (unsigned i = 0; i < count && i < 4; i++) {
		*(strstr(lines[i].name, "prot") ? &hw.guard : &hw.ready) |= lines[i].mask;
	}
	hw.voices = (struct Oki6295Rom) { voices->data, 0x80000, 0 };
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x10FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x800000, 0x803FFF, board.shades, board.shades);
	arc68kMap(&bus, 0x900000, 0x903FFF, board.maps, board.maps);
	if (hw.counts) {
		arc68kMap(&bus, COUNTER & ~0xFFFu, COUNTER | 0xFFF, NULL, board.ram + (COUNTER & 0xF000) / 2);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x100000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, 0x4000, 0x900000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x500000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x800000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	eepromPower(&eeprom, true);
	oki6295Power(&board.oki, false);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(false), MIX_HERTZ, 16);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	saidTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&said, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
	eepromFrame(&eeprom, 1000000 / FRAMES);
}

static void mode(void) {
}

const struct ArcBoard piratesBoard = { "NIX's board of 1994", load, unload, power, frame, mode };
