/* Copyright (c) Mike Balfour
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/sprint2.cpp (BSD-3-Clause). */

// Atari's board of sprint1, sprint2 and dominos: a 6502, a map of one bit a dot whose letters are twice as wide, four cars over it, and circuits that
// notice what the first two cars touch.

#include "blank.h"
#include "sprint2circuits.h"
#include "../cpu6502.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Time is in dots of the picture. A frame begins with the blank.
enum { WIDTH = 512, HEIGHT = 224, LINE = 768, LINES = 262, FRAME = LINE * LINES, CARS = 4, PLAYERS = 2, DOG = 8, SAMPLES = 798 };
enum { DOTS = 12096000, CYCLE = 16 };
enum Kind { SPRINT1, SPRINT2, DOMINOS };
enum { INA, INB, DSW, COIN, SELF_TEST, GEAR1, GEAR2, DIAL1, DIAL2, PORTS };

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	uint8_t map[0x400];                      // its last 128 bytes are the program's own memory as well, and say where the cars are
	uint8_t steering[PLAYERS], gear[PLAYERS], dial[PLAYERS], touched[PLAYERS];
	uint8_t isOn, dog, isTested, late;       // isOn: the first of the latch's lines
	uint8_t spare[4];
} board;

static struct {
	enum Kind kind;
	uint8_t rom[0x2000];
	const uint8_t* cars;                     // their pictures: 8 lines of two bytes
	const uint8_t* letters;
	struct ArcTiles tiles, sprites;
	const uint32_t* in[PORTS];
	struct ArcStream* sound[2];
	unsigned sounds;
	bool hasSelfTest;                        // dominos4: its switch is where a wheel is elsewhere
} hw;
static struct Arc6502Bus bus;

