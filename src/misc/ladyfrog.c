/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/ladyfrog.cpp (BSD-3-Clause). */

// Alfa Tecnology's board of 1990, made after Taito's of 1984 to 1986: a Z80, a map whose columns scroll by themselves, 32 objects in the order that a
// list gives them, and Taito's sound (taito/tones.h) without its volume chips. Its screen is seen in a mirror.

#include "ladyfrog.h"
#include "../taito/tones.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 4000000, CYCLES_FRAME = 510 * 262 / 2, WIDTH = 256, HEIGHT = 224, TOP = 16, DOWN = 15,
	LOW = 0x900, OBJECTS = 0x100, LOOKS = 0x80, SCROLLS = 0xA0, RAM = 0x2000, COLORS = 0x200, MAP = 0x80,
};
enum Port { DSW1, DSW2, INPUTS, SYSTEM, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct Tones sound;
	uint8_t low[LOW];                              // C000 to C8FF: the map from C080 on
	uint8_t objects[OBJECTS];                      // DC00 to DCFF: 32 of four bytes, their order from 80 on, and the columns' scrolls from A0 on
	uint8_t ram[RAM], shades[2 * COLORS];          // two halves of 256 colors: their low bytes, then their high ones
	uint8_t half, tiles, late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects;
	unsigned first;                                // the objects' first tile
} hw;
static struct ArcZ80Bus bus;
static const struct TonesWiring tones = {
	.places = {
		{ 0xC802, 2, TONES_PSG, 0 }, { 0xC900, 14, TONES_OKI, 0 }, { 0xD000, 1, TONES_LATCH, 0 }, { 0xD200, 1, TONES_NMI_ON, 0 },
		{ 0xD400, 1, TONES_NMI_OFF, 0 }, { 0xD600, 1, TONES_DAC, 0 },
	},
	.programEnd = 0xBFFF, .ram = 0xC000, .psgs = 1, .psgLoud = 0.15, .dacLoud = 0.25, .every = CPU_HERTZ / 120,
};

static uint8_t readOther(uint16_t at) {
	if (at >= 0xC800 && at < 0xC880) {
		return board.low[at - 0xC000];
	} else if (at >= 0xDD00 && at < 0xDF00) {
		return board.shades[board.half * COLORS + at - 0xDD00];
	}
	switch (at) {
	case 0xD400:
		tonesTo((uint64_t) arcZ80Now());
		return tonesRead();
	case 0xD401:
		tonesTo((uint64_t) arcZ80Now());
		return (uint8_t) (0xFD | board.sound.fromFull << 1);
	case 0xD800: return (uint8_t) *hw.port[DSW1];
	case 0xD801: return (uint8_t) *hw.port[DSW2];
	case 0xD804: return (uint8_t) *hw.port[INPUTS];
	case 0xD806: return (uint8_t) *hw.port[SYSTEM];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xC800 && at < 0xC880) {
		board.low[at - 0xC000] = data;
	} else if (at >= 0xDD00 && at < 0xDF00) {
		board.shades[board.half * COLORS + at - 0xDD00] = data;
	} else if (at == 0xD000) {
		board.tiles = (data >> 3 & 3) ^ 3;
	} else if (at == 0xD400) {
		tonesTo((uint64_t) arcZ80Now());
		tonesWrite(data);
	} else if (at == 0xD403) {
		tonesTo((uint64_t) arcZ80Now());
		tonesHold(data & 1);
	} else if (at == 0xDF03) {
		board.half = data >> 5 & 1;
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	for (unsigned column = 0; column < 32; column++) {
		for (unsigned y = 0; y < HEIGHT; y++) {
			unsigned const row = (y + TOP - DOWN + board.objects[SCROLLS + column]) & 0xFF;
			const uint8_t* const at = board.low + MAP + (row / 8 * 32 + column) * 2;
			unsigned const tile = at[0] | (at[1] & 0xC0u) << 2 | (at[1] & 0x30u) << 6 | board.tiles * 0x1000u;
			const uint8_t* const line = hw.tiles.dots + tile % hw.tiles.count * 64 + (7 - row % 8) * 8;
			for (unsigned x = 0; x < 8; x++) {
				dots[y * WIDTH + column * 8 + x] = (uint16_t) ((at[1] & 15) * 16 + line[x]);
			}
		}
	}
	for (int i = 0x1F; i >= 0; i--) {
		const uint8_t* const o = board.objects + (board.objects[LOOKS + i] & 0x1F) * 4;
		uint16_t pens[16];
		for (unsigned p = 0; p < 16; p++) {
			pens[p] = p == 15 ? ARC_CLEAR : (uint16_t) (256 + (o[1] & 15) * 16 + p);
		}
		for (int x = o[3]; x >= -15; x -= 256) {   // (one that leaves the picture comes in again on the other side)
			arcDraw(&canvas, &hw.objects, o[2] + ((o[1] & 0x10u) << 4) + hw.first, pens, o[1] >> 6 & 1, o[1] >> 7, x, 238 - o[0] - TOP);
		}
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const at = (i & 0x100) * 2 + (i & 0xFF), raw = board.shades[at] | (unsigned) board.shades[at + 0x100] << 8;
		colors[i] = ((raw & 15) << 16 | (raw >> 4 & 15) << 8 | (raw >> 8 & 15)) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
	for (unsigned y = 0; y < HEIGHT / 2 && !arcMameLike; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t *const a = arcPicture + y * arcOutput.width + x, *const b = arcPicture + (HEIGHT - 1 - y) * arcOutput.width + x, kept = *a;
			*a = *b, *b = kept;
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	tonesLoaded();
	board.half &= 1, board.tiles &= 3, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "INPUTS", "SYSTEM" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory("gfx1");
	uint32_t const half = tiles ? tiles->size * 4 : 0;
	struct ArcLayout small = { 8, 8, 4, half / 128, 128, { half, half + 4, 0, 4 }, { 3, 2, 1, 0, 11, 10, 9, 8 }, { 0 } };
	struct ArcLayout large = { 16, 16, 4, half / 512, 512, { half, half + 4, 0, 4 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = small.x[i % 8] + i / 8 * 128, large.y[i] = i % 8 * 16 + i / 8 * 256;
		small.y[i % 8] = i % 8 * 16;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xC000 || !sound || sound->size < 0x10000 || !half || !arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.objects, tiles, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.first = strcmp(arcGame.set->machine, "toucheme") ? 0x800 : 0;
	tonesWire(&board.sound, &tones, sound->data, CPU_HERTZ);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.low, board.low);
	arcZ80Map(&bus, 0xDC00, 0xDCFF, board.objects, board.objects);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CPU_HERTZ / CYCLES_FRAME;
	arcOutput.soundRate = TONES_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.low + MAP, 0x800, 0xC080 };
	arcWatched[2] = (struct ArcWork) { board.objects, OBJECTS, 0xDC00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	tonesPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late, board.late = 0;
	arcZ80Run(&board.cpu, &bus, CYCLES_FRAME);
	show();
	arcSoundFinish(sums, tonesFrame(CYCLES_FRAME, sums));
	arcZ80Frame(&board.cpu, CYCLES_FRAME);
}

static void mode(void) {
}

const struct ArcBoard ladyfrogBoard = { "Alfa Tecnology's board of 1990", load, unload, power, frame, mode };
