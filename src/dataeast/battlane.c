/* Copyright (c) Paul Leaman
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/battlane.cpp (BSD-3-Clause). */

// A board of Technos of 1986: two 6809s with a program each and everything else in common, a map of tiles, sprites, a picture of three bits a dot in front
// of both, and a YM3526 that they play themselves.

#include "battlane.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6809.h"
#include "../slices.h"
#include "../tiles.h"
#include "../ym3526.h"

enum {
	CLOCK = 3000000, HERTZ = CLOCK / 2, REFRESH = 60, TICKS_FRAME = CLOCK / REFRESH, TICKS_BLANK = CLOCK / 400, SLICE = 128,
	SIDE = 256, LEFT = 8, WIDTH = 240, HEIGHT = 256, RAM = 0x1900, TILES_AT = 0x1000, OBJECTS_AT = 0x1800, OBJECTS = 0x100, PLANE = 0x2000, COLORS = 64,
	MAIN = 0, SUB = 1,
	TURN = 0x80, NO_NMI = 0x08, NO_MAIN_IRQ = 0x04, NO_SUB_IRQ = 0x02,  // bits of the command
};
enum Port { P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct Arc6809 cpu[2];
	struct ArcClock clock;
	struct Ym3526 ym;
	uint8_t ram[RAM], planes[3][PLANE];
	uint16_t colors[COLORS];       // the ninth bit is blue's lowest
	uint16_t across, down;
	uint8_t picture, command;      // the registers
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, sprites;
	unsigned who;                  // of the processors is the one that runs
} hw;
static struct Arc6809Bus bus[2];
static struct ArcStream stream;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu[hw.who].clock);
}

// --- The picture ---

static uint16_t tilePens[4][8], spritePens[2][8];
static uint16_t dots[SIDE * SIDE];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = TILES_AT + ((row & 15) << 4 | (column & 15) | (row & 16) << 5 | (column & 16) << 4);
	uint8_t const look = board.ram[at + 0x400];
	return (struct ArcCell) { .tile = board.ram[at] | (look & 1u) << 8, .pens = tilePens[look >> 1 & 3] };
}

static void spritesDraw(void) {
	for (const uint8_t* s = board.ram + OBJECTS_AT; s < board.ram + OBJECTS_AT + OBJECTS; s += 4) {
		uint8_t const look = s[1];
		if (!(look & 1)) {
			continue;
		}
		uint32_t const tile = s[3] | (look >> 5 & 1u) << 8 | (look >> 7 & 1u) << 9;
		int const x = 240 - s[2], y = 240 - s[0];
		bool const flipX = !(look & 4), flipY = !(look & 2);
		for (unsigned i = 0; i < (look & 0x10 ? 2u : 1u); i++) {
			arcDraw(&canvas, &hw.sprites, tile + i, spritePens[look >> 3 & 1], flipX, flipY, x, look & 0x10 && i != flipY ? y - 16 : y);
		}
	}
}

static uint32_t hue(uint16_t c) {
	static const uint8_t part[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF };
	unsigned const blue = (c >> 8 & 1) | (c >> 5 & 6);
	return (uint32_t) part[c & 7] << 16 | (uint32_t) part[c >> 3 & 7] << 8 | part[blue];
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		hues[i] = hue(board.colors[i]);
	}
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, board.across, board.down, false, false, cell);
	spritesDraw();
	bool const turned = board.command & TURN;
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const out = arcPicture + y * WIDTH;
		unsigned const line = turned ? SIDE - 1 - y : y;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const column = turned ? SIDE - 1 - LEFT - x : LEFT + x, at = column >> 3 << 8 | line, bit = column & 7;
			unsigned const near = (board.planes[0][at] >> bit & 1) | (board.planes[1][at] >> bit & 1) << 1 | (board.planes[2][at] >> bit & 1) << 2;
			out[x] = hues[near ? near : dots[line * SIDE + column]];
		}
	}
}

// --- The bus ---

static void chipTo(uint64_t ticks) {
	ym3526To(&board.ym, (int64_t) ticks, &stream);
	board.cpu[MAIN].firq = ym3526Irq(&board.ym);
}

static bool isBlank(void) {
	enum { READ = 4 };                               // the cycle of its instruction in which a processor reads
	int64_t const cycle = board.cpu[hw.who].clock + READ;
	return !isOver(&board.clock, cycle + 1, TICKS_BLANK, REFRESH) || isThere(&board.clock, cycle, TICKS_FRAME, REFRESH);
}

static uint8_t readOther(uint16_t a) {
	switch (a) {
	case 0x1C00: case 0x1C02: case 0x1C03: return (uint8_t) *hw.port[a & 3];
	case 0x1C01: return (uint8_t) ((*hw.port[P2] & 0x7F) | (isBlank() ? 0 : 0x80));
	case 0x1C04: case 0x1C05: chipTo(nowTicks()); return ym3526Read(&board.ym, a & 1);
	default: return 0;
	}
}

static void commandWrite(uint8_t data) {
	board.command = data;
	board.cpu[MAIN].irq = !(data & NO_MAIN_IRQ), board.cpu[SUB].irq = !(data & NO_SUB_IRQ);
}

static void planesWrite(unsigned at, uint8_t data) {
	unsigned const chosen = ~board.picture >> 1 & 7;
	for (unsigned i = 0; i < 3; i++) {
		if (!chosen || chosen >> i & 1) {
			board.planes[i][at] = data;
		}
	}
}

