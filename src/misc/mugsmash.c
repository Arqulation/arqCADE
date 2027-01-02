/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's edevices/mugsmash.cpp (BSD-3-Clause). */

// Electronic Devices' board of about 1990 for two players: a 68000, two maps and 1024 objects of 16 by 16 dots, and a Z80 with a YM2151 and an MSM6295

#include "mugsmash.h"
#include "../capcom/capsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 12000000,
	WIDTH = 320, HEIGHT = 240, TOP = 8, RAM = 0x10000, MAP = 0x1000, OBJECTS = 0x4000, COLORS = 0x300,
};
enum Port { IN0, IN1, IN2, IN3, PORTS };
enum Layer { FRONT, BACK, LAYERS };

static struct {
	struct CapSound sound;
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2], map[LAYERS][MAP / 2], objects[OBJECTS / 2], shades[COLORS];
	uint16_t scroll[4];                            // of the front map across and down, then of the back
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct CapSoundWiring wiring;
	struct ArcTiles tiles, objects;
} hw;
static struct Arc68kBus bus;

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	return at >= 0x180000 && at < 0x180008 ? (uint16_t) *hw.port[(at - 0x180000) / 2] : at >= 0x100000 && at < 0x100000 + 2 * COLORS ? board.shades[(at - 0x100000) / 2] : 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	uint16_t* const to = at >= 0x0C0000 && at < 0x0C0008 ? &board.scroll[(at - 0x0C0000) / 2]
		: at >= 0x100000 && at < 0x100000 + 2 * COLORS ? &board.shades[(at - 0x100000) / 2] : NULL;
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else if (at == 0x140002 && mask & 0xFF) {
		capSoundTo(arcTicks(&board.clock, arc68kNow()));
		capSoundWrite(0, (uint8_t) data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[16];
	const uint16_t* const from = &board.map[layer][(row * 32 + column) * 2];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i || layer == BACK ? (uint16_t) (0x100 + layer * 0x100u + (from[0] & 15) * 16 + i) : ARC_CLEAR;
	}
	return (struct ArcCell) { from[1], pens, from[0] & 0x40, from[0] & 0x80 };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void objectsDraw(struct ArcCanvas* canvas) {
	for (const uint16_t* o = board.objects; o < board.objects + OBJECTS / 2; o += 8) {
		unsigned const more = o[1];
		uint16_t pens[16];
		for (unsigned pen = 0; pen < 16; pen++) {
			pens[pen] = pen ? (uint16_t) ((more & 15) << 4 | pen) : ARC_CLEAR;
		}
		arcDraw(canvas, &hw.objects, (o[3] & 0xFF) | (o[2] & 0xFFu) << 8, pens, more & 0x80, false, (int) ((o[0] & 0xFF) | (more & 0x20) << 3) - 28,
			(int) ((o[4] & 0xFF) | (more & 0x10) << 4) - 16 - TOP);
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, board.scroll[2] + 7u, board.scroll[3] + 4u + TOP, false, false, backCell);
	arcMap(&canvas, &hw.tiles, 32, 32, board.scroll[0] + 3u, board.scroll[1] + 4u + TOP, false, false, frontCell);
	objectsDraw(&canvas);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	capSoundLoaded();
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("bgtiles"), *const objects = arcMemory("sprites");
	struct ArcLayout tile = { 16, 16, 4, 0x4000, 256, { 0xC00000, 0x800000, 0x400000, 0 }, { 0 }, { 0 } }, object = { 16, 16, 4, 0, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i / 8 * 128 + i % 8, tile.y[i] = i * 8;
		object.x[i] = (i ^ 4) * 4, object.y[i] = i * 64;
	}
	return tiles && tiles->size == 0x200000 && objects && arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.objects, objects, &object);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x80000 || !sound || sound->size < 0x8000 || !voices || voices->size < 0x40000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPM, .hertz = 4000000, .chipHertz = 3579545, .programEnd = 0x7FFF, .ram = 0x8000, .latches = 1, .latch = { 0xA000 }, .chip = { 0x8800 },
		.nmi = true, .stereo = true, .asks = true, .fm = 1.00, .oki = 0.50, .also = 0x9800, .okiHertz = 1122000, .voices = { voices->data, 0x40000, 0 },
	};
	capSoundWire(&board.sound, &hw.wiring, sound->data, BASE_HERTZ);
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, 0x080000, 0x080FFF, board.map[FRONT], board.map[FRONT]);
	arc68kMap(&bus, 0x082000, 0x082FFF, board.map[BACK], board.map[BACK]);
	arc68kMap(&bus, 0x1C0000, 0x1CFFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x200000, 0x203FFF, board.objects, board.objects);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0x1C0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[FRONT], MAP, 0x080000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[BACK], MAP, 0x082000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x200000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x100000 };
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

const struct ArcBoard mugsmashBoard = { "Electronic Devices' board of 1990", load, unload, power, frame, mode };
