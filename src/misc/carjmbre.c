/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's omori/carjmbre.cpp (BSD-3-Clause). */

// Omori's board of 1983: a Z80, a map with some characters in front of the 24 objects, and a second Z80 with two PSGs

#include "carjmbre.h"
#include "../classic/resnet.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: cycles of the first Z80, two of the second's
	FRAMES = 60, TICKS_FRAME = 3072000 / FRAMES, TICKS_STEP = 16, STEPS_SAMPLE = 4, SAMPLES = 800,
	WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x800, MAP = 0x800, OBJECTS = 0x100, USED = 0x60, SOUND_RAM = 0x800, COLORS = 64, CHIPS = 2,
};
enum Port { IN1, IN2, DSW, PORTS };
enum Latch { ASKS = 0x08, BACK = 0x60, TURNED = 0x80 };

static struct {
	struct ArcZ80 cpu, sound;
	struct Psg psg[CHIPS];
	uint8_t ram[RAM], map[MAP], objects[OBJECTS], soundRam[SOUND_RAM];
	uint8_t latch, command, late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static struct PsgWiring const wiring = { .steps = STEPS_SAMPLE };

static void notesTo(unsigned n, int64_t ticks) {
	psgTo(&board.psg[n], &wiring, ticks / TICKS_STEP, &notes[n]);
}

static void soundTo(int64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, ticks / 2);
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	return !port ? board.command : port == 0x24 || port == 0x34 ? psgRead(&board.psg[port >> 4 & 1], &wiring) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	unsigned const n = port >> 4 & 1;
	if ((port & 0xEE) == 0x20) {                      // 20 and 21, 30 and 31
		if (port & 1) {
			notesTo(n, arcZ80Now() * 2);
			psgWrite(&board.psg[n], &wiring, data);
		} else {
			psgAddress(&board.psg[n], data);
		}
	}
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA000: return (uint8_t) *hw.port[IN1];
	case 0xA800: return (uint8_t) *hw.port[IN2];
	case 0xB800: return (uint8_t) *hw.port[DSW];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8800 && at < 0x8808) {
		board.latch = (uint8_t) ((board.latch & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
	} else if (at == 0xB800) {
		soundTo(arcZ80Now());
		board.command = data;
	}
}

// --- The picture ---

static const uint16_t* pensOf(unsigned color) {
	static uint16_t pens[4];
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = i ? (uint16_t) ((color & 15) * 4 + i) : ARC_CLEAR;
	}
	return pens;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t* const at = board.map + row * 32 + column;
	return (struct ArcCell) { at[0] | (at[0x400] & 0x80u) << 1, pensOf(at[0x400]), false, false };
}

// The first 64 characters of each half are in front of the objects: the score, and the table of the best.
static struct ArcCell frontCell(unsigned column, unsigned row) {
	static uint16_t const none[4] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	struct ArcCell c = cell(column, row);
	c.pens = c.tile & 0xC0 ? none : c.pens;
	return c;
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.latch & TURNED;
	arcCanvasStart(&canvas, (uint16_t) ((~(unsigned) board.latch & BACK) / (BACK & -BACK)));
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, turned, turned, cell);
	for (unsigned i = USED; i; i -= 4) {
		// The program puts the first at the end when it copies them, and this puts it back.
		const uint8_t* const o = board.objects + (i - 8 + USED) % USED;
		int const x = turned ? 233 - o[3] : o[3] - 7, y = turned ? o[0] + 1 : 241 - o[0];
		arcDraw(&canvas, &hw.objects, o[1], pensOf(o[2]), !(o[2] & 0x40) == turned, !(o[2] & 0x80) == turned, x, y - TOP);
	}
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, turned, turned, frontCell);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN1", "IN2", "DSW" };
	static struct ArcLayout const small = { 8, 8, 2, 0x200, 64, { 0x8000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout large = { 16, 16, 2, 0x100, 128, { 0x10000, 0 }, { 0 }, { 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const objects = arcMemory("gfx2");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i & 8) * 0x1000 + (i & 7), large.y[i] = i * 8;
	}
	if (!program || program->size < 0x8000 || !sound || sound->size < 0x1000 || !proms || proms->size < COLORS || !tiles || tiles->size < 0x2000 || !objects
			|| objects->size < 0x4000 || !arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static struct Net const net = { NET_TTL, NET_PLAIN, 5000, { { NET_NONE, 3, 0, 0, { 1000, 470, 220 } }, { NET_NONE, 3, 0, 0, { 1000, 470, 220 } },
		{ NET_NONE, 2, 0, 0, { 470, 220 } } } };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = (uint32_t) netLevel(&net, 0, bits & 7) << 16 | (uint32_t) netLevel(&net, 1, bits >> 3 & 7) << 8 | netLevel(&net, 2, bits >> 6);
	}
	netSpread(hw.colors, COLORS);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nowhereRead, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x9000, 0x97FF, board.map, board.map);
	arcZ80Map(&bus, 0x9800, 0x98FF, board.objects, board.objects);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nowhereRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0x0000, 0x0FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x1000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x2000, 0x27FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.objects, OBJECTS, 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	board.cpu.nmi |= !board.late && board.latch & ASKS;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	soundTo(TICKS_FRAME);
	show();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		notesTo(n, TICKS_FRAME);
		arcStreamMix(&notes[n], sums, SAMPLES);
		psgFrame(&board.psg[n], TICKS_FRAME / TICKS_STEP);
	}
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
	arcZ80Frame(&board.sound, TICKS_FRAME / 2);
}

static void mode(void) {
}

const struct ArcBoard carjmbreBoard = { "Omori's board of 1983", load, unload, power, frame, mode };
