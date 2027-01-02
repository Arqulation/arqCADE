/* Copyright (c) Tomasz Slanina, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/tattack.cpp (BSD-3-Clause). */

// Shonan's board for a game of bricks: a Z80, one map of letters, and circuits that draw the walls, the bricks from a few bytes of the RAM, the paddle and
// the ball. What makes its sounds nobody has measured: recordings take its place.

#include "tattack.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 4000000, RATE = 48000, SAMPLES = RATE / FRAMES,
	LEFT = 24, TOP = 13, WIDTH = 200, HEIGHT = 232, CELLS = 0x400, SOUNDS = 4,
	PADDLE_X = 38, ROWS = 14, BRICKS = 0x40, BLINK_ROW = 0x2B, BLINK_BIT = 0x2C, FLAGS = 0x33,       // the last four are places in the RAM
	RED = 3, GREEN = 5, YELLOW = 7, WHITE = 15,
};
enum Port { PADDLE, DSW1, DSW2, INPUTS, PORTS };
enum Control { WALL = 0x08, SHORT = 0x10, UPRIGHT = 0x20, RED_BRICKS = 0x40 };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	struct ArcSamples tape;
	uint8_t letters[CELLS], looks[CELLS], ram[CELLS];
	uint8_t ball[2], paddle, control;
	uint8_t tall;                        // the paddle
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles letters;
	uint32_t hues[16];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream heard;

static uint8_t readOther(uint16_t at) {
	return at == 0x4000 ? (uint8_t) *hw.port[PADDLE] : at == 0x6000 ? (uint8_t) *hw.port[DSW1] : at == 0xA000 ? (uint8_t) *hw.port[DSW2]
		: at == 0xC000 ? (uint8_t) *hw.port[INPUTS] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xC000:
		for (unsigned i = 0; i < SOUNDS; i++) {
			if (data >> i & 1 && !arcSamplePlaying(&board.tape, i)) {
				arcSampleStart(&board.tape, i, i, false);
			}
		}
		break;
	case 0xC001: board.control = data, board.tall = data & SHORT ? 8 : 16; break;
	case 0xC005: board.paddle = data; break;
	case 0xC006: case 0xC007: board.ball[at & 1] = data; break;
	default: break;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	static uint16_t pens[2];
	unsigned const at = row * 32 + column, color = board.looks[at] >> 1 & 7;
	pens[0] = (uint16_t) (2 * color), pens[1] = (uint16_t) (2 * color + 1);
	return (struct ArcCell) { .tile = board.letters[at], .pens = pens };
}

static void box(struct ArcCanvas* c, int x, int y, int width, int height, uint16_t color) {
	for (int down = y - TOP; down < y - TOP + height; down++) {
		for (int across = x - LEFT; across < x - LEFT + width; across++) {
			if (down >= 0 && down < HEIGHT && across >= 0 && across < WIDTH) {
				c->dots[down * WIDTH + across] = color;
			}
		}
	}
}

static void bricksDraw(struct ArcCanvas* c) {
	const uint8_t* const rows = board.ram + BRICKS + (board.ram[FLAGS] & 0x10);
	bool const dark = (board.ram[FLAGS] & 3) == 3;  // (the brick that blinks)
	for (int row = 0; row < ROWS; row++) {
		for (int bit = 0; bit < 8; bit++) {
			if (rows[row] >> bit & 1 && !(dark && bit == board.ram[BLINK_BIT] && row == board.ram[BLINK_ROW])) {
				box(c, 152 + bit * 4, 16 + row * 16, 3, 15, board.control & RED_BRICKS ? RED : bit & 4 ? YELLOW : GREEN);
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.tall && !(board.control & UPRIGHT), walled = board.control & WALL;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.letters, 32, 32, LEFT, TOP, turned, turned, letterCell);
	bricksDraw(&canvas);
	if (!walled) {
		box(&canvas, PADDLE_X, board.paddle, 4, board.tall, WHITE);
	}
	box(&canvas, board.ball[0] - 10, board.ball[1], 3, 3, WHITE);
	box(&canvas, 0, 16, 216, 4, WHITE);
	box(&canvas, 216, 16, 6, 226, WHITE);
	box(&canvas, 0, 238, 216, 4, WHITE);
	if (walled) {
		box(&canvas, PADDLE_X, 16, 4, 226, WHITE);
	}
	arcCanvasShow(&canvas, 0, 0, hw.hues);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	arcStreamLoaded(&heard);
	board.tall = board.tall > 16 ? 16 : board.tall, board.late &= 1;
}

static void unload(void) {
	arcSamplesFree();
	arcTilesFree(&hw.letters);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "AN_PADDLE", "DSW1", "DSW2", "INPUTS" };
	static const char* const sounds[SOUNDS + 1] = { "paddle_hit", "wall_hit", "brick_destroy", "win_bgm", NULL };
	struct ArcLayout letter = { 8, 8, 1, 0, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x1000 || !arcTilesLoad(&hw.letters, arcMemory("gfx1"), &letter)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 8; i++) {
		hw.hues[2 * i] = 0x0000FF;
		hw.hues[2 * i + 1] = i ? (i & 1 ? 0xFF0000 : 0) | (i & 2 ? 0xFF00 : 0) | (i & 4 ? 0xFF : 0) : 0x808080;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x0FFF, program->data, NULL);
	arcZ80Map(&bus, 0x5000, 0x53FF, board.letters, board.letters);
	arcZ80Map(&bus, 0x7000, 0x73FF, board.looks, board.looks);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES, arcOutput.soundRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, CELLS, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.letters, CELLS, 0x5000 };
	arcWatched[2] = (struct ArcWork) { board.looks, CELLS, 0x7000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&heard);
	arcSamplesLoad("tattack", sounds, problem, size);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	arcSamplesPower(&board.tape);
	arcStreamSet(&heard, RATE, RATE, 0.60);
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcSamplesTo(&board.tape, SAMPLES + 1 - heard.count, RATE, &heard);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&heard, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard tattackBoard = { "Shonan's board for a game of bricks", load, unload, power, frame, mode };
