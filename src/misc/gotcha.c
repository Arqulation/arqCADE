/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/gotcha.cpp (BSD-3-Clause). */

// Dongsung's board of 1997 for three players: a 68000, two maps, a copy of Data East's object chip, and a Z80 with a YM2151 and an MSM6295

#include "gotcha.h"
#include "../capcom/capsound.h"
#include "../dataeast/deco52.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 55, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 14318181,
	WIDTH = 320, HEIGHT = 240, TOP = 8, RAM = 0x10000, MAP = 0x1000, OBJECTS = 0x800, COLORS = 768, COLOR_RAM = 2 * COLORS,
};
enum Port { INPUTS, SYSTEM, DSW, PORTS };
enum Layer { FRONT, BACK, LAYERS };

static struct {
	struct CapSound sound;
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2], map[LAYERS][MAP / 2], objects[OBJECTS / 2], shades[COLORS];
	uint16_t scroll[4];                            // of the front map across and down, then of the back
	uint8_t banks[4];                              // which 1024 tiles each of the four numbers for them means
	uint8_t bank;                                  // which of those is written next
	uint8_t odd;                                   // some objects are only seen in every second picture
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	struct CapSoundWiring wiring;
	struct ArcTiles tiles, objects;
} hw;
static struct Arc68kBus bus;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0x180000: return (uint16_t) *hw.port[INPUTS];
	case 0x180002: return (uint16_t) *hw.port[SYSTEM];
	case 0x180004: return (uint16_t) *hw.port[DSW];
	default:
		return at >= 0x140000 && at < 0x140000 + COLOR_RAM ? board.shades[(at - 0x140000) / 2]
			: at >= 0x160000 && at < 0x160000 + OBJECTS ? board.objects[(at - 0x160000) / 2] : 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | data);
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (at == 0x100000 && mask & 0xFF) {
		capSoundTo(now());
		capSoundWrite(0, (uint8_t) data);
	} else if (at == 0x100004 && mask & 0xFF00) {  // (100002: lamps, of three colors for each player's buttons)
		capSoundTo(now());
		capSoundOkiBank(data & 0x100 ? 0 : 0x40000);
	} else if (at >= 0x140000 && at < 0x140000 + COLOR_RAM) {
		put(&board.shades[(at - 0x140000) / 2], data, mask);
	} else if (at >= 0x160000 && at < 0x160000 + OBJECTS) {
		put(&board.objects[(at - 0x160000) / 2], data, mask);
	} else if (at == 0x300000 && mask & 0xFF00) {
		board.bank = data >> 8 & 3;
	} else if (at >= 0x300002 && at < 0x30000A) {
		put(&board.scroll[(at - 0x300002) / 2], data, mask);
	} else if (at == 0x30000E && mask & 0xFF00) {
		board.banks[board.bank] = data >> 8 & 15;
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// Two squares of 32 by 32 tiles side by side
static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[16];
	unsigned const data = board.map[layer][(column & 31) | row << 5 | (column & 32) << 5];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i || layer == BACK ? (uint16_t) (0x100 + layer * 0x100u + (data >> 12) * 16 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { (data & 0x3FF) | (uint32_t) board.banks[data >> 10 & 3] << 10, pens, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT], things[WIDTH * DECO52_LINES];
	static uint32_t colors[COLORS];
	struct Deco52Look const look = { .tiles = &hw.objects, .width = WIDTH, .copy = true, .right = 5, .down = -1 };
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll[2] + 5u, board.scroll[3] + (unsigned) TOP, false, false, backCell);
	arcMap(&canvas, &hw.tiles, 64, 32, board.scroll[0] + 1u, board.scroll[1] + (unsigned) TOP, false, false, frontCell);
	deco52Draw(board.objects, OBJECTS / 2, &look, false, board.odd, TOP, TOP + HEIGHT, things);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		uint16_t const thing = things[TOP * WIDTH + i];
		dots[i] = thing ? (uint16_t) ((thing >> 4 & 0xF0) | (thing & 15)) : dots[i];
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	capSoundLoaded();
	for (unsigned i = 0; i < 4; i++) {
		board.banks[i] &= 15;
	}
	board.bank &= 3, board.odd &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	struct ArcLayout layout = { 16, 16, 4, 0x4000, 256, { 0, 0x400000, 0x800000, 0xC00000 }, { 0 }, { 0 } }, object;
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = i / 8 * 128 + i % 8, layout.y[i] = i * 8;
	}
	object = layout;
	for (unsigned i = 0; i < 16; i++) {
		object.x[i] = layout.x[i ^ 8];
	}
	return tiles && tiles->size == 0x200000 && objects && objects->size == 0x200000 && arcTilesLoad(&hw.tiles, tiles, &layout) && arcTilesLoad(&hw.objects, objects, &object);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "SYSTEM", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x80000 || !sound || sound->size < 0x8000 || !voices || voices->size < 0x80000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPM, .hertz = 6000000, .chipHertz = 3579545, .programEnd = 0x7FFF, .ram = 0xD000, .latches = 1, .latch = { 0xC006 }, .chip = { 0xC000 },
		.asks = true, .fm = 0.80, .oki = 0.60, .also = 0xC002, .okiHertz = 1000000, .voices = { voices->data, 0x80000, 0 },
	};
	capSoundWire(&board.sound, &hw.wiring, sound->data, BASE_HERTZ);
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, 0x120000, 0x12FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x320000, 0x320FFF, NULL, board.map[FRONT]);
	arc68kMap(&bus, 0x322000, 0x322FFF, NULL, board.map[BACK]);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x120000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[FRONT], MAP, 0x320000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[BACK], MAP, 0x322000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x160000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shades, COLOR_RAM, 0x140000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	capSoundPower();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.odd ^= 1;
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard gotchaBoard = { "Dongsung's board of 1997", load, unload, power, frame, mode };
