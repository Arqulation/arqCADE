/* Copyright (c) David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/fcombat.cpp (BSD-3-Clause). */

// Jaleco's FC8524 of 1985, exerion's kin: a Z80, a map of 512 by 32 tiles out of a ROM, with another ROM beside it that tells the program what lies at a
// place of it, sprites up to four tiles high, and letters. A second Z80 plays three YM2149s. Neither has an interrupt: they look at the blank and
// at the command.

#include "fcombat.h"
#include "../psg.h"
#include "exerion.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6656000, CPU_HERTZ = 3328000, SOUND_HERTZ = 1664000,  // a tick is a dot, a third of the crystal's
	LINE = 448, LINES = 256, BLANKED = 32, TICKS_FRAME = LINE * LINES,  // (the first lines are the blank)
	STEPS = 4, CHIPS = 3,
	LEFT = 96, TOP = 16, WIDTH = 320, HEIGHT = 224,
	WORK = 0x800, TEXT = 0x800, LIST = 0x100, SUB_WORK = 0x800,
	COLUMNS = 512, ROWS = 32, GROUND = 0x200, PENS = 0x300,
};
enum Port { START, PLAYER1, PLAYER2, SWITCHES, COINAGE, COIN, PORTS };

static struct {
	struct ArcZ80 cpu, sub;
	struct ArcClock clock, subClock, stepClock;
	struct Psg psg[CHIPS];
	uint8_t work[WORK], text[TEXT], list[LIST], subWork[SUB_WORK];
	uint16_t along;                    // the map's dot that is seen first
	uint8_t down;
	uint8_t place[2];                  // of the picture that is asked about: down, and half of it along
	uint8_t control;                   // bit 0 turned round, 1 to 2 the letters' colors, 3 their upper half, 6 to 7 some sprites' bank
	uint8_t command;                   // for the second Z80
	uint8_t coin;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *map, *terrain;
	struct ArcTiles letters, bodies, ground;
	uint32_t colors[PENS];
	uint16_t pens[3][64][4];           // of each of them
} hw;
static struct ArcZ80Bus bus, subBus;
static struct ArcStream noise[CHIPS];
static uint16_t dots[LINES][WIDTH];    // the lines TOP and on are shown
static int drawn;                      // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void subTo(uint64_t ticks) {
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

// The ROMs of the map have its two halves one after the other
static inline uint8_t mapAt(const uint8_t* rom, unsigned column, unsigned row) {
	return rom[(column >> 8 & 1) << 13 | (row & (ROWS - 1)) << 8 | (column & 255)];
}

// --- Drawing ---

static struct ArcCell ground(unsigned column, unsigned row) {
	uint8_t const tile = mapAt(hw.map, column, row);
	return (struct ArcCell) { tile, hw.pens[2][(tile >> 2 & 3) | (tile >> 4 & 12)], false, false };
}

static void bodiesDraw(struct ArcCanvas* c) {
	static const uint16_t banks[4] = { 0x308, 0x300, 0x008, 0x000 };
	bool const turned = board.control & 1;
	for (unsigned n = 0; n < LIST; n += 4) {
		const uint8_t* const s = board.list + n;
		unsigned code = s[2] | (s[0] & 0x20u) << 3;
		unsigned const color = (s[0] >> 1 & 3u) | (code >> 5 & 4) | (code & 8) | (code >> 4 & 16), size = s[0] >> 3 & 3, high = 1u << size;
		int x = s[3] * 2 + (s[0] & 1) + 52, y = 256 - s[1];
		bool flipX = s[0] & 0x80, flipY = s[0] & 0x40;
		code ^= (code & 0x108) == 0x108 ? banks[board.control >> 6] : 0;
		if (turned) {
			x = 512 - 16 - x + 2, y = LINES - 16 * (int) high - y + 2;
			flipX = !flipX, flipY = !flipY;
		}
		for (unsigned i = 0; size < 3 && i < high; i++) {
			unsigned const part = (flipY ? high - 1 - i : i) * 16;
			arcDraw(c, &hw.bodies, (code & ~(16 * (high - 1))) | (high > 1 ? part : 0), hw.pens[1][color], flipX, flipY, x - LEFT, y + 16 * (int) i);
		}
	}
}

static void lettersDraw(struct ArcCanvas* c) {
	bool const turned = board.control & 1;
	for (int row = 0; row < 32; row++) {
		int const y = (turned ? 31 - row : row) * 8;
		for (int column = LEFT / 8; y < c->bottom && y + 8 > c->top && column < (LEFT + WIDTH) / 8; column++) {
			unsigned const code = board.text[row * 64 + column];
			arcDraw(c, &hw.letters, code | (board.control & 8u) << 5, hw.pens[0][code >> 4 | (board.control >> 1 & 3u) << 4], turned, turned,
				(turned ? 63 - column : column) * 8 - LEFT, y);
		}
	}
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < TOP + HEIGHT ? end : TOP + HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.control & 1;
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = LINES, .left = 0, .top = drawn, .right = WIDTH, .bottom = end };
	// (Turned, the map is 14 dots further along than the other picture turned round would be, as in MAME: not known from a board.)
	unsigned const along = board.along - 8u + LEFT + (turned ? 14 : 0);
	arcMap(&c, &hw.ground, COLUMNS, ROWS, along, board.down, turned, turned, ground);
	bodiesDraw(&c);
	lettersDraw(&c);
	for (int y = drawn; y < end; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[(y - TOP) * WIDTH + x] = hw.colors[dots[y][x]];
		}
	}
	drawn = end;
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - BLANKED + TOP);
	}
}

