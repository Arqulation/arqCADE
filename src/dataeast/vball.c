/* Copyright (c) Paul Hampson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/vball.cpp (BSD-3-Clause). */

// A board of Technos of 1988: a 6502 that changes the scroll while the picture is shown, one map of tiles, sprites of one or two tiles, and a Z80 with a
// YM2151 and an MSM6295.

#include "vball.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6502.h"
#include "../slices.h"
#include "../tiles.h"
#include "decosound.h"

enum {
	CRYSTAL = 12000000, HERTZ = CRYSTAL / 6, DOTS = CRYSTAL / 2, YM_HERTZ = 3579545, OKI_HERTZ = 1056000,
	LINES = 272, TICKS_LINE = 384 * 2, TICKS_FRAME = LINES * TICKS_LINE, TOP = 8, WIDTH = 256, HEIGHT = 240, BOTTOM = TOP + HEIGHT,
	RAM = 0x900, OBJECTS_AT = 0x800, OBJECTS = 0x100, MAP = 0x1000, MAP_AT = 0x2000, COLORS = 256, STRIPS = 32,
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, P3, P4, PORTS };

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	uint8_t ram[RAM], tiles[MAP], looks[MAP];
	uint8_t scroll, scrollDown, high, bank;  // the registers, as written
	uint16_t strips[STRIPS];                 // MAME's: the scroll at the lines from 224 on, the last first
	uint8_t late;
	uint8_t spare[1];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *proms;
	struct ArcTiles tiles, sprites;
	uint32_t hues[COLORS];
} hw;
static struct Arc6502Bus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The picture ---

static uint16_t tilePens[8][16], spritePens[8][16];
static uint16_t dots[WIDTH * 256];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = 256, .right = WIDTH };

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = (column & 31) | (row & 31) << 5 | (column & 32) << 5 | (row & 32) << 6;
	uint8_t const look = board.looks[at];
	enum { OTHER_HALF = 0x20 };
	return (struct ArcCell) { .tile = board.tiles[at] | (look & 0x1Fu) << 8 | (board.bank & OTHER_HALF ? 0u : 0x2000u), .pens = tilePens[look >> 5] };
}

static unsigned scrollNow(void) {
	return (board.high & 2u) << 7 | board.scroll;
}

static void lineDraw(unsigned line) {
	if (arcPictureSkipped) {
		return;
	}
	bool const turned = !(board.high & 1);
	unsigned const y = turned ? 255 - line : line, down = (board.bank & 0x40u) << 2 | board.scrollDown;
	unsigned across = scrollNow() + 4;
	if (arcMameLike) {                       // it scrolls strips of 16 lines of the map, but for the first two, as the program had it in the blank
		unsigned const strip = ((y + down) & 511) / 16;
		across = strip < 2 ? 0 : board.strips[strip - 2];
	}
	canvas.top = (int) y, canvas.bottom = (int) y + 1;
	arcMap(&canvas, &hw.tiles, 64, 64, across, down, false, false, cell);
	for (const uint8_t* s = board.ram + OBJECTS_AT; s < board.ram + OBJECTS_AT + OBJECTS; s += 4) {
		int const x = ((s[3] + 8) & 0xFF) - 7, top = 240 - s[0];
		uint32_t const tile = s[2] | (s[1] & 7u) << 8;
		const uint16_t* const pens = spritePens[s[1] >> 3 & 7];
		bool const tall = s[1] & 0x80, flip = !(s[1] & 0x40);
		if (tall) {
			arcDraw(&canvas, &hw.sprites, tile, pens, flip, false, x, top - 16);
		}
		arcDraw(&canvas, &hw.sprites, tile + tall, pens, flip, false, x, top);
	}
	uint32_t* const out = arcPicture + (line - TOP) * WIDTH;
	for (unsigned x = 0; x < WIDTH; x++) {
		out[x] = hw.hues[dots[y * WIDTH + (turned ? 255 - x : x)]];
	}
}

static void colorsMake(void) {
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const at = i < COLORS / 2 ? (board.high >> 2 & 7u) * 0x80 + i : 0x400 + (board.high >> 5) * 0x80u + i - COLORS / 2;
		uint32_t const two = hw.proms[at], blue = hw.proms[0x800 + at] & 15;
		hw.hues[i] = ((two & 15) << 16 | (two >> 4) << 8 | blue) * 17;
	}
}

// --- The 6502's bus ---

static void banksMap(void) {
	arc6502Map(&bus, 0x4000, 0x7FFF, hw.program + 0x4000 * (board.bank & 1), NULL);
}

static bool isBlank(void) {
	int64_t const cycle = board.cpu.clock - 1;  // (its clock has the cycle of the read in it already)
	return !isOver(&board.clock, cycle, (LINES - HEIGHT) * TICKS_LINE, DOTS) || isThere(&board.clock, cycle, TICKS_FRAME, DOTS);
}

