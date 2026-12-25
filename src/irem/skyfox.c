/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/skyfox.cpp (BSD-3-Clause). How bright the PROMs' colors are: after its emu/video/resnet.cpp (BSD-3-Clause, Couriersud). */

// Jaleco's ER-8736 and ER-8737: a Z80 that no interrupt reaches (it looks at the blank), a second one with two YM2203s, 256 sprites of 8, 16 or 32 dots
// a side with 255 colors, and 4,096 stars, of which a ROM has the places and the colors. A coin is an NMI.

#include "skyfox.h"
#include "opnsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	HERTZ = 62650000, TICKS_FRAME = 1000000, TICKS_BLANK = 156625, MAIN_HERTZ = 4000000,  // (62.65 frames a second were measured; how long the blank is, wasn't)
	WIDTH = 320, HEIGHT = 224, LEFT = 0x60, TOP = 16, WHOLE_X = 512, WHOLE_Y = 256,
	SPRITES = 0x1000, SPRITE_BYTES = 0x400, STARS = 0x14E0, STAR_COUNT = 0x1000, SHAPE = 0x400, BLACK = 0xFF,
};
enum Port { INPUTS, DSW0, DSW1, DSW2, COINS, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t control, coins;
	uint8_t spare[6];
	uint8_t ram[0x2000];             // the sprites and the places of the stars' groups among it
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* stars;
	struct ArcTiles tiles;
	uint32_t colors[256];
	uint16_t pens[256];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[WHOLE_X * WHOLE_Y];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static void starsDraw(void) {
	unsigned const pattern = board.control >> 1 & 3, dark = board.control >> 4 & 3;
	for (unsigned i = 0; i < STAR_COUNT; i++) {
		const uint8_t *const group = board.ram + STARS + (i & 15) * 2, *const star = hw.stars + pattern * 0x2000 + i * 2;
		unsigned const y = (i >> 4) + 1, x = star[1] * 2u + group[1] * 2u + (group[0] >> 7) + 0x5B;
		if (!(board.control & 8) || (star[0] & 3) != dark) {
			dots[(y & 0xFF) * WHOLE_X + (x & 0x1FF)] = star[0];
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = board.control & 1;
	for (unsigned at = 0; at < SPRITE_BYTES; at += 4) {
		const uint8_t* const o = board.ram + SPRITES + at;
		int const side = (o[2] & 0x88) == 0x88 ? 4 : o[2] & 8 ? 2 : 1;
		unsigned const part = side == 4 ? 0 : side == 2 ? (o[2] & 0x20u) >> 2 | (o[2] & 0x10u) >> 3 : o[2] >> 4;
		unsigned const tile = (o[3] & 0x7Fu) * 16 + (o[3] & 0x80 ? board.control & 0x80 ? 0x1000 : 0x800 : 0) + part;
		bool const flipX = !(o[2] & 2) == turned, flipY = !(o[2] & 4) == turned;
		int x = o[1] << 1 | (o[2] & 1), y = o[0];
		if (turned) {
			x = WHOLE_X - x - side * 8, y = WHOLE_Y - y - side * 8;
		}
		for (int row = 0; row < side; row++) {
			for (int column = 0; column < side; column++) {
				int const toX = x + 8 * (flipX ? side - 1 - column : column), toY = y + 8 * (flipY ? side - 1 - row : row);
				unsigned const which = tile + (unsigned) (row * 4 + column);
				arcDraw(c, &hw.tiles, which, hw.pens, flipX, flipY, toX, toY);
				arcDraw(c, &hw.tiles, which, hw.pens, flipX, flipY, toX, toY - WHOLE_Y);
			}
		}
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WHOLE_X, .height = WHOLE_Y };
	arcCanvasStart(&c, BLACK);
	starsDraw();
	c.left = LEFT, c.top = TOP, c.right = LEFT + WIDTH, c.bottom = TOP + HEIGHT;
	bodiesDraw(&c);
	arcCanvasShow(&c, LEFT, TOP, hw.colors);
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xE000: return (uint8_t) *hw.port[INPUTS];
	case 0xE001: return (uint8_t) *hw.port[DSW0];
	case 0xE002: return (uint8_t) ((*hw.port[DSW1] & 0xFE) | (nowTicks() >= TICKS_BLANK));
	case 0xF001: return (uint8_t) *hw.port[DSW2];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at == 0xE008) {
		board.control = data;
	} else if (at == 0xE009) {
		opnSoundSend(nowTicks(), data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	arcZ80Loaded(&board.cpu);
	board.coins &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

// Four resistors from a PROM's outputs to a gun: a low one is at 0.05 volts, a high one at 4 behind some 50 ohms
static unsigned bright(unsigned bits) {
	static const double ohms[4] = { 1200, 680, 220, 110 };
	double siemens = 0, amperes = 0;
	for (unsigned i = 0; i < 4; i++) {
		bool const high = bits >> i & 1;
		double const s = 1 / (high ? ohms[i] + 50 : ohms[i]);
		siemens += s, amperes += s * (high ? 4.0 : 0.05);
	}
	return (unsigned) (amperes / siemens * 255 / 5 + 0.4);
}

static bool tilesLoad(const struct ArcMemory* from) {  // the ROMs have them 32 dots wide and high
	uint8_t* const to = malloc(from->size);
	if (!to) {
		return false;
	}
	for (uint32_t i = 0; i + SHAPE <= from->size; i += SHAPE) {
		for (unsigned dot = 0; dot < SHAPE; dot++) {
			to[i + dot] = from->data[i + (dot & 7) + (dot >> 3 & 7) * 32 + (dot >> 6 & 3) * 8 + (dot >> 8) * 256];
		}
	}
	hw.tiles = (struct ArcTiles) { .dots = to, .count = (uint32_t) from->size / 64, .width = 8, .height = 8 };
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "DSW0", "DSW1", "DSW2", "COINS" };
	static const struct OpnSoundWires wires = { .memory = true, .chip = { 0xA000, 0xC000 }, .latch = 0xB000, .ram = 0x8000, .rom = 0x8000,
		.hertz = 14318181 / 8, .chipHertz = 14318181 / 8, .fm = 0.80, .psg = 0.80 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const stars = arcMemory("tiles"), *const shapes = arcMemory("sprites"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xC000 || !stars || stars->size < 0x8000 || !shapes || shapes->size < 0x60000 || !proms || proms->size < 0x300 || !tilesLoad(shapes)
			|| !opnSoundLoad(&wires, arcMemory("audiocpu"), HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.stars = stars->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = bright(proms->data[i] & 15) << 16 | bright(proms->data[0x100 + i] & 15) << 8 | bright(proms->data[0x200 + i] & 15);
		hw.pens[i] = i == BLACK ? ARC_CLEAR : (uint16_t) i;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	opnSoundPower();
}

// From one blank's start to the next
static void frame(void) {
	bool const coin = (*hw.port[COINS] & 3) != 3;
	clockSet();
	board.cpu.nmi |= coin && !board.coins;
	board.coins = coin;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	opnSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard skyfoxBoard = { "Jaleco's ER-8736", load, unload, power, frame, mode };
