/* Copyright (c) Paul Leaman
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/blktiger.cpp (BSD-3-Clause). */

// Capcom's board of 1987 with a Z80 whose map is 128 tiles wide and 64 high, or the other way round, in RAM of its own that the program
// sees a quarter of. Some dots of its tiles are over the objects. An 8751 answers the program; bootlegs do without.

#include "blktiger.h"
#include "capsound.h"
#include "../cpu8051.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE = 4 * 384, LINES = 262, TICKS_FRAME = LINES * LINE,
	WIDTH = 256, TOP = 16, HEIGHT = 224,                     // a frame starts with the blank, which is the first line behind these
	HERTZ = 6000000, SOUND_HERTZ = 3579545, GUARD_HERTZ = 8000000,
	RAM = 0x2000, TEXT = 0x800, MAP = 0x4000, PART = 0x1000, COLORS = 0x400, OBJECTS = 0x200, LIST = 0x1E00, BANK = 0x4000, BANKS = 16,
	PENS = 32, PORTS = 6, NO_COLOR = 0x3FF,
};
enum Layer { FRONT, OVER, BACK, OBJECT, LAYERS };            // characters; the tiles' dots over the objects, and those behind them; objects
enum { HELD = 0x20, TURNED = 0x40, NO_TEXT = 0x80, NO_MAP = 2, NO_OBJECTS = 4 };  // of the two registers, `control` and `layers`

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct CapSound sound;
	struct Arc8051 guard;
	uint8_t ram[RAM], text[TEXT], map[MAP];
	uint8_t colors[2 * COLORS];                              // the lower halves first
	uint8_t shown[OBJECTS];                                  // the list as the last blank found it
	uint8_t scroll[4], bank, part, wide, control, layers, toGuard, fromGuard, late;
	uint8_t spare[4];
} board;
static struct {
	const uint8_t* program;
	bool guarded;
	const uint32_t* port[PORTS];
	const uint32_t* locks;                                   // whether the cabinet has coin locks
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][PENS][16];
	uint32_t shades[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct Arc8051Bus guardBus;
static struct CapSoundWiring wiring;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The 8751 ---

static void guardTo(uint64_t ticks) {
	if (hw.guarded) {
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	}
}

static uint8_t guardIn(unsigned port) {
	if (port) {
		return 0xFF;
	}
	board.guard.int1 = 0;
	return board.toGuard;
}

static void guardOut(unsigned port, uint8_t data) {
	board.fromGuard = port ? board.fromGuard : data;
}

// --- The first Z80 ---

static void banksSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + 0x10000 + board.bank * BANK, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.map + board.part * PART, board.map + board.part * PART);
}

static void shadeSet(unsigned n) {
	unsigned const low = board.colors[n], high = board.colors[COLORS + n];
	hw.shades[n] = ((low >> 4) << 16 | (low & 15) << 8 | (high & 15)) * 0x11;
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD800 && at < 0xE000) {
		board.colors[at - 0xD800] = data;
		shadeSet(at & (COLORS - 1));
	}
}

static uint8_t portIn(uint16_t port) {
	unsigned const n = port & 0xFF;
	if (n == 7 && hw.guarded) {
		guardTo(nowTicks());
		return board.fromGuard;
	}
	return n < PORTS ? (uint8_t) *hw.port[n] : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0:
		capSoundTo(nowTicks());
		capSoundWrite(0, data);
		break;
	case 1:
		board.bank = data % BANKS;
		banksSet();
		break;
	case 3:
		if (*hw.locks & 1) {
			arcCoinLocks(3, ~data & 3);
		}
		break;
	case 4:
		capSoundTo(nowTicks());
		capSoundHold(data & HELD);
		board.control = data;
		break;
	case 7:
		guardTo(nowTicks());
		board.toGuard = data;
		board.guard.int1 = hw.guarded;
		break;
	case 8: case 9: case 10: case 11:
		board.scroll[port & 3] = data;
		break;
	case 12:
		board.layers = data;
		break;
	case 13:
		board.part = data % (MAP / PART);
		banksSet();
		break;
	case 14:
		board.wide = data;
		break;
	default:
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, look = board.text[0x400 + at];
	return (struct ArcCell) { board.text[at] | (look & 0xE0) << 3, hw.pens[FRONT][look & 31], false, false };
}

static struct ArcCell tile(enum Layer layer, unsigned column, unsigned row) {  // the map is of squares of 16 tiles
	unsigned const across = board.wide ? 8 : 4, square = (row >> 4) * across + (column >> 4);
	const uint8_t* const t = board.map + 2 * (square << 8 | (row & 15) << 4 | (column & 15));
	return (struct ArcCell) { t[0] | (t[1] & 7) << 8, hw.pens[layer][t[1] >> 3 & 15], t[1] & 0x80, false };
}

static struct ArcCell tileOver(unsigned column, unsigned row) {
	return tile(OVER, column, row);
}

static struct ArcCell tileBack(unsigned column, unsigned row) {
	return tile(BACK, column, row);
}

static void map(enum Layer layer, struct ArcCell (*cell)(unsigned, unsigned)) {
	bool const turn = board.control & TURNED;
	unsigned const x = board.scroll[0] | board.scroll[1] << 8, y = board.scroll[2] | board.scroll[3] << 8;
	if (layer == FRONT) {
		arcMap(&canvas, &hw.tiles[FRONT], 32, 32, 0, TOP, turn, turn, cell);
	} else if (!(board.layers & NO_MAP)) {
		arcMap(&canvas, &hw.tiles[layer], board.wide ? 128 : 64, board.wide ? 64 : 128, x, y + TOP, turn, turn, cell);
	}
}

