/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/amspdwy.cpp (BSD-3-Clause). */

// Enerdyne's board of 1987: two Z80s at 3 MHz, one map, 64 objects, a YM2151, and the tracks in a ROM that is read like ports

#include "amspdwy.h"
#include "../tiles.h"
#include "../ym2151.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: a clock of the two Z80s and the YM2151
	HERTZ = 3000000, FRAMES = 60, TICKS_FRAME = HERTZ / FRAMES, WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x800, SOUND_RAM = 0x2000, MAP = 0x400, OBJECTS = 0x100, SHADES = 32,
};
enum Port { DSW1, DSW2, WHEEL1, WHEEL2, PEDALS, TURN1, TURN2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct Ym2151 opm;
	uint8_t ram[RAM], soundRam[SOUND_RAM], map[MAP], colors[MAP], more[MAP], objects[OBJECTS], shades[SHADES];
	uint16_t wheel[2];                             // where each wheel was when it was read last,
	uint8_t told[2];                               // and what was told of it
	uint8_t turned, late, latch, full;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* tracks;
	size_t tracksSize;
	struct ArcTiles tiles;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream fm;

// --- The second Z80 and its chip ---

static void pins(void) {
	board.sound.irq = ym2151Irq(&board.opm, board.opm.at);
	board.sound.event = ym2151Next(&board.opm);
}

static void event(int64_t now) {
	ym2151To(&board.opm, now, &fm);
	pins();
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0x9000) {
		board.full = 0;
		return board.latch;
	} else if (at == 0xA000 || at == 0xA001) {
		int64_t const now = arcZ80Now();
		ym2151To(&board.opm, now, &fm);
		uint8_t const data = ym2151Read(&board.opm, at & 1, now);
		pins();
		return data;
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0xA000 || at == 0xA001) {
		ym2151To(&board.opm, arcZ80Now(), &fm);
		ym2151Write(&board.opm, at & 1, data);
		pins();
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void level(void) {
}

static void soundTo(int64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, ticks);
}

// --- The first Z80's bus ---

// Bit 4 says which way the wheel was turned last, the lowest four how far it is that way from where it started.
static uint8_t wheelRead(unsigned player) {
	uint16_t const at = (uint16_t) *hw.port[TURN1 + player];
	if (at != board.wheel[player]) {
		board.told[player] = (uint8_t) (at > board.wheel[player] ? at & 15 : (-at & 15) | 0x10);
		board.wheel[player] = at;
	}
	return (uint8_t) (board.told[player] | *hw.port[WHEEL1 + player]);
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA000: return (uint8_t) *hw.port[DSW1];
	case 0xA400: return (uint8_t) *hw.port[DSW2];
	case 0xA800: return wheelRead(0);
	case 0xAC00: return wheelRead(1);
	case 0xB400: {
		int64_t const now = arcZ80Now();
		soundTo(now);
		ym2151To(&board.opm, now, &fm);
		uint8_t const data = ym2151Read(&board.opm, 1, now);
		pins();
		return (uint8_t) ((data & ~0x30) | *hw.port[PEDALS]);
	}
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8000 && at < 0x8000 + SHADES) {
		board.shades[at - 0x8000] = data;
	} else if (at == 0xA400) {
		board.turned ^= 1;
	} else if (at == 0xB400) {
		soundTo(arcZ80Now());
		board.latch = data;
		board.sound.nmi |= !board.full;
		board.full = 1;
	}
}

static uint8_t in(uint16_t port) {
	return port < hw.tracksSize ? hw.tracks[port] : 0;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const at = column * 32 + 31 - row, color = board.colors[at];
	for (unsigned i = 0; i < 4; i++) {
		pens[i] = (uint16_t) ((color & 7) * 4 + i);
	}
	return (struct ArcCell) { board.map[at] | (color & 0x18) << 5, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	bool const turned = board.turned && arcMameLike;  // (the table's picture isn't turned round for the second player here)
	uint32_t colors[SHADES];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, TOP, turned, turned, cell);
	for (const uint8_t* o = board.objects; o < board.objects + OBJECTS; o += 4) {
		uint16_t pens[4] = { ARC_CLEAR };
		for (unsigned i = 1; i < 4; i++) {
			pens[i] = (uint16_t) ((o[3] & 7) * 4 + i);
		}
		int const x = turned ? 255 - o[1] - 8 : o[1], y = turned ? 255 - o[0] - 8 : o[0];
		arcDraw(&canvas, &hw.tiles, o[2] | (o[3] & 8u) << 5, pens, !(o[3] & 0x80) == turned, !(o[3] & 0x40) == turned, x, y - TOP);
	}
	for (unsigned i = 0; i < SHADES; i++) {
		unsigned const raw = (uint8_t) ~board.shades[i], r = raw & 7, g = raw >> 3 & 7, b = raw >> 6;
		colors[i] = (r << 5 | r << 2 | r >> 1) << 16 | (g << 5 | g << 2 | g >> 1) << 8 | b * 0x55;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym2151Loaded(&board.opm);
	arcStreamLoaded(&fm);
	board.told[0] &= 0x1F, board.told[1] &= 0x1F;
	board.turned &= 1, board.late &= 1, board.full &= 1;
	pins();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "WHEEL1", "WHEEL2", "IN0", "AN1", "AN2" };
	static struct ArcLayout const layout = { 8, 8, 2, 0x400, 64, { 0, 0x10000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tracks = arcMemory("tracks"), *const tiles = arcMemory("gfx1");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !sound || sound->size < 0x8000 || !tracks || !tiles || tiles->size < 0x4000 || !arcTilesLoad(&hw.tiles, tiles, &layout)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.tracks = tracks->data, hw.tracksSize = tracks->size;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = nowhere, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.map, board.map);
	arcZ80Map(&bus, 0x9400, 0x97FF, board.map, board.map);
	arcZ80Map(&bus, 0x9800, 0x9BFF, board.colors, board.colors);
	arcZ80Map(&bus, 0x9C00, 0x9FFF, board.more, board.more);
	arcZ80Map(&bus, 0xC000, 0xC0FF, board.objects, board.objects);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = level, soundBus.event = event;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xC000, 0xDFFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) HERTZ / YM2151_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.colors, MAP, 0x9800 };
	arcWatched[3] = (struct ArcWork) { board.objects, OBJECTS, 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.vector = board.sound.vector = 0xFF;
	ym2151Power(&board.opm);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 1);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	pins();
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	show();
	soundTo(TICKS_FRAME);
	ym2151To(&board.opm, TICKS_FRAME, &fm);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
	arcZ80Frame(&board.sound, TICKS_FRAME);
	ym2151Frame(&board.opm, TICKS_FRAME);
	pins();
}

static void mode(void) {
}

const struct ArcBoard amspdwyBoard = { "Enerdyne's board of 1987", load, unload, power, frame, mode };
