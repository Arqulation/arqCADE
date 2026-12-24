/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gametron/gotya.cpp (BSD-3-Clause). */

// T.I.C.'s board of 1981: a Z80, a map that scrolls sideways between two strips of characters that don't, and six objects. A speech chip with its own
// processor plays all its sounds; what it does isn't known, so they are recordings.

#include "gotya.h"
#include "../samples.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, CYCLES_FRAME = 3072000 / FRAMES, MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES,
	WIDTH = 288, HEIGHT = 224, TOP = 16, RAM = 0x1000, MAP = 0x800, SIDES = 0x400, OBJECTS = 0x3E0, COLORS = 32, PENS = 64,
};
enum Port { P1, P2, DSW, PORTS };
enum Control { FAR = 1, TURNED = 2 };

static struct {
	struct ArcZ80 cpu;
	struct ArcSamples samples;
	uint8_t ram[RAM], map[MAP], shades[MAP], sides[SIDES];  // the last: the strips, and the objects from 3E0 on
	uint8_t control, scroll;
	uint8_t theme;                                 // the tune that repeats is on
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects;
	uint32_t colors[COLORS];
	uint8_t pens[PENS];
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream records;

static const char* const sounds[] = { "01", "02", "03", "05", "06", "07", "08", "0a", "0b", "10", "11", "12", "13", "14", "15", "16", "17", "18", "19", "1a", NULL };
static uint8_t const commands[] = { 0x01, 0x02, 0x03, 0x05, 0x06, 0x07, 0x08, 0x0A, 0x0B, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A };
static uint8_t const channels[] = { 0, 1, 2, 2, 3, 3, 0, 0, 0, 3, 3, 0, 3, 3, 3, 3, 3, 3, 3, 3 };

static void heard(void) {
	unsigned const until = (unsigned) (arcZ80Now() * MIX_HERTZ / (CYCLES_FRAME * FRAMES)), upTo = until < SAMPLES ? until : SAMPLES;
	if (records.count < upTo + 1) {
		arcSamplesTo(&board.samples, upTo + 1 - records.count, MIX_HERTZ, &records);
	}
}

static void say(uint8_t command) {
	heard();
	if (!command) {
		arcSampleStop(&board.samples, 0);
		board.theme = 0;
		return;
	}
	for (unsigned i = 0; i < sizeof(commands); i++) {
		bool const theme = command == 8;
		if (commands[i] == command && !(theme && board.theme)) {
			arcSampleStart(&board.samples, channels[i], i, theme);
			board.theme = channels[i] ? board.theme : theme;
		}
	}
}

static uint8_t readOther(uint16_t at) {
	return at >= 0x6000 && at < 0x6000 + PORTS ? (uint8_t) *hw.port[at & 3] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x6004:
		board.control = data;
		break;
	case 0x6005:
		say(data);
		break;
	case 0x6006:
		board.scroll = data;
		break;
	default:                                       // (6007: the watchdog)
		break;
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

static const uint16_t* pensOf(unsigned color, bool clear) {
	static uint16_t pens[4];
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = clear && !i ? ARC_CLEAR : hw.pens[(color & 15) * 4 + i];
	}
	return pens;
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = (31 - row) * 32 + (~column & 31) + (column < 32 ? 0x400 : 0);
	return (struct ArcCell) { board.map[at], pensOf(board.shades[at], false), false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.control & TURNED;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 32, (0u - board.scroll - (board.control & FAR) * 256u - 16) & 0x1FF, TOP, turned, turned, cell);
	for (unsigned i = OBJECTS + 2; i < OBJECTS + 0x0E; i += 2) {
		const uint8_t* const o = board.sides + i;
		arcDraw(&canvas, &hw.objects, o[1] >> 2, pensOf(o[0x11], true), turned, turned, 256 - o[0x10] + (o[1] & 1) * 256, (turned ? 240 - o[0] : o[0]) - TOP);
	}
	static uint8_t const strips[6][2] = { { 0, 1 }, { 1, 0 }, { 2, 2 }, { 33, 13 }, { 35, 14 }, { 34, 15 } };  // where, and which column
	for (unsigned i = 0; i < 6; i++) {
		int const x = (turned ? 35 - strips[i][0] : strips[i][0]) * 8;
		for (int row = 0; row < 30; row++) {
			const uint8_t* const at = board.sides + row * 32 + strips[i][1];
			arcDraw(&canvas, &hw.tiles, at[0], pensOf(at[0x10], false), turned, turned, x, (turned ? row : 31 - row) * 8 - TOP);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcStreamLoaded(&records);
	board.theme &= 1, board.late &= 1;
}

static void unload(void) {
	arcSamplesFree();
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	static struct ArcLayout const small = { 8, 8, 2, 0x100, 128, { 0, 4 }, { 0, 1, 2, 3, 64, 65, 66, 67 }, { 56, 48, 40, 32, 24, 16, 8, 0 } };
	static struct ArcLayout const large = { 16, 16, 2, 0x40, 512, { 0, 4 }, { 0, 1, 2, 3, 192, 193, 194, 195, 128, 129, 130, 131, 64, 65, 66, 67 },
		{ 312, 304, 296, 288, 280, 272, 264, 256, 56, 48, 40, 32, 24, 16, 8, 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("chars"), *const objects = arcMemory("sprites"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !tiles || tiles->size < 0x1000 || !objects || objects->size < 0x1000 || !proms || proms->size < COLORS + PENS
			|| !arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static struct ArcWire const wires[3] = { { 3, { 1000, 470, 220 }, 0, 0 }, { 3, { 1000, 470, 220 }, 0, 0 }, { 2, { 470, 220 }, 0, 0 } };
	uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = (uint32_t) levels[0][bits & 7] << 16 | (uint32_t) levels[1][bits >> 3 & 7] << 8 | levels[2][bits >> 6];
	}
	for (unsigned i = 0; i < PENS; i++) {
		hw.pens[i] = proms->data[COLORS + i] & 7;
	}
	arcSamplesLoad("thehand", sounds, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x5000, 0x5FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.map, board.map);
	arcZ80Map(&bus, 0xC800, 0xCFFF, board.shades, board.shades);
	arcZ80Map(&bus, 0xD000, 0xD3FF, board.sides, board.sides);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x5000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.shades, MAP, 0xC800 };
	arcWatched[3] = (struct ArcWork) { board.sides, SIDES, 0xD000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&records);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcSamplesPower(&board.samples);
	arcStreamSet(&records, MIX_HERTZ, MIX_HERTZ, 1);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, CYCLES_FRAME);
	show();
	if (records.count < SAMPLES + 1) {
		arcSamplesTo(&board.samples, SAMPLES + 1 - records.count, MIX_HERTZ, &records);
	}
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&records, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, CYCLES_FRAME);
}

static void mode(void) {
}

const struct ArcBoard gotyaBoard = { "T.I.C.'s board of 1981", load, unload, power, frame, mode };