static int64_t now(void) {                   // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}
static void tell(int node, unsigned data) {
	arcDiscreteWrite((uint64_t) now(), node, data);
}
static uint8_t port(unsigned n) {
	return (uint8_t) *hw.in[n];
}

// --- The map of the memory ---

static uint8_t switchRead(unsigned which, uint16_t at) {  // one line at a time; a gear that is in pulls its line low
	static const uint8_t lines[2][PLAYERS][3] = { { { 0x01, 0x04, 0x10 }, { 0x02, 0x08, 0x20 } }, { { 0x01, 0x02, 0x04 }, { 0 } } };
	uint8_t data = hw.kind == SPRINT1 && which == INA ? 0 : port(which);
	if ((hw.kind == SPRINT2 && which == INA) || (hw.kind == SPRINT1 && which == INB)) {
		for (unsigned n = 0; n < PLAYERS; n++) {
			if (board.gear[n] >= 1 && board.gear[n] <= 3) {
				data &= (uint8_t) ~lines[which][n][board.gear[n] - 1];
			}
		}
	}
	return (uint8_t) (data << (~at & 7)) & 0x80;
}

static uint8_t beamRead(void) {
	unsigned const line = (unsigned) (now() / LINE + HEIGHT) % LINES;
	return (uint8_t) ((board.isOn ? 0x10 : 0) | (line == LINES - 1 ? 0x20 : 0) | (line >= HEIGHT ? 0x40 : 0) | (line >= 131 ? 0x80 : 0));
}

static uint8_t read(uint16_t at) {
	at &= 0x3FFF;
	if (at < 0x0400) {
		return board.map[0x380 | (at & 0x7F)];
	} else if (at >= 0x0818 && at < 0x0820) {
		return switchRead(INA, at);
	} else if (at >= 0x0828 && at < 0x0830) {
		return switchRead(INB, at);
	} else if (at >= 0x0830 && at < 0x0838) {
		return (uint8_t) (port(DSW) << 2 * (~at & 3)) & 0xC0;
	} else if (at >= 0x0840 && at < 0x0880) {
		return port(COIN);
	} else if (at == 0x0880 && hw.hasSelfTest) {
		return port(SELF_TEST);
	} else if (at >= 0x0880 && at < 0x0900) {
		return board.steering[at >> 6 & 1];
	} else if (at >= 0x0C00 && at < 0x1000) {
		return beamRead();
	} else if (at >= 0x1000 && at < 0x1800) {
		return board.touched[at >> 10 & 1];
	}
	return 0;
}

static void write(uint16_t at, uint8_t data) {
	static const int nodes[3] = { SPRINT2_ATTRACT_EN, SPRINT2_SKIDSND1_EN, SPRINT2_SKIDSND2_EN };
	at &= 0x3FFF;
	if (at < 0x0400) {
		board.map[0x380 | (at & 0x7F)] = data;
		return;
	}
	switch (at >> 7) {
	case 0x0C00 >> 7: {                          // a latch of eight lines: which and what are in the address
		unsigned const line = at >> 4 & 7;
		if (line < (hw.kind == SPRINT2 ? 3 : 2)) {
			tell(nodes[line], at & 1);
		}
		board.isOn = line ? board.isOn : at & 1;
		break;
	}
	case 0x0C80 >> 7: board.dog = DOG; break;
	case 0x0D00 >> 7: case 0x0D80 >> 7: board.touched[at >> 7 & 1] = 0; break;
	case 0x0E00 >> 7: case 0x0E80 >> 7: board.steering[at >> 7 & 1] |= 0x80; break;
	case 0x0F00 >> 7:
		if (hw.kind != DOMINOS) {
			tell(SPRINT2_NOISE_RESET, 0);
		}
		break;
	default: break;
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static unsigned carPicture(unsigned n) {
	return board.map[0x399 + 2 * n] >> 3;
}
static int carX(unsigned n) {
	return 2 * (248 - board.map[0x390 + n]);
}
static int carY(unsigned n) {
	return 248 - board.map[0x398 + 2 * n];
}

static bool isCar(unsigned n, int x, int y) {
	x -= carX(n), y -= carY(n);
	return x >= 0 && x < 16 && y >= 0 && y < 8 && (hw.cars[carPicture(n) * 16 + (unsigned) y * 2 + (unsigned) x / 8] >> (x & 7) & 1);
}

static void touch(void) {                    // what the two players' cars touch: bit 7 for white, bit 6 for black and for another car
	for (unsigned n = 0; n < PLAYERS; n++) {
		for (int y = carY(n); y < carY(n) + 8; y++) {
			for (int x = carX(n); x < carX(n) + 16; x++) {
				if (x < 0 || y < 0 || x >= WIDTH || y >= HEIGHT || !isCar(n, x, y)) {
					continue;
				}
				uint8_t const code = board.map[y / 8 * 32 + x / 16];
				if (hw.letters[(code & 0x3F) * 8 + (y & 7)] >> (7 - (x & 15) / 2) & 1) {
					board.touched[n] |= code & 0x80 ? 0x80 : 0x40;
				}
				for (unsigned other = 0; other < CARS; other++) {
					board.touched[n] |= other != n && isCar(other, x, y) ? 0x40 : 0;
				}
			}
		}
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	static const uint16_t pens[2][2] = { { 1, 0 }, { 1, 3 } };
	uint8_t const code = board.map[row << 5 | column];
	return (struct ArcCell) { code & 0x3F, pens[code >> 7], false, false };
}

static void show(void) {
	static const uint16_t pens[CARS][2] = { { ARC_CLEAR, 3 }, { ARC_CLEAR, 0 }, { ARC_CLEAR, 2 }, { ARC_CLEAR, 2 } };
	static const uint32_t colors[4] = { 0x000000, 0x5B5B5B, 0xA4A4A4, 0xFFFFFF };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, cell);
	for (unsigned n = 0; n < CARS; n++) {
		arcDraw(&canvas, &hw.sprites, carPicture(n), pens[n], false, false, carX(n), carY(n));
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- The board ---

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	arcDiscreteReset();
	board.dog = DOG, board.isOn = 0;
	for (unsigned i = 0; i < (hw.kind == SPRINT2 ? 3 : 2); i++) {
		arcDiscreteWrite(0, i ? i == 1 ? SPRINT2_SKIDSND1_EN : SPRINT2_SKIDSND2_EN : SPRINT2_ATTRACT_EN, 0);
	}
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) DOTS / CYCLE * arcCpuPercent / 100;
	board.clock.base = DOTS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.isOn &= 1, board.isTested &= 1, board.late &= 1;
	board.cpu.event = INT64_MAX;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	struct ArcLayout l = { .width = 16, .height = 8, .planes = 1, .count = 64, .step = 64 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i / 2, l.y[i] = i * 8;
	}
	if (!arcTilesLoad(&hw.tiles, arcMemory("tiles"), &l)) {
		return false;
	}
	l.count = 32, l.step = 128;
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i ^ 7, l.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.sprites, arcMemory("sprites"), &l);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const cars = arcMemory("sprites");
	const struct ArcMemory* const letters = arcMemory("tiles");
	if (!rom || rom->size < 0x4000 || !cars || cars->size < 0x200 || !letters || letters->size < 0x200 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	hw.cars = cars->data, hw.letters = letters->data;
	const char* const machine = arcGame.set->machine;
	hw.kind = !strcmp(machine, "sprint2") ? SPRINT2 : !strcmp(machine, "sprint1") ? SPRINT1 : DOMINOS;
	bool const isSwapped = !strcmp(arcGame.set->init, "sprint2bl");
	for (unsigned i = 0; i < 0x2000; i++) {      // (one set's ROMs have four address lines the other way around)
		unsigned const from = isSwapped ? (i & ~0x3C0u) | (i >> 3 & 0x40) | (i >> 1 & 0x80) | (i << 1 & 0x100) | (i << 3 & 0x200) : i;
		hw.rom[i] = rom->data[0x2000 + from];
	}
	hw.hasSelfTest = !strcmp(arcGame.set->init, "dominos4");
	static const char* const tags[PORTS] = { "INA", "INB", "DSW", "COIN", "SELFTTEST", "GEAR_P1", "GEAR_P2", "DIAL_P1", "DIAL_P2" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	for (unsigned at = 0; at < 0x10000; at += 0x4000) {
		arc6502Map(&bus, at + 0x0400, at + 0x07FF, board.map, board.map);
		arc6502Map(&bus, at + 0x2000, at + 0x3FFF, hw.rom, NULL);
	}
	bus.readOther = read, bus.writeOther = write;
	arcWork = (struct ArcWork) { board.map, sizeof(board.map), 0x0400 };
	arcWatched[0] = arcWork;
	arcStatePart(&board, sizeof(board), stateLoaded);
	hw.sounds = hw.kind == SPRINT2 ? 2 : 1;
	if (!arcDiscreteLoad(hw.kind == SPRINT2 ? sprint2Circuit() : hw.kind == SPRINT1 ? sprint1Circuit() : dominosCircuit(), DOTS, NULL, problem, size)) {
		unload();
		return false;
	}
	for (unsigned n = 0; n < hw.sounds; n++) {
		hw.sound[n] = arcDiscreteOutput(n, arcOutput.soundRate, 1.0);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arc6502Power(&board.cpu, &bus);
	arcDiscretePower();
	reset();
	board.cpu.event = INT64_MAX;
	board.late = arcMameLike;
}

static void blankBegins(void) {
	static const uint8_t service[3] = { 0x10, 0x04, 0x40 };
	touch();
	if (board.dog && !board.isTested && !--board.dog) {
		reset();
	}
	for (unsigned n = 0; n < PLAYERS && hw.kind != DOMINOS; n++) {
		int8_t const turned = (int8_t) (port(DIAL1 + n) - board.dial[n]);
		board.steering[n] = turned < 0 ? 0x00 : turned > 0 ? 0x40 : board.steering[n];
		board.dial[n] = port(DIAL1 + n);
		for (unsigned gear = 0; gear < 4; gear++) {
			board.gear[n] = (port(GEAR1 + n) & 15) == 1u << gear ? (uint8_t) (gear + 1) : board.gear[n];
		}
	}
	arcDiscreteWrite(0, SPRINT2_MOTORSND1_DATA, board.map[0x394] & 15);
	if (hw.kind == SPRINT2) {
		arcDiscreteWrite(0, SPRINT2_MOTORSND2_DATA, board.map[0x395] & 15);
	}
	arcDiscreteWrite(0, SPRINT2_CRASHSND_DATA, board.map[0x396] & 15);
	bool const isTested = !(port(INB) & service[hw.kind]);
	board.dog = isTested != board.isTested ? DOG : board.dog;
	board.isTested = isTested;
	if (!isTested) {
		board.cpu.cpu.nmi = true;
		arc6502Seen(&board.cpu);
	}
}

static void frame(void) {
	if (!board.late) {
		blankBegins();
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arc6502Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, DOTS));
	show();

	static int32_t sums[2 * SAMPLES], both[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcDiscreteFrame(FRAME);
	for (unsigned n = 0; n < hw.sounds; n++) {
		memset(both, 0, sizeof(both));
		arcStreamMix(hw.sound[n], both, SAMPLES);
		for (unsigned i = 0; i < 2 * SAMPLES; i++) {
			sums[i] += hw.sounds == 1 || (i & 1) == n ? both[i] : 0;
		}
	}
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard sprint2Board = { "Atari's board of 1976 with cars or dominoes", load, unload, power, frame, mode };
