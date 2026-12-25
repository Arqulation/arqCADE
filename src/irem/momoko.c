/* Copyright (c) Uki
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/momoko.cpp (BSD-3-Clause). */

// Jaleco's FP-8631: a Z80, a second one with two YM2203s, two maps whose tiles are chosen by ROMs, one behind and one in front, 39 sprites of 8 by 16
// dots, the first nine behind the rear map's high tiles, and letters whose colors go by the line. The Z80 can read the rear map's ROM.

#include "momoko.h"
#include "opnsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 30000000, TICKS_FRAME = HERTZ / 60, MAIN_HERTZ = 5000000,  // (60 frames a second is MAME's guess)
	WIDTH = 240, HEIGHT = 216, LEFT = 8, TOP = 16, WHOLE = 256,
	SPRITES = 0x9C, FIRST = 9 * 4, LETTERS = 0x400, PALETTE = 0x400, COLORS = 0x200, REAR = 0x100, BODY = 0x80,
};
enum Port { IN0, IN1, DSW0, DSW1, FAKE, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t frontX, frontY, front, lettersY, lettersMode;
	uint8_t rearY[2], rearX[2], rear, high, bank, turned, late;
	uint8_t spare[2];
	uint8_t work[0x1000], letters[LETTERS], palette[PALETTE];
	uint8_t sprites[0x100];          // the last SPRITES of them are there
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *rearMap, *rearColors, *frontMap, *proms;
	struct ArcTiles letters, rear, front, bodies;
	uint32_t colors[COLORS];
	uint16_t pens[32][16];           // of the rear map: all, or the clear ones for its high tiles
	uint16_t high[32][16], body[8][16], letter[32][4];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[WHOLE * WHOLE];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static void bodiesDraw(struct ArcCanvas* c, unsigned from, unsigned to) {
	for (unsigned at = from; at < to; at += 4) {
		const uint8_t* const o = board.sprites + (0x100 - SPRITES) + at;
		unsigned const all = o[1] | (o[2] & 0x60u) << 3, tile = (all & 0x380) << 1 | (all & 0x7F);
		bool const flipX = o[2] >> 4 & 1, flipY = o[2] >> 3 & 1;
		arcDraw(c, &hw.bodies, tile, hw.body[o[2] & 7], !(flipX ^ board.turned), flipY ^ board.turned,
			board.turned ? 248 - o[3] : o[3], board.turned ? o[0] + 1 : 239 - o[0]);
	}
}

static void lettersDraw(struct ArcCanvas* c) {
	for (int y = TOP; y < 240; y++) {
		unsigned const byLine = hw.proms[y];
		unsigned const from = (unsigned) y + (board.lettersMode && byLine < 8 ? board.lettersY : 0);
		unsigned const color = board.lettersMode ? (byLine & 7) + 0x10 : hw.proms[0x100 + (y >> 3)] & 15;
		if (from >> 3 >= LETTERS / 32) {
			continue;
		}
		for (unsigned x = 0; x < 32; x++) {
			arcDraw(c, &hw.letters, board.letters[(from >> 3) * 32 + x] * 8u + (from & 7), hw.letter[color], board.turned, false,
				(int) (board.turned ? 248 - x * 8 : x * 8), board.turned ? 255 - y : y);
		}
	}
}

struct Place { int x, y; };
static struct Place place(int column, int row, unsigned scrollX, unsigned scrollY) {  // of a tile of either map
	int const x = 8 * column + (int) ((7 - scrollX) & 7), y = 8 * row + (int) ((7 - scrollY) & 7) + 9;
	return (struct Place) { board.turned ? 248 - (x - 8) : x - 6, board.turned ? 248 - y : y };
}

static void rearDraw(struct ArcCanvas* c, bool high) {
	unsigned const x = (board.rearX[0] | (unsigned) board.rearX[1] << 8) >> 3, y = (board.rearY[0] | (unsigned) board.rearY[1] << 8) >> 3;
	unsigned const set = (board.rear & 15) * 512u;
	for (int row = 0; row < 29; row++) {
		for (int column = 0; column < 32; column++) {
			unsigned const tile = hw.rearMap[((y + (unsigned) row + 2) & 0x3FF) * 128 + ((x + (unsigned) column) & 0x7F)];
			unsigned const color = hw.rearColors[(tile + set + board.high * 256u) & 0x1FFF];
			struct Place const at = place(column, row, board.rearX[0], board.rearY[0]);
			if (!high || color & 0x10) {
				arcDraw(c, &hw.rear, tile + set, high ? hw.high[color & 15] : hw.pens[color & 15], board.turned, board.turned, at.x, at.y);
			}
		}
	}
}

static void frontDraw(struct ArcCanvas* c) {
	unsigned const x = board.frontX >> 3, y = board.frontY >> 3;
	for (int row = 0; row < 29; row++) {
		for (int column = 0; column < 32; column++) {
			unsigned const tile = hw.frontMap[((y + (unsigned) row + 34) & 0x3F) * 32 + ((x + (unsigned) column) & 0x1F) + (board.front & 3) * 0x800u];
			struct Place const at = place(column, row, board.frontX, board.frontY);
			arcDraw(c, &hw.front, tile, hw.letter[0], board.turned, board.turned, at.x, at.y);
		}
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WHOLE, .height = WHOLE };
	arcCanvasStart(&c, REAR);
	c.left = LEFT, c.top = TOP, c.right = LEFT + WIDTH, c.bottom = TOP + HEIGHT;
	if (!(board.rear & 0x10)) {
		rearDraw(&c, false);
	}
	bodiesDraw(&c, 0, FIRST);
	if (!(board.rear & 0x10)) {
		rearDraw(&c, true);
	}
	bodiesDraw(&c, FIRST, SPRITES);
	lettersDraw(&c);
	if (!(board.front & 0x10)) {
		frontDraw(&c);
	}
	arcCanvasShow(&c, LEFT, TOP, hw.colors);
}

// --- The Z80's bus ---

static void colorSet(unsigned at) {      // two bytes to a color: the red, then green and blue
	const uint8_t* const p = board.palette + (at & ~1u);
	hw.colors[at >> 1] = (p[0] & 15u) * 0x11 << 16 | (p[1] >> 4) * 0x11u << 8 | (p[1] & 15u) * 0x11;
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xF000) {
		return hw.rearMap[board.bank * 0x1000u + (at & 0xFFF)];
	} else if (at >= 0xD000 + 0x100 - SPRITES && at < 0xD100) {
		return board.sprites[at & 0xFF];
	}
	switch (at) {
	case 0xD400: return (uint8_t) *hw.port[IN0];
	case 0xD402: return (uint8_t) *hw.port[IN1];
	case 0xD406: return (uint8_t) *hw.port[DSW0];
	case 0xD407: return (uint8_t) *hw.port[DSW1];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD800 && at < 0xDC00) {
		board.palette[at & 0x3FF] = data;
		colorSet(at & 0x3FF);
		return;
	} else if (at >= 0xD000 + 0x100 - SPRITES && at < 0xD100) {
		board.sprites[at & 0xFF] = data;
		return;
	}
	switch (at) {
	case 0xD402: board.turned = data & 1; break;
	case 0xD406: opnSoundSend(nowTicks(), data); break;
	case 0xDC00: board.frontY = data; break;
	case 0xDC01: board.frontX = data; break;
	case 0xDC02: board.front = data & 0x1F; break;
	case 0xE800: board.lettersY = data; break;
	case 0xE801: board.lettersMode = data; break;
	case 0xF000: case 0xF001: board.rearY[at & 1] = data; break;
	case 0xF002: case 0xF003: board.rearX[at & 1] = data; break;
	case 0xF004: board.bank = data & 0x1F; break;
	case 0xF006: board.rear = data & 0x1F; break;
	case 0xF007: board.high = data & 1; break;
	default: break;
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.clock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	arcZ80Loaded(&board.cpu);
	board.front &= 0x1F, board.rear &= 0x1F, board.high &= 1, board.bank &= 0x1F, board.turned &= 1, board.late &= 1;
	for (unsigned i = 0; i < PALETTE; i += 2) {
		colorSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.rear), arcTilesFree(&hw.front), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("text"), *const rear = arcMemory("bg_gfx"), *const front = arcMemory("fg_gfx"), *const bodies = arcMemory("spr_gfx");
	struct ArcLayout row = { .width = 8, .height = 1, .planes = 2, .count = 0x800, .step = 8, .plane = { 4, 0 } };                      // a letter's
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 4, .count = 8192 - 256, .step = 128, .plane = { 4, 0, 12, 8 } };
	struct ArcLayout body = { .width = 8, .height = 16, .planes = 4, .count = 2048 - 128, .step = 256, .plane = { 12, 8, 4, 0 } };
	for (unsigned i = 0; i < 8; i++) {
		row.x[i] = (i & 3) + (i >> 2) * 256 * 8 * 8, tile.x[i] = body.x[i] = (i & 3) + (i >> 2) * 4096 * 8;
	}
	for (unsigned i = 0; i < 16; i++) {
		tile.y[i] = body.y[i] = i * 16;
	}
	struct ArcLayout whole = row;
	whole.height = 8, whole.count = 0x100, whole.step = 64;
	for (unsigned i = 0; i < 8; i++) {
		whole.y[i] = i * 8;
	}
	return text && text->size >= 0x1000 && rear && rear->size >= 0x20000 && front && front->size >= 0x1000 && bodies && bodies->size >= 0x10000
		&& arcTilesLoad(&hw.letters, text, &row) && arcTilesLoad(&hw.rear, rear, &tile) && arcTilesLoad(&hw.front, front, &whole) && arcTilesLoad(&hw.bodies, bodies, &body);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW0", "DSW1", "FAKE" };
	static const struct OpnSoundWires wires = { .memory = true, .chip = { 0xA000, 0xC000 }, .latch = OPNSOUND_NONE, .ram = 0x8000, .rom = 0x8000,
		.hertz = 2500000, .chipHertz = 1250000, .fm = 0.40, .psg = 0.15 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const map = arcMemory("bg_map"), *const colors = arcMemory("bg_col_map");
	const struct ArcMemory *const front = arcMemory("fg_map"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xC000 || !map || map->size < 0x20000 || !colors || colors->size < 0x2000 || !front || front->size < 0x2000 || !proms
			|| proms->size < 0x120 || !tilesLoad() || !opnSoundLoad(&wires, arcMemory("audiocpu"), HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.rearMap = map->data, hw.rearColors = colors->data, hw.frontMap = front->data, hw.proms = proms->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned c = 0; c < 32; c++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.pens[c][dot] = (uint16_t) (REAR + (c & 15) * 16 + dot);
			hw.high[c][dot] = dot >= 8 ? hw.pens[c][dot] : ARC_CLEAR;
			hw.body[c & 7][dot] = dot ? (uint16_t) (BODY + (c & 7) * 16 + dot) : ARC_CLEAR;
			hw.letter[c][dot & 3] = dot & 3 ? (uint16_t) (c * 4 + (dot & 3)) : ARC_CLEAR;
		}
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.work, board.work);
	arcZ80Map(&bus, 0xD800, 0xDBFF, board.palette, NULL);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.letters, board.letters);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.letters, LETTERS, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.palette, PALETTE, 0xD800 };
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
	for (unsigned i = 0; i < PALETTE; i += 2) {
		colorSet(i);
	}
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	opnSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard momokoBoard = { "Jaleco's FP-8631", load, unload, power, frame, mode };