static void show(void) {
	bool const turn = board.control & TURNED;
	arcCanvasStart(&canvas, NO_COLOR);
	map(BACK, tileBack);
	for (int i = OBJECTS - 4; i >= 0 && !(board.layers & NO_OBJECTS); i -= 4) {
		const uint8_t* const o = board.shown + i;
		int const x = o[3] - (o[1] << 4 & 0x100), y = o[2];
		arcDraw(&canvas, &hw.tiles[OBJECT], o[0] | (o[1] & 0xE0) << 3, hw.pens[OBJECT][o[1] & 7], !(o[1] & 8) == turn, turn, turn ? 240 - x : x, (turn ? 240 - y : y) - TOP);
	}
	map(OVER, tileOver);
	if (!(board.control & NO_TEXT)) {
		map(FRONT, character);
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// --- The board ---

static void pensSet(void) {
	static const uint8_t over[16] = { 12, 12, 8, 8, 4, 4 };  // how many of a color's dots are over the objects: nobody has read that from a PROM
	for (unsigned color = 0; color < PENS; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			uint16_t const pen = (uint16_t) (color % 16 * 16 + dot);
			bool const above = dot < over[color % 16];
			hw.pens[FRONT][color][dot] = dot % 4 == 3 ? ARC_CLEAR : (uint16_t) (0x300 + color * 4 + dot % 4);
			hw.pens[OVER][color][dot] = above ? pen : ARC_CLEAR;
			hw.pens[BACK][color][dot] = above || dot == 15 ? ARC_CLEAR : pen;
			hw.pens[OBJECT][color][dot] = dot == 15 ? ARC_CLEAR : (uint16_t) (0x200 + color % 8 * 16 + dot);
		}
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const chars = arcMemory("chars"), *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!chars || !tiles || !sprites) {
		return false;
	}
	uint32_t const half = (uint32_t) tiles->size * 4, half2 = (uint32_t) sprites->size * 4;
	struct ArcLayout text = { 8, 8, 2, (uint32_t) chars->size / 16, 128, { 4, 0 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0 } };
	struct ArcLayout four = { 16, 16, 4, half / 512, 512, { half + 4, half, 4, 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		text.y[i % 8] = i % 8 * 16;
		four.x[i] = i / 8 * 256 + i % 8 / 4 * 8 + i % 4, four.y[i] = i * 16;
	}
	if (!arcTilesLoad(&hw.tiles[FRONT], chars, &text) || !arcTilesLoad(&hw.tiles[BACK], tiles, &four)) {
		return false;
	}
	hw.tiles[OVER] = hw.tiles[BACK];
	four.count = half2 / 512, four.plane[0] = half2 + 4, four.plane[1] = half2;
	return arcTilesLoad(&hw.tiles[OBJECT], sprites, &four);
}

static void clocksSet(void) {
	arcClockSet(&board.clock, HERTZ, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ / ARC_8051_DIVIDER, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.guardClock.rest = rests[1] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	arc8051Loaded(&board.guard);
	capSoundLoaded();
	board.bank %= BANKS, board.part %= MAP / PART, board.late &= 1;
	banksSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
}

static void unload(void) {
	hw.tiles[OVER].dots = NULL;                              // (the same as those of BACK)
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const ports[PORTS] = { "IN0", "IN1", "IN2", "DSW0", "DSW1", "FREEZE" };
	static uint8_t sorted[0x8000];
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu");
	memset(&hw, 0, sizeof(hw));
	hw.guarded = !strcmp(set->machine, "mcu");
	bool const good = program && program->size >= 0x10000 + BANKS * BANK && sound && sound->size >= sizeof(sorted) && (!hw.guarded || (guard && guard->size >= 0x1000));
	if (!good || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.program = program->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(ports[i]);
	}
	hw.locks = arcPort("COIN_LOCKOUT");
	pensSet();
	bool const crossed = !strcmp(set->init, "blktigerb3");   // five of its sound ROM's address lines the other way round
	for (unsigned i = 0; i < sizeof(sorted); i++) {
		unsigned const five = i >> 3 & 31;
		sorted[i] = sound->data[crossed ? (i & ~0xF8u) | ((five & 1) << 4 | (five & 2) << 2 | (five & 4) | (five & 8) >> 2 | five >> 4) << 3 : i];
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.text, board.text);
	arcZ80Map(&bus, 0xD800, 0xDFFF, board.colors, NULL);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);
	guardBus = (struct Arc8051Bus) { .rom = hw.guarded ? guard->data : NULL, .mask = 0xFFF, .in = guardIn, .out = guardOut };
	wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = SOUND_HERTZ, .chipHertz = SOUND_HERTZ, .programEnd = 0x7FFF, .ram = 0xC000, .latches = 1, .latch = { 0xC800 },
		.chip = { 0xE000, 0xE002 }, .asks = true, .fm = 0.15, .psg = 0.15,
	};
	capSoundWire(&board.sound, &wiring, sorted, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.map, sizeof(board.map), 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.colors, COLORS, 0xD800 };
	arcWatched[4] = (struct ArcWork) { board.colors + COLORS, COLORS, 0xDC00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	arc8051Reset(&board.guard);
	capSoundPower();
	banksSet();
	for (unsigned i = 0; i < COLORS; i++) {
		shadeSet(i);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		board.cpu.irq = 1;
		memcpy(board.shown, board.ram + LIST, OBJECTS);
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	capSoundTo(TICKS_FRAME);
	guardTo(TICKS_FRAME);
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.guard.clock -= hw.guarded ? arcClockFrame(&board.guardClock, TICKS_FRAME) : 0;
}

static void mode(void) {
}

const struct ArcBoard blktigerBoard = { "Capcom's board of 1987 with a Z80 and a map in banks", load, unload, power, frame, mode };
