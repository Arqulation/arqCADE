/* Copyright (c) David Haywood, Farfetch'd
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tch/speedspn.cpp (BSD-3-Clause). */

// TCH's board of 1994, upside down in its cabinet: two Z80s, a map, objects, and an MSM6295

#include "speedspn.h"
#include "../capcom/capsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 6000000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, WIDTH = 384, HEIGHT = 240, LEFT = 64, TOP = 8,
	MAP = 0x1000, OBJECTS = 0x1000, LOOKS = 0x800, SHADES = 0x800, COLORS = SHADES / 2, RAM = 0x2000, BANKS = 9, OKI_BANK = 0x20000,
};
enum Port { SYSTEM, P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct CapSound sound;
	struct ArcZ80 cpu;
	uint8_t ram[RAM], map[MAP], looks[LOOKS], objects[OBJECTS], shades[SHADES];
	uint8_t bank, view, dark, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	struct CapSoundWiring wiring;
	struct ArcTiles tiles, objects;
} hw;
static struct ArcZ80Bus bus;

static void banksSet(void) {
	static uint32_t const at[BANKS] = { 0x28000, 0x14000, 0x1C000, 0x54000, 0x48000, 0x3C000, 0x18000, 0x4C000, 0x50000 };
	uint8_t* const seen = board.view ? board.objects : board.map;
	arcZ80Map(&bus, 0xC000, 0xFFFF, hw.program + at[board.bank], NULL);
	arcZ80Map(&bus, 0x9000, 0x9FFF, seen, seen);
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t in(uint16_t port) {
	unsigned const at = port & 0xFF;
	return at >= 0x10 && at < 0x10 + PORTS ? (uint8_t) *hw.port[at - 0x10] : 0;
}

static void out(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x07:
		board.dark = data & 1;
		break;
	case 0x12:
		board.bank = data < BANKS ? data : 0;
		banksSet();
		break;
	case 0x13:
		capSoundTo((uint64_t) arcZ80Now());
		capSoundWrite(0, data);
		break;
	case 0x17:
		board.view = data & 1;
		banksSet();
		break;
	default:
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x9000) {
		capSoundOkiBank(((data & 3u) * OKI_BANK - OKI_BANK) & 0x7FFFF);
	}
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	unsigned const at = column * 32 + row;
	uint8_t const look = board.looks[at ^ 0x400];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = (uint16_t) ((look & 0x3F) * 16 + i);
	}
	return (struct ArcCell) { board.map[2 * at + 1] | (uint32_t) board.map[2 * at] << 8, pens, look & 0x80, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, COLORS);               // black
	if (!board.dark) {
		arcMap(&canvas, &hw.tiles, 64, 32, 0x100 + LEFT, TOP, false, false, cell);
		for (const uint8_t* o = board.objects; o < board.objects + OBJECTS && (o[2] || !o[0]); o += 4) {
			uint16_t pens[16];
			for (unsigned i = 0; i < 16; i++) {
				pens[i] = i < 15 ? (uint16_t) ((o[2] & 15) * 16 + i) : ARC_CLEAR;
			}
			arcDraw(&canvas, &hw.objects, o[1] | (o[2] >> 5) * 0x100u, pens, false, false, 0x1F8 - (o[0] | (o[2] & 0x10) << 4) - LEFT, o[3] - TOP);
		}
	}
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const low = board.shades[2 * i], high = board.shades[2 * i + 1];
		colors[i] = ((high & 15u) << 16 | (low & 0xF0u) << 4 | (low & 15u)) * 0x11;
	}
	colors[COLORS] = 0;
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	capSoundLoaded();
	board.bank = board.bank < BANKS ? board.bank : 0;
	board.view &= 1, board.dark &= 1, board.late &= 1;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	static struct ArcLayout const small = { 8, 8, 4, 0x4000, 64, { 0x200000, 0x300000, 0, 0x100000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 56, 48, 40, 32, 24, 16, 8, 0 } };
	struct ArcLayout large = { 16, 16, 4, 0x800, 512, { 4, 0, 0x100004, 0x100000 }, { 267, 266, 265, 264, 259, 258, 257, 256, 11, 10, 9, 8, 3, 2, 1, 0 }, { 0 } };
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const objects = arcMemory("sprites");
	for (unsigned i = 0; i < 16; i++) {
		large.y[i] = (15 - i) * 16;
	}
	return tiles && tiles->size >= 0x80000 && objects && objects->size >= 0x40000 && arcTilesLoad(&hw.tiles, tiles, &small) && arcTilesLoad(&hw.objects, objects, &large);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" };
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
	hw.program = program->data;
	hw.wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OKI, .hertz = BASE_HERTZ, .chipHertz = 1122000, .programEnd = 0x7FFF, .ram = 0x8000, .latches = 1, .latch = { 0xA000 }, .chip = { 0x9800 },
		.waits = true, .oki = 1.0, .voices = { voices->data, 0x80000, OKI_BANK }, .write = soundWrite,
	};
	capSoundWire(&board.sound, &hw.wiring, sound->data, BASE_HERTZ);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.shades, board.shades);
	arcZ80Map(&bus, 0x8800, 0x8FFF, board.looks, board.looks);
	arcZ80Map(&bus, 0xA000, 0xBFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xA000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.objects, OBJECTS, 0x9000 };
	arcWatched[3] = (struct ArcWork) { board.looks, LOOKS, 0x8800 };
	arcWatched[4] = (struct ArcWork) { board.shades, SHADES, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	capSoundPower();
	board.sound.oki.bank = -OKI_BANK & 0x7FFFF;
	banksSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arcZ80Frame(&board.cpu, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard speedspnBoard = { "TCH's board of 1994", load, unload, power, frame, mode };
