/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/wyvernf0.cpp (BSD-3-Clause). */

// Taito's board of 1985 for a cabinet with two pictures, of which a half-silvered mirror makes one: the ground below and what flies above it.
// Each has a map and 32 sprites of 32 dots, whose tiles a table in RAM names. Here both are one picture, as one looked into the mirror.
// A 68705 guards the board, and the sound is that of tones.h.

#include "wyvernf0.h"
#include "tones.h"
#include "../taitoguard.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 6000000, GUARD_HERTZ = 3000000 / 4,
	WIDTH = 256, TOP = 16, HEIGHT = 224, BLACK = 0,
	RAM = 0x1000, MAP = 0x800, PIECES = 0x1000, BANK = 0x2000, BANKS = 8, OBJECTS = 0x80, COLORS = 512,
};
enum Port { SWITCH_1, SWITCH_2, SWITCH_3, SYSTEM, JOY1, FIRE1, JOY2, FIRE2, PORTS };
enum Control { TURN_X = 0x01, TURN_Y = 0x02, COINS_OPEN = 0x40, SECOND_HALF = 0x80 };
enum { ABOVE, BELOW };                     // the order of the maps in memory

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct Tones sound;
	struct TaitoGuard guard;
	uint8_t ram[RAM], maps[2][MAP], pieces[2 * PIECES], colors[2 * COLORS];
	uint8_t objects[2][OBJECTS], scroll[4];  // (the sprites below come first)
	uint8_t control, bank, late, spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* banks;
	struct ArcTiles tiles, sprites;
	uint16_t pens[32][16];
} hw;
static struct ArcZ80Bus bus;
static struct TaitoGuardWiring wiring;
static const struct TonesWiring tones = {
	.places = {
		{ 0xC800, 2, TONES_PSG, 0 }, { 0xC802, 2, TONES_PSG, 1 }, { 0xC900, 14, TONES_OKI, 0 },
		{ 0xD000, 1, TONES_LATCH, 0 }, { 0xD200, 1, TONES_NMI_ON, 0 }, { 0xD400, 1, TONES_NMI_OFF, 0 }, { 0xD600, 1, TONES_DAC, 0 },
	},
	.programEnd = 0x3FFF, .ram = 0xC000, .psgs = 2, .yamaha = true, .psgLoud = 0.25, .dacLoud = 0.25, .okiLoud = 0.5, .every = 32768, .everyMame = 33333,
};

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	taitoGuardRun(arcCycles(&board.guardClock, ticks));
}

// --- The bus ---

static void banksSet(void) {
	uint8_t* const half = board.pieces + (board.control & SECOND_HALF ? PIECES : 0);
	arcZ80Map(&bus, 0x9000, 0x9FFF, half, half);
	arcZ80Map(&bus, 0xA000, 0xBFFF, hw.banks + board.bank * BANK, NULL);
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xD300 && at < 0xD304) {
		return board.scroll[at & 3];
	}
	switch (at) {
	case 0xD400:
		guardTo(nowTicks());
		return taitoGuardRead();
	case 0xD401:
		guardTo(nowTicks());
		return (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0));
	case 0xD600: case 0xD601: case 0xD602: case 0xD603: case 0xD604: case 0xD605: case 0xD606: case 0xD607:
		return (uint8_t) *hw.port[at & 7];
	case 0xD610:
		tonesTo(nowTicks());
		return tonesRead();
	default:
		return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD300 && at < 0xD304) {
		board.scroll[at & 3] = data;
		return;
	}
	switch (at) {
	case 0xD100:
		board.control = data;
		arcCoinLocks(3, data & COINS_OPEN ? 0 : 3);
		banksSet();
		break;
	case 0xD200:
		board.bank = data & (BANKS - 1);
		banksSet();
		break;
	case 0xD400:
		guardTo(nowTicks());
		taitoGuardWrite(data);
		break;
	case 0xD610:
		tonesTo(nowTicks());
		tonesWrite(data);
		break;
	default:
		break;
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static unsigned map;  // the one that is being drawn

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint8_t* const at = board.maps[map] + (row * 32 + column) * 2;
	unsigned const bits = at[0] | (unsigned) at[1] << 8;
	return (struct ArcCell) { bits, hw.pens[(map == ABOVE ? 8 : 0) + (bits >> 12 & 3)], bits & 0x4000, bits & 0x8000 };
}