static void writeOther(uint16_t a, uint8_t data) {
	if (a >= 0x2000 && a < 0x2000 + PLANE) {
		planesWrite(a - 0x2000u, data);
		return;
	}
	if (a >= 0x1E00 && a < 0x1E00 + COLORS) {        // the palette's RAM holds each color upside down
		board.colors[a - 0x1E00] = (uint16_t) ((uint8_t) ~data | (~board.picture >> 7 & 1) << 8);
		return;
	}
	switch (a) {
	case 0x1C00: board.picture = data; break;
	case 0x1C01: board.across = (uint16_t) ((board.picture & 1) << 8 | data); break;
	case 0x1C02: board.down = (uint16_t) ((board.command & 1) << 8 | data); break;
	case 0x1C03: commandWrite(data); break;
	case 0x1C04: case 0x1C05:
		chipTo(nowTicks());
		ym3526Write(&board.ym, a & 1, data);
		board.cpu[MAIN].firq = ym3526Irq(&board.ym);
		break;
	default: break;
	}
}

// --- Loading ---

// The tiles' third plane is in a ROM of its own, four bits of each byte for one half of the tiles and four for the other: here it is apart.
static bool tilesLoad(void) {
	enum { HALF = 0x4000, TWO_PLANES = 2 * HALF };
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	static uint8_t apart[TWO_PLANES + 2 * HALF];
	if (!tiles || tiles->size < TWO_PLANES + HALF || !sprites) {
		return false;
	}
	memcpy(apart, tiles->data, TWO_PLANES + HALF);
	for (unsigned i = 0; i < HALF; i++) {
		apart[TWO_PLANES + HALF + i] = tiles->data[TWO_PLANES + i] >> 4;
	}
	struct ArcMemory const all = { .data = apart, .size = sizeof(apart) };
	uint32_t const third = (uint32_t) (sprites->size / 3) * 8;
	struct ArcLayout tile = { .width = 16, .height = 16, .planes = 3, .step = 64 * 8, .count = 512, .plane = { TWO_PLANES * 8 + 4, 4, 0 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 3, .step = 32 * 8, .count = third / (32 * 8), .plane = { 0, third, 2 * third } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i / 4 * 8 + 3 - i % 4, tile.y[i] = i * 32;
		sprite.x[i] = i / 8 * 128 + 7 - i % 8, sprite.y[i] = (15 - i) * 8;
	}
	return arcTilesLoad(&hw.tiles, &all, &tile) && arcTilesLoad(&hw.sprites, sprites, &sprite);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CLOCK;
}

static void stateLoaded(void) {
	arc6809Loaded(&board.cpu[MAIN]);
	arc6809Loaded(&board.cpu[SUB]);
	ym3526Loaded(&board.ym);
	clocksSet();
	board.clock.rest %= board.clock.base;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char *const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" }, *const programs[2] = { "maincpu", "sub" };
	memset(&hw, 0, sizeof(hw));
	if (!tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < 2; i++) {
		const struct ArcMemory* const program = arcMemory(programs[i]);
		if (!program || program->size < 0x10000) {
			unload();
			snprintf(problem, size, "the set lacks a program");
			return false;
		}
		bus[i].readOther = readOther, bus[i].writeOther = writeOther;
		arc6809Map(&bus[i], 0x0000, RAM - 1, board.ram, board.ram);
		arc6809Map(&bus[i], 0x4000, 0xFFFF, program->data + 0x4000, NULL);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	enum { TILE_COLORS = 32 };
	for (unsigned i = 0; i < 4 * 8; i++) {
		tilePens[i / 8][i % 8] = (uint16_t) (TILE_COLORS + i);
	}
	for (unsigned i = 0; i < 2 * 8; i++) {
		spritePens[i / 8][i % 8] = i % 8 ? (uint16_t) i : ARC_CLEAR;
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CLOCK / TICKS_FRAME, arcOutput.soundRate = 48000;
	arcStreamPart(&stream);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, 0x1000, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + TILES_AT, 0x800, TILES_AT };
	arcWatched[2] = (struct ArcWork) { board.ram + OBJECTS_AT, OBJECTS, OBJECTS_AT };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	ym3526Power(&board.ym);
	arcStreamSet(&stream, (double) CLOCK / YM3526_SAMPLE, arcOutput.soundRate, 1.0);
	arc6809Power(&board.cpu[MAIN], &bus[MAIN]);
	arc6809Power(&board.cpu[SUB], &bus[SUB]);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!(board.command & NO_NMI) && !board.late) {
		arc6809Nmi(&board.cpu[MAIN]);
		arc6809Nmi(&board.cpu[SUB]);
	}
	board.late = 0;
	for (uint64_t at = 0; at < TICKS_FRAME;) {
		at = at + SLICE < TICKS_FRAME ? at + SLICE : TICKS_FRAME;
		int64_t const until = cyclesBefore(&board.clock, at, REFRESH);
		for (hw.who = MAIN; hw.who <= SUB; hw.who++) {
			arc6809Run(&board.cpu[hw.who], &bus[hw.who], until);
		}
		chipTo(at);
	}
	draw();
	size_t const n = stream.count - 1;
	static int32_t sums[2 * ARC_SOUND_MAX];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&stream, sums, n);
	arcSoundFinish(sums, n);
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	board.cpu[MAIN].clock -= cycles, board.cpu[SUB].clock -= cycles;
	ym3526Frame(&board.ym, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard battlaneBoard = { "Technos' board of 1986 with two 6809s", load, unload, power, frame, mode };
