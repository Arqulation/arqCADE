/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m80.cpp (BSD-3-Clause). */

// Irem's M80 of 1989: a Z80 with one map of 64 by 32 tiles that doesn't scroll, 512 dots across, and the M72's sound (z80sound.h).

#include "m80.h"
#include "../tiles.h"
#include "z80sound.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000,           // a tick: a dot, half the crystal's
	LINE = 768, LINES = 284, BLANK = 256, TICKS_FRAME = LINE * LINES, WIDTH = 512, HEIGHT = 256,
	WORK = 0x2000, MAP = 0x1000, COLORS = 0x300, SOUND_RAM = 0x300, BANK = 0x4000, BANKS = 8,
};
enum Port { PLAYER1, PLAYER2, COINS, SWITCHES1, SWITCHES2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t work[WORK], map[MAP], colors[COLORS], soundRam[SOUND_RAM];
	uint8_t bank;                    // of the program, and bits 3 to 5 of the tiles
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	struct ArcTiles tiles;
	uint16_t pens[16][16];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDTH];

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t* const at = board.map + (row * 64 + column) * 2;
	return (struct ArcCell) { at[0] | (at[1] & 15u) << 8 | (board.bank & 0x38u) << 9, hw.pens[at[1] >> 4], false, false };
}

static void draw(void) {
	bool const turned = !(*hw.port[SWITCHES2] & 1);  // (the switch alone turns the picture round)
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[256];
	for (unsigned i = 0; i < 256; i++) {
		uint32_t const rgb = (board.colors[i] & 31u) << 16 | (board.colors[0x100 + i] & 31u) << 8 | (board.colors[0x200 + i] & 31u);
		colors[i] = rgb << 3 | (rgb >> 2 & 0x070707);
	}
	arcCanvasStart(&c, 0);
	arcMap(&c, &hw.tiles, 64, 32, 0, 0, turned, turned, cell);
	arcCanvasShow(&c, 0, 0, colors);
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t address) {
	return address >= 0xC800 && address < 0xCB00 ? board.colors[address - 0xC800] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xC800 && address < 0xCB00) {
		board.colors[address - 0xC800] = data;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + (board.bank & (BANKS - 1)) * BANK, NULL);
}

static uint8_t portIn(uint16_t port) {
	static const uint8_t which[] = { SWITCHES1, SWITCHES2, PLAYER1, PLAYER2, COINS };
	port &= 0xFF;
	return port < PORTS ? (uint8_t) *hw.port[which[port]] : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 1) {
		z80SoundSend(arcTicks(&board.clock, arcZ80Now()), data);
	} else if (port == 2) {
		board.bank = data;
		bankSet();
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) Z80SOUND_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= BASE_HERTZ, board.late &= 1;
	arcZ80Loaded(&board.cpu);
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "COIN", "DSW1", "DSW2" };
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const samples = arcMemory("m72");
	const struct ArcMemory* const tiles = arcMemory("tiles");
	uint32_t const half = tiles ? tiles->size / 2 * 8 : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { 0, 4, half, half + 4 } };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i / 4 * 64 + i % 4, l.y[i] = i * 8;
	}
	if (!program || program->size < BANKS * BANK || !sound || sound->size < 0x4000 || !samples || !arcTilesLoad(&hw.tiles, tiles, &l)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.program = program->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.pens[i >> 4][i & 15] = (uint16_t) i;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0xD000, 0xDFFF, board.map, board.map);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.work, board.work);
	bankSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.colors, COLORS, 0xC800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	z80SoundLoad(&(struct Z80SoundWires) { .chip = 0x00, .latch = 0x80, .heard = 0x83, .place = 0x80, .shift = 2, .sample = 0x84, .dac = 0x82,
		.fm = 0.5, .voice = 0.25, .hertz = Z80SOUND_HERTZ }, samples, BASE_HERTZ, 2 * LINE);
	arcZ80Map(&z80SoundBus, 0x0000, 0x3FFF, sound->data, NULL);
	arcZ80Map(&z80SoundBus, 0xFD00, 0xFFFF, board.soundRam, board.soundRam);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF, board.cpu.event = INT64_MAX;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
	z80SoundPower(LINE * (arcMameLike ? LINES - BLANK + 1u : 1u));
	bankSet();
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	z80SoundFrame(TICKS_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard m80Board = { "Irem's M80", load, unload, power, frame, mode };