// (Turned round, a map lies some dots further to the side than where the turn puts it, as MAME's authors have found.)
static void drawMap(struct ArcCanvas* canvas, unsigned which) {
	bool const turnX = board.control & TURN_X, turnY = board.control & TURN_Y;
	const uint8_t* const scroll = board.scroll + (which == ABOVE ? 0 : 2);
	unsigned const x = scroll[0] + (which == ABOVE ? (turnX ? 0x0A : -0x10u) : turnX ? 0x0C : -0x12u);
	map = which;
	arcMap(canvas, &hw.tiles, 32, 32, x & 0xFF, (scroll[1] + TOP) & 0xFFu, turnX, turnY, cell);
}

static void drawObjects(struct ArcCanvas* canvas, bool above) {
	bool const turnX = board.control & TURN_X, turnY = board.control & TURN_Y;
	for (const uint8_t* o = board.objects[above]; o < board.objects[above] + OBJECTS; o += 4) {
		int const x = o[3] - ((o[2] & 0x80) << 1), y = 225 - o[0], left = turnX ? 224 - x : x, top = turnY ? 224 - y : y;
		bool const flipX = turnX, flipY = !(o[1] & 0x80) == turnY;
		const uint8_t* const pieces = board.pieces + ((o[1] & 0x7F) | (above ? 0x80 : 0)) * 32;
		for (unsigned i = 0; i < 16; i++) {
			unsigned const column = flipX ? 3 - (i & 3) : i & 3, row = flipY ? 3 - (i >> 2) : i >> 2;
			arcDraw(canvas, &hw.sprites, pieces[i * 2] | (unsigned) pieces[i * 2 + 1] << 8, hw.pens[(o[2] & 15) | (above ? 16 : 0)], flipX, flipY, left + (int) column * 8, top + (int) row * 8 - TOP);
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		const uint8_t* const c = board.colors + 2 * i;
		colors[i] = (c[0] & 15u) * 0x110000 | (c[1] >> 4) * 0x1100u | (c[1] & 15u) * 0x11;
	}
	arcCanvasStart(&canvas, BLACK);
	drawMap(&canvas, BELOW);
	drawObjects(&canvas, false);
	drawObjects(&canvas, true);
	drawMap(&canvas, ABOVE);
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.guardClock.hertz = GUARD_HERTZ;
	board.clock.base = board.guardClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	tonesLoaded();
	taitoGuardLoaded();
	board.bank &= BANKS - 1, board.late &= 1;
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "DSW3", "SYSTEM", "JOY1", "FIRE1", "JOY2", "FIRE2" };
	struct ArcLayout tiles = { 8, 8, 4, 0x400, 64, { 0, 0x2000 * 8, 0x4000 * 8, 0x6000 * 8 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } }, sprites = tiles;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const banks = arcMemory("rombank"), *const sound = arcMemory("audiocpu");
	const struct ArcMemory *const guard = arcMemory("bmcu:mcu"), *const front = arcMemory("tiles"), *const pieces = arcMemory("sprites");
	sprites.count = 0x800;
	for (unsigned p = 0; p < 4; p++) {
		sprites.plane[p] = p * 0x4000 * 8;
	}
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x8000 || !banks || banks->size < BANKS * BANK || !sound || sound->size < 0x10000 || !guard || guard->size < 0x800
			|| !front || !arcTilesLoad(&hw.tiles, front, &tiles) || !pieces || !arcTilesLoad(&hw.sprites, pieces, &sprites)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.banks = banks->data;
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i >> 4][i & 15] = i & 15 ? (uint16_t) i : ARC_CLEAR;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x8FFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.maps[0], board.maps[0]);
	arcZ80Map(&bus, 0xD500, 0xD5FF, board.objects[0], board.objects[0]);
	arcZ80Map(&bus, 0xD800, 0xDBFF, board.colors, board.colors);
	wiring = (struct TaitoGuardWiring) { .program = guard->data };
	taitoGuardWire(&board.guard, &wiring);
	tonesWire(&board.sound, &tones, sound->data, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = TONES_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.maps[0], sizeof(board.maps), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.pieces, sizeof(board.pieces), 0x9000 };
	arcWatched[3] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xD800 };
	arcWatched[4] = (struct ArcWork) { board.objects[0], sizeof(board.objects), 0xD500 };
	arcWatched[5] = (struct ArcWork) { board.scroll, sizeof(board.scroll), 0xD300 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	banksSet();
	tonesPower();
	taitoGuardPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	guardTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, tonesFrame(TICKS_FRAME, sums));
	show();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard wyvernf0Board = { "Taito's board of 1985 for two pictures and a mirror", load, unload, power, frame, mode };