static uint8_t readOther(uint16_t a) {
	enum { IN_BLANK = 8 };
	unsigned const n = a - 0x1000u;
	uint8_t const data = n < PORTS ? (uint8_t) *hw.port[n] : 0;
	return n == SYSTEM ? (uint8_t) ((data & ~IN_BLANK) | (isBlank() ? IN_BLANK : 0)) : data;
}

static void writeOther(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x1008: board.high = data; colorsMake(); break;
	case 0x1009: board.bank = data; banksMap(); break;
	case 0x100A: board.cpu.cpu.nmi = false; break;
	case 0x100B: board.cpu.cpu.irq = 0; break;
	case 0x100C: board.scroll = data; break;
	case 0x100D: decoSoundLatch(nowTicks(), data); break;
	case 0x100E: board.scrollDown = data; break;
	default: break;
	}
}

static const struct DecoPlace places[] = { { 0x8800, 0x8801, DECO_OPM }, { 0x9800, 0x9803, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoSound sounds = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .opm = YM_HERTZ, .oki = { OKI_HERTZ }, .latchNmi = true, .opmAsks = true, .stereo = true,
	.ramFrom = 0x8000, .ramSize = 0x800, .places = places, .count = sizeof(places) / sizeof(places[0]), .opmGain = 0.60, .okiGain = { 1.0 } };

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("fg_tiles"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites) {
		return false;
	}
	uint32_t const half = (uint32_t) (sprites->size / 2) * 8;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .count = (uint32_t) (tiles->size / 32), .plane = { 0, 2, 4, 6 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 4, .step = 64 * 8, .count = half / (64 * 8), .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i % 8] = i % 8 / 2 * 64 + 1 - i % 2, tile.y[i % 8] = i % 8 * 8;
		sprite.x[i] = i / 4 * 128 + 3 - i % 4, sprite.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.sprites, sprites, &sprite);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc6502Loaded(&board.cpu);
	clocksSet();
	board.clock.rest %= board.clock.base;
	banksMap();
	colorsMake();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "P3", "P4" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki"),
		*const proms = arcMemory("color_proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !player || player->size < 0x8000 || !samples || !proms || proms->size < 0x1000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.program = program->data, hw.proms = proms->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 8 * 16; i++) {
		tilePens[i / 16][i % 16] = (uint16_t) i;
		spritePens[i / 16][i % 16] = i % 16 ? (uint16_t) (COLORS / 2 + i) : ARC_CLEAR;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6502Map(&bus, 0x0000, RAM - 1, board.ram, board.ram);
	arc6502Map(&bus, MAP_AT, MAP_AT + MAP - 1, board.tiles, board.tiles);
	arc6502Map(&bus, MAP_AT + MAP, MAP_AT + 2 * MAP - 1, board.looks, board.looks);
	arc6502Map(&bus, 0x8000, 0xFFFF, program->data + 0x8000, NULL);

	struct DecoSound sound = sounds;
	sound.program = player->data, sound.samples[0] = samples;
	decoSoundLoad(&sound, CRYSTAL);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0 };
	arcWatched[1] = (struct ArcWork) { board.tiles, MAP, MAP_AT };
	arcWatched[2] = (struct ArcWork) { board.looks, MAP, MAP_AT + MAP };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	banksMap();
	colorsMake();
	arc6502Power(&board.cpu, &bus);
	board.cpu.event = INT64_MAX;
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

// From one blank's start to the next. The counter of the lines asks for an interrupt where its fourth bit goes up, and is 8 ahead.
static void frame(void) {
	enum { NMI_LINE = 240, LAST_IRQ_LINE = 264, FIRST_STRIP = 255 };
	clocksSet();
	for (unsigned i = 0; i < LINES; i++) {
		unsigned const line = (i + BOTTOM) % LINES;
		board.late = board.late && line;
		if (!board.late) {
			if ((line && line <= NMI_LINE && line % 16 == 0) || line == LAST_IRQ_LINE) {
				board.cpu.cpu.irq = 1;
			}
			if (line == NMI_LINE) {
				board.cpu.cpu.nmi = true;
			}
			if (line <= FIRST_STRIP && FIRST_STRIP - line < STRIPS) {
				board.strips[FIRST_STRIP - line] = (uint16_t) (scrollNow() + 4);
			}
		}
		uint64_t const to = (uint64_t) (i + 1) * TICKS_LINE;
		arc6502Run(&board.cpu, &bus, cyclesBefore6502(&board.clock, to, DOTS));
		decoSoundTo(to);
		if (line >= TOP && line < BOTTOM) {
			lineDraw(line);
		}
	}
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(TICKS_FRAME, sums));
	arc6502Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.cpu.event = INT64_MAX;
}

static void mode(void) {
}

const struct ArcBoard vballBoard = { "Technos' 6502 board of 1988", load, unload, power, frame, mode };