// --- The first Z80's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at >> 8) {
	case 0xE0: return (uint8_t) (*hw.port[START] & 0xC0) | (uint8_t) (*hw.port[board.control & 1 ? PLAYER2 : PLAYER1] & 0x3F);
	case 0xE1: return (uint8_t) *hw.port[SWITCHES];
	case 0xE2: return (uint8_t) (*hw.port[COINAGE] & 0xFE) | (nowTicks() < BLANKED * LINE);
	case 0xE3: return mapAt(hw.terrain, (board.place[1] * 2u + board.along) >> 4, (board.place[0] + (unsigned) board.down) >> 4);
	case 0xE4: return 0xFF;            // (something that the program asks after; it is content with that)
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD000 && at < 0xD900) {
		changes();
		*(at < 0xD800 ? &board.text[at & (TEXT - 1)] : &board.list[at & (LIST - 1)]) = data;
		return;
	}
	switch (at >> 8) {
	case 0xE8: changes(); board.control = data; break;
	case 0xE9: changes(); board.down = data; break;
	case 0xEA: changes(); board.along = (uint16_t) ((board.along & 0xFF00) | data); break;
	case 0xEB: changes(); board.along = (uint16_t) ((board.along & 0x00FF) | data << 8); break;
	case 0xEC: case 0xED: board.place[at >> 8 & 1] = data; break;
	case 0xEF: subTo(nowTicks()); board.command = data; break;
	default: break;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The second's ---

static const struct PsgWiring wiring = { .yamaha = true, .steps = STEPS };

static uint8_t subRead(uint16_t at) {
	unsigned const n = (at >> 13) - 4u;
	return at == 0x6000 ? board.command : n < CHIPS && (at & 0x1FFF) == 1 ? psgRead(&board.psg[n], &wiring) : 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	unsigned const n = (at >> 13) - 4u;
	if (n < CHIPS && (at & 0x1FFF) == 2) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, arcTicks(&board.subClock, arcZ80Now())), &noise[n]);
		psgWrite(&board.psg[n], &wiring, data);
	} else if (n < CHIPS && (at & 0x1FFF) == 3) {
		psgAddress(&board.psg[n], data);
	}
}

// --- Loading ---

static void colorsLoad(const uint8_t* proms) {
	uint32_t all[32];
	exerionColors(proms, all);
	for (unsigned i = 0; i < PENS; i++) {
		uint8_t const color = proms[0x20 + ((i & 0x3C0) | (i & 3) << 4 | (i >> 2 & 15))] & 15;
		hw.colors[i] = all[i < GROUND ? color | 16 : color];
		hw.pens[i >> 8][i >> 2 & 63][i & 3] = i < GROUND && !(i & 3) ? (uint16_t) ARC_CLEAR : (uint16_t) i;
	}
}

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = board.subClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sub);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noise[i]);
	}
	board.coin &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies), arcTilesFree(&hw.ground);
	memset(&hw, 0, sizeof(hw));
}

static void busesSet(const uint8_t* program, const uint8_t* sub) {
	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program, NULL);
	arcZ80Map(&bus, 0xC000, 0xC7FF, board.work, board.work);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.text, NULL);
	arcZ80Map(&bus, 0xD800, 0xD8FF, board.list, NULL);
	subBus.readOther = subRead, subBus.writeOther = subWrite, subBus.in = nothing, subBus.out = nowhere;
	arcZ80Map(&subBus, 0x0000, 0x3FFF, sub, NULL);
	arcZ80Map(&subBus, 0x4000, 0x47FF, board.subWork, board.subWork);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW0", "DSW1", "COIN" };
	static const struct { const char* tag; size_t size; } wanted[] = { { "maincpu", 0x8000 }, { "audiocpu", 0x4000 }, { "fgtiles", 0x2000 }, { "sprites", 0xC000 },
		{ "bgtiles", 0x4000 }, { "bgdata", 0x4000 }, { "terrain", 0x4000 }, { "proms", 0x320 } };
	enum { MAIN, SOUND, LETTERS, BODIES, TILES, MAP, TERRAIN, PROMS, MEMORIES };
	const struct ArcMemory* m[MEMORIES];
	bool good = true;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < MEMORIES; i++) {
		m[i] = arcMemory(wanted[i].tag);
		good = good && m[i] && m[i]->size >= wanted[i].size;
	}
	if (good) {
		exerionOrder(m[LETTERS], false), exerionOrder(m[BODIES], true), exerionOrder(m[TILES], true);
		good = exerionTiles(&hw.letters, m[LETTERS], false) && exerionTiles(&hw.bodies, m[BODIES], true) && exerionTiles(&hw.ground, m[TILES], true);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	hw.map = m[MAP]->data, hw.terrain = m[TERRAIN]->data;
	colorsLoad(m[PROMS]->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(m[MAIN]->data, m[SOUND]->data);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.text, TEXT, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.list, LIST, 0xD800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamPart(&noise[i]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sub);
	board.cpu.event = board.sub.event = INT64_MAX;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noise[i], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint8_t const coin = *hw.port[COIN] & 1;
	clocksSet();
	drawn = TOP;
	board.cpu.nmi |= board.coin && !coin;  // (MAME has the edge when the coin has passed)
	board.coin = coin;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	subTo(TICKS_FRAME);
	drawTo(TOP + HEIGHT);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgTo(&board.psg[i], &wiring, end, &noise[i]);
	}
	unsigned const n = noise[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noise[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard fcombatBoard = { "Jaleco's fcombat", load, unload, power, frame, mode };
