/* Copyright (c) Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's nintendo/mmagic.cpp (GPL-2.0-or-later). */

// Nintendo's board of 1979 with an 8085: one map of characters of 12 lines, and a ball. Nothing interrupts its program, which looks when the blank
// is there. Its sounds are circuits, which are played from recordings here.

#include "blank.h"
#include "mmagic.h"
#include "../cpu8080.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 6144000, LINE = 384, FRAME = LINE * 264, WIDTH = 256, HEIGHT = 192, BLANK = LINE * (264 - HEIGHT),  // ticks: dots. The picture's blank comes first
	COLUMNS = 32, ROWS = 16, TILE_LINES = 12, TILES = 128, RAM = 0x200, MAP = 0x200, SOUNDS = 792, SOUND_RATE = 48000,
	NO_BALL = 0xFF, BALL = 4, WHITE = 0xFFFFFF, TURNED = 0x08, SECOND_COLORS = 0x40,
};

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock;
	struct ArcSamples recorded;
	uint8_t ram[RAM], map[MAP];
	uint8_t ballX, ballY, lines, sound;
	uint8_t spare[4];
} board;
static struct {
	const uint8_t *rom, *shades;
	const uint32_t *in[2], *paddles[2], *switches;
	struct ArcTiles tiles;
} hw;
static struct Arc8080Bus bus;
static struct ArcStream recordings;

// --- Picture: as it is at the blank ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	bool const turned = board.lines & TURNED;
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = turned ? HEIGHT - 1 - y : y;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const across = turned ? WIDTH - 1 - x : x, tile = board.map[line / TILE_LINES * COLUMNS + across / 8] & (TILES - 1);
			uint8_t const shade = hw.shades[tile | (board.lines & SECOND_COLORS) << 1];
			bool const dot = hw.tiles.dots[(tile * TILE_LINES + line % TILE_LINES) * 8 + across % 8];
			arcPicture[y * WIDTH + x] = dot ? 0 : (shade & 1 ? 0xFF0000u : 0) | (shade & 2 ? 0x00FF00u : 0) | (shade & 4 ? 0x0000FFu : 0);
		}
	}
	if (board.ballX != NO_BALL) {
		int const down = (board.ballY >> 4) * TILE_LINES + (board.ballY & 15);
		int const left = turned ? WIDTH - 1 - board.ballX : board.ballX, top = turned ? HEIGHT - 1 - down : down;
		for (int y = top < 0 ? 0 : top; y < top + BALL && y < HEIGHT; y++) {
			for (int x = left; x < left + BALL && x < WIDTH; x++) {
				arcPicture[y * WIDTH + x] = WHITE;
			}
		}
	}
}

// --- The processor ---

static uint8_t readOther(uint16_t at) {
	return at == 0x8004 ? 0xFE | (arcTicks(&board.clock, board.cpu.clock) < BLANK) : 0xFF;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0x8002) {
		board.ballX = data;
	} else if (at == 0x8003) {
		board.ballY = data;
	}
}

static uint8_t portIn(uint8_t port) {
	bool const turned = board.lines & TURNED;          // (which side of the table plays)
	switch (port) {
	case 0x85: return (uint8_t) *hw.paddles[!turned];
	case 0x86: return (uint8_t) (turned ? *hw.in[0] : *hw.in[1] | (*hw.in[0] & ~1u));
	case 0x87: return (uint8_t) *hw.switches;
	default: return 0xFF;
	}
}

static void portOut(uint8_t port, uint8_t data) {
	if (port == 0x80) {
		board.lines = data;
	} else if (port == 0x81) {
		data = (uint8_t) ~data;
		if (data != board.sound && data & 0x80) {
			arcSampleStart(&board.recorded, 0, board.sound & 7, false);
		}
		board.sound = data;
	}
}

// --- The board ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) TICKS / 2 * arcCpuPercent / 100, board.clock.base = TICKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base;
	arc8080Loaded(&board.cpu);
	arcStreamLoaded(&recordings);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcSamplesFree();
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("tiles"), *const shades = arcMemory("colors");
	struct ArcLayout layout = { .width = 8, .height = TILE_LINES, .planes = 1, .count = TILES, .step = 128 };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i ^ 3;
	}
	for (unsigned i = 0; i < TILE_LINES; i++) {
		layout.y[i] = 8 * i;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x1800 || !shades || shades->size < 2 * TILES || !tiles || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.rom = program->data, hw.shades = shades->data;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.paddles[0] = arcPort("ANALOG0"), hw.paddles[1] = arcPort("ANALOG1");
	hw.switches = arcPort("DIPSW");
	static const char* const names[] = { "4", "3", "5", "2", "2-2", "6", "6-2", "1", NULL };
	arcSamplesLoad("mmagic", names, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.is8085 = true, bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arc8080Map(&bus, 0x0000, 0x17FF, hw.rom, NULL);
	arc8080Map(&bus, 0x2000, 0x21FF, board.ram, board.ram);
	arc8080Map(&bus, 0x3000, 0x31FF, board.map, board.map);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SOUNDS * arcOutput.frameRate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0x2000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x3000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&recordings);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc8080Power(&board.cpu);
	arcSamplesPower(&board.recorded);
	arcStreamSet(&recordings, SOUND_RATE, arcOutput.soundRate, 0.5);
}

static void frame(void) {
	clocksSet();
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arc8080Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, TICKS));
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcSamplesTo(&board.recorded, SOUNDS, SOUND_RATE, &recordings);
	arcStreamMix(&recordings, sums, SOUNDS);
	arcSoundFinish(sums, SOUNDS);
	arcClockFrame(&board.clock, FRAME);
	arc8080Frame(&board.cpu, cycles);
}

static void mode(void) {
}

const struct ArcBoard mmagicBoard = { "Nintendo's board of 1979 with an 8085", load, unload, power, frame, mode };
