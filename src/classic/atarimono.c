/* Copyright (c) Mike Balfour, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/canyon.cpp, copsnrob.cpp and nitedrvr.cpp (BSD-3-Clause). */

// Three of Atari's boards of 1976 and 1977: a 6502, a map of one bit a dot, circuits for the sound, and what each game moves over its map: two
// ships and their bombs, four cars with a truck and shots, or the posts beside a road.

#include "atarimono.h"
#include "atarimonocircuits.h"
#include "blank.h"
#include "../cpu6502.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Time is in dots of the picture. A frame begins with the blank.
enum Kind { CANYON, COPSNROB, NITEDRVR };
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t dots, hertz;                    // a second; the second of the 6502, as MAME has it
	uint16_t cycle, line, lines, height;     // dots to a cycle, dots, lines, and lines that are seen
	uint16_t samples;                        // of sound in a frame
	uint8_t dog;                             // blanks after which the watchdog bites
} machines[] = {
	{ "canyon", CANYON, 6048000, 756000, 8, 384, 262, 240, 798, 8 },
	{ "copsnrob", COPSNROB, 7159090, 894886, 8, 457, 261, 200, 800, 0 },
	{ "nitedrvr", NITEDRVR, 6048000, 1008000, 6, 384, 262, 240, 798, 3 },
};
enum { WIDTH = 256, MAX_HEIGHT = 240, MAX_SAMPLES = 800, CARS = 4, POSTS = 16, SHOTS = 4, GEARS = 4 };
enum { FLASH_PART = 1000, FLASH = 757193754 };  // nitedrvr's crash counts down and turns the colors over: a 555 of 180K, 330 ohms and 1 uF
#define NEVER INT64_MAX

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	int64_t flash;                           // when the crash moves on, in thousandths of a dot
	uint8_t ram[0x200], moreRam[0x100];
	uint8_t map[0x400];
	uint8_t objects[0x200];                  // copsnrob: the shots, then the truck's lines. nitedrvr: the road's posts
	uint8_t cars[8], truck;                  // copsnrob: what the cars look like, where they are; the truck's place
	uint8_t gear, track, power, crash, isCrashing, isTurnedOver;
	uint8_t steps;                           // nitedrvr: of a line that goes up and down by itself
	uint8_t wheel, dog, isDogOff, late, spare;
	int32_t way;                             // nitedrvr: how far the wheel was turned that the program hasn't seen
	uint8_t spare2[4];
} board;

static struct {
	const struct Machine* m;
	uint8_t rom[0x10000];
	int64_t frame, blank;
	struct ArcTiles tiles, sprites, truck;
	const uint32_t* in[8];
	struct ArcPortLine blankBit;
	struct ArcStream* sound[2];
	unsigned sounds;
} hw;
static struct Arc6502Bus bus;

// --- Time ---

static int64_t now(void) {                   // of the access under way
	return arcTicks(&board.clock, board.cpu.clock - 1);
}
static bool isBlank(void) {
	return now() < hw.blank;
}
static void tell(int node, unsigned data) {
	arcDiscreteWrite((uint64_t) now(), node, data);
}

static uint8_t port(unsigned n) {            // with the blank's bit, where a port has it
	uint32_t const data = *hw.in[n];
	return (uint8_t) (n == 0 && hw.blankBit.mask ? (data & ~hw.blankBit.mask) | (isBlank() != hw.blankBit.low ? hw.blankBit.mask : 0) : data);
}

// --- canyon ---

enum { CANYON_IN2, CANYON_IN1, CANYON_SWITCHES };

static uint8_t canyonRead(uint16_t at) {
	at &= 0x3FFF;
	if (at >= 0x1800 && at < 0x2000) {
		return port(CANYON_SWITCHES) >> 2 * (~at & 3) & 3;
	} else if (at >= 0x1000) {
		return (uint8_t) ((port(CANYON_IN2) >> (at & 7) & 1) << 7 | (port(CANYON_IN1) >> (at & 3) & 1));
	}
	return 0;
}

static void canyonWrite(uint16_t at, uint8_t data) {
	at &= 0x3FFF;
	if (at == 0x0400 || at == 0x0401) {
		tell(at & 1 ? CANYON_MOTOR2_DATA : CANYON_MOTOR1_DATA, data & 0x0F);
	} else if (at == 0x0500) {
		tell(CANYON_EXPLODE_DATA, data >> 4);
	} else if (at == 0x0501) {
		board.dog = hw.m->dog;
	} else if ((at & 0x3E7C) == 0x0600) {        // a latch of eight bits: which and what are in the address
		static const int nodes[8] = { CANYON_WHISTLE1_EN, CANYON_WHISTLE2_EN, 0, 0, CANYON_ATTRACT1_EN, CANYON_ATTRACT2_EN, 0, 0 };
		int const node = nodes[(at >> 6 & 6) | (at & 1)];
		if (node) {
			tell(node, at >> 1 & 1);
		}
	}
}

static uint16_t dots[WIDTH * MAX_HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, MAX_HEIGHT, 0, 0, 0, 0 };
static const uint16_t pens[2][2] = { { 0, 1 }, { 2, 3 } };

static struct ArcCell canyonCell(unsigned column, unsigned row) {
	uint8_t const code = board.map[row << 5 | column];
	return (struct ArcCell) { code & 0x3F, pens[code >> 7], false, false };
}

static void box(int x, int y, int width, int height, uint16_t pen) {
	for (int row = y < 0 ? 0 : y; row < y + height && row < hw.m->height; row++) {
		for (int column = x < 0 ? 0 : x; column < x + width && column < WIDTH; column++) {
			dots[row * WIDTH + column] = pen;
		}
	}
}

static void canyonShow(void) {
	const uint8_t* const places = board.map + 0x3D0;
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, canyonCell);
	for (unsigned n = 0; n < 2; n++) {
		uint8_t const code = places[2 * n + 9];
		arcDraw(&canvas, &hw.sprites, code >> 3, (const uint16_t[]) { ARC_CLEAR, pens[n][1] }, !(code & 0x80), false, 224 - places[2 * n + 1], 240 - places[2 * n + 8]);
	}
	for (unsigned n = 0; n < 2; n++) {
		box(254 - places[2 * n + 5], 246 - places[2 * n + 12], 2, 2, (uint16_t) (1 + 2 * n));
	}
}

// --- copsnrob ---

enum { COPSNROB_LEVERS, COPSNROB_SWITCHES = 4, COPSNROB_IN1, COPSNROB_IN2 };

static uint8_t copsnrobRead(uint16_t at) {
	at &= 0x1FFF;
	if (at == 0x1000) {
		return isBlank() ? 0 : 0x80;
	} else if (at > 0x1000 && at <= 0x101A && (at & 3) == 2) {
		unsigned const from = (at - 0x1002u) >> 2, value = port(from), place = value & 0x7F;
		return (uint8_t) (from < COPSNROB_SWITCHES ? (value & 0x80) | (0x7F ^ 0x40 >> (place < 6 ? place : 6)) : value);  // a gun has a line for each of its 7 places
	}
	return at >= 0x0800 && at < 0x0900 ? board.objects[at & 0xFF] : 0;
}

static void copsnrobWrite(uint16_t at, uint8_t data) {
	at &= 0x1FFF;
	if (at >= 0x0500 && at < 0x0508) {
		static const int nodes[8] = { COPSNROB_MOTOR3_INV, COPSNROB_MOTOR2_INV, COPSNROB_MOTOR1_INV, COPSNROB_MOTOR0_INV, COPSNROB_SCREECH_INV, COPSNROB_CRASH_INV, 0,
			COPSNROB_AUDIO_ENABLE };
		if (nodes[at & 7]) {
			tell(nodes[at & 7], data & 1);
		}
	} else if (at == 0x0600) {
		board.truck = data;
	} else if (at >= 0x0700 && at < 0x0900) {
		board.objects[at < 0x0800 ? 0x100 | (at & 0xFF) : at & 0xFF] = data;
	} else if (at >= 0x0900 && at < 0x0904) {
		board.cars[at & 3] = data;
	} else if (at >= 0x0A00 && at < 0x0A04) {
		board.cars[4 + (at & 3)] = data;
	}
}

static struct ArcCell copsnrobCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.map[row << 5 | (31 - column)] & 0x3F, pens[0], false, false };
}

static void copsnrobShow(void) {
	static const uint16_t white[2] = { ARC_CLEAR, 1 };
	static const uint8_t across[CARS] = { 0xE4, 0xC4, 0x24, 0x04 };
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, copsnrobCell);
	for (unsigned n = 0; n < CARS; n++) {
		if (board.cars[4 + n]) {
			arcDraw(&canvas, &hw.sprites, board.cars[n], white, n < 2, false, across[n], 256 - board.cars[4 + n]);
		}
	}
	// The truck's place is where a line that is switched on meets the first or the last of its 32 lines: a truck can roll off the top.
	const uint8_t* const lines = board.objects + 0x100;
	for (int y = 0; y < 256; y++) {
		if (lines[255 - y]) {
			if ((board.truck & 0x1F) == ((y + 31) & 0x1F)) {
				y += 31;
				arcDraw(&canvas, &hw.truck, 0, white, false, false, 0x80, 256 - y);
			} else if ((board.truck & 0x1F) == (y & 0x1F)) {
				arcDraw(&canvas, &hw.truck, 0, white, false, false, 0x80, 256 - y);
			}
		}
	}
	for (int x = 1; x < WIDTH; x++) {            // shots: where a column's bit and a line's meet
		uint8_t const columns = board.objects[x] & 0x0F;
		for (unsigned y = 0; y < hw.m->height && columns; y++) {
			if (board.objects[y] >> 4 & columns) {
				dots[y * WIDTH + (unsigned) (WIDTH - x)] = 1;
			}
		}
	}
}

// --- nitedrvr ---

enum { NITEDRVR_SWITCHES1, NITEDRVR_SWITCHES0, NITEDRVR_SWITCHES2, NITEDRVR_IN0, NITEDRVR_GEARS, NITEDRVR_WHEEL };

static uint8_t turnRead(void) {                // a step of the wheel at a time, and which way
	uint8_t const at = port(NITEDRVR_WHEEL);
	int turned = at - board.wheel;
	board.wheel = at;
	turned += turned > 128 ? -256 : turned < -128 ? 256 : 0;
	board.way += turned / 4;
	if (!board.way) {
		return 0;
	}
	bool const isRight = board.way > 0;
	board.way += isRight ? -1 : 1;
	return isRight ? 0xC0 : 0x80;
}

static bool isMap(uint16_t at) {
	return (at & 0xFE00) == 0x0200 || (at & 0xFC00) == 0x8000;
}

static uint8_t nitedrvrRead(uint16_t at) {
	if (isMap(at)) {
		return board.map[at & 0x7F];
	} else if (at >= 0x0600 && at < 0x0800) {
		uint8_t const gears = port(NITEDRVR_GEARS) >> 4;
		for (unsigned n = GEARS; n--; ) {
			board.gear = gears >> n & 1 ? (uint8_t) n : board.gear;
		}
		switch (at & 3) {
		case 0: return port(NITEDRVR_SWITCHES0);
		case 1: return port(NITEDRVR_SWITCHES1);
		case 2: return (uint8_t) (0xF0 & ~(0x10 << board.gear));
		default: return port(NITEDRVR_SWITCHES2) | turnRead();
		}
	} else if (at >= 0x0800 && at < 0x0A00) {
		uint8_t const in = port(NITEDRVR_IN0);
		board.steps = (uint8_t) ((board.steps + 1) % 3);
		for (unsigned n = 3; n--; ) {
			board.track = in >> (4 + n) & 1 ? (uint8_t) n : board.track;
		}
		switch (at & 7) {
		case 4: return board.track == 1 ? 0x80 : 0;
		case 5: return board.track == 0 ? 0x80 : 0;
		case 6: return board.steps == 0 ? 0x80 : 0;
		case 7: return 0;
		default: return (uint8_t) ((in >> (at & 7) & 1) << 7);
		}
	}
	return 0;
}

static void nitedrvrWrite(uint16_t at, uint8_t data) {
	if (isMap(at)) {
		board.map[at & 0x7F] = data;
	} else if (at >= 0x0400 && at < 0x0600) {
		if ((at & 0x30) == 0x30) {
			board.dog = hw.m->dog;
		} else {
			board.objects[at & 0x3F] = data;
		}
	} else if (at >= 0x0A00 && at < 0x0C00) {
		tell(NITEDRVR_MOTOR_DATA, data & 0x0F);
		tell(NITEDRVR_SKID1_EN, data & 0x10);
		tell(NITEDRVR_SKID2_EN, data & 0x20);
	} else if (at >= 0x0C00 && at < 0x0E00) {
		board.power = data & 1;
		tell(NITEDRVR_CRASH_EN, data & 1);
		tell(NITEDRVR_ATTRACT_EN, data & 2);
		if (!board.power) {
			board.isCrashing = 1, board.crash = 15, board.isTurnedOver = 1;
		}
		tell(NITEDRVR_BANG_DATA, board.isCrashing ? board.crash : 0);
	}
}

static void taken(void) {
	board.cpu.cpu.irq = 0;
}

static void event(int64_t cycles) {            // nitedrvr's 555
	(void) cycles;
	if (board.power && board.isCrashing) {
		board.crash--;
		arcDiscreteWrite((uint64_t) (board.flash / FLASH_PART), NITEDRVR_BANG_DATA, board.crash);
		board.isCrashing = board.crash != 0;
		board.isTurnedOver = board.crash & 1;
	}
	board.flash += FLASH;
	board.cpu.event = arcCycles(&board.clock, (uint64_t) (board.flash / FLASH_PART));
}

static void nitedrvrShow(void) {
	for (unsigned n = 0; n < 0x80; n++) {        // letters, with a line's height between their lines
		arcDraw(&canvas, &hw.tiles, board.map[n], pens[0], false, false, (int) (n & 31) * 8, (int) (n >> 5) * 16);
	}
	for (unsigned n = 0; n < POSTS; n++) {
		uint8_t const size = board.objects[32 + n];
		box(board.objects[n], board.objects[16 + n], size >> 4, 16 - (size & 15), 1);
	}
}

// --- The board ---

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	arcDiscreteReset();
	board.cpu.cpu.irq = 0;
	board.gear = 0, board.track = 0, board.way = 0, board.power = 0, board.crash = 15, board.isCrashing = 0, board.steps = 0, board.wheel = 0;
	board.dog = hw.m->dog;
	if (hw.m->kind == NITEDRVR) {
		board.flash = FLASH;
	} else {                                     // the latches
		static const int nodes[2][7] = { { CANYON_WHISTLE1_EN, CANYON_WHISTLE2_EN, CANYON_ATTRACT1_EN, CANYON_ATTRACT2_EN, 0 },
			{ COPSNROB_MOTOR0_INV, COPSNROB_MOTOR1_INV, COPSNROB_MOTOR2_INV, COPSNROB_MOTOR3_INV, COPSNROB_CRASH_INV, COPSNROB_SCREECH_INV, COPSNROB_AUDIO_ENABLE } };
		for (unsigned i = 0; i < 7 && nodes[hw.m->kind][i]; i++) {
			arcDiscreteWrite(0, nodes[hw.m->kind][i], 0);
		}
	}
}

static void clockSet(void) {                 // MAME's clocks are whole numbers of hertz
	board.clock.hertz = (uint64_t) (arcMameLike ? hw.m->hertz : hw.m->dots) * arcCpuPercent / 100;
	board.clock.base = (uint64_t) hw.m->dots * (arcMameLike ? 1 : hw.m->cycle);
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.gear &= 3, board.track %= 3, board.steps %= 3, board.power &= 1, board.isCrashing &= 1, board.isTurnedOver &= 1, board.crash &= 15, board.late &= 1;
	board.flash = board.flash < 0 || board.flash > FLASH ? FLASH : board.flash;
	board.cpu.event = NEVER;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites), arcTilesFree(&hw.truck);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 1, .count = 64, .step = 64 };
	for (unsigned i = 0; i < 32; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	if (hw.m->kind != CANYON) {
		if (!arcTilesLoad(&hw.tiles, arcMemory(hw.m->kind == COPSNROB ? "chars" : "gfx"), &l)) {
			return false;
		}
		if (hw.m->kind == NITEDRVR) {
			return true;
		}
		l.width = l.height = 32, l.count = 16, l.step = 1024;
		for (unsigned i = 0; i < 32; i++) {
			l.x[i] = i ^ 7, l.y[i] = i * 32;
		}
		if (!arcTilesLoad(&hw.sprites, arcMemory("car"), &l)) {
			return false;
		}
		l.width = 16, l.count = 1, l.step = 1024;
		for (unsigned i = 0; i < 32; i++) {
			l.x[i] = i < 16 ? (3 - i / 4) * 256 + 4 + i % 4 : 0, l.y[i] = i * 8;
		}
		return arcTilesLoad(&hw.truck, arcMemory("truck"), &l);
	}
	l.step = 128;
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i < 4 ? 4 + i : 8 + i, l.y[i] = i * 16;
	}
	if (!arcTilesLoad(&hw.tiles, arcMemory("tiles"), &l)) {
		return false;
	}
	l.width = 32, l.height = 16, l.count = 4, l.step = 512;
	for (unsigned i = 0; i < 32; i++) {
		l.x[i] = (i & 16) << 4 | (i & 8) | (~i & 7), l.y[i] = i < 16 ? i * 16 : 0;
	}
	return arcTilesLoad(&hw.sprites, arcMemory("sprites"), &l);
}

static void mapSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	switch (hw.m->kind) {
	case CANYON:
		for (unsigned at = 0; at < 0x10000; at += 0x4000) {
			arc6502Map(&bus, at, at + 0x00FF, board.ram, board.ram);
			arc6502Map(&bus, at + 0x0100, at + 0x01FF, board.ram, board.ram);
			arc6502Map(&bus, at + 0x0800, at + 0x0BFF, board.map, board.map);
			arc6502Map(&bus, at + 0x2000, at + 0x3FFF, hw.rom + 0x2000, NULL);
		}
		bus.readOther = canyonRead, bus.writeOther = canyonWrite;
		break;
	case COPSNROB:
		for (unsigned at = 0; at < 0x10000; at += 0x2000) {
			arc6502Map(&bus, at, at + 0x01FF, board.ram, board.ram);
			arc6502Map(&bus, at + 0x0B00, at + 0x0BFF, board.moreRam, board.moreRam);
			arc6502Map(&bus, at + 0x0C00, at + 0x0FFF, board.map, board.map);
			arc6502Map(&bus, at + 0x1200, at + 0x1FFF, hw.rom + 0x1200, NULL);
		}
		bus.readOther = copsnrobRead, bus.writeOther = copsnrobWrite;
		break;
	case NITEDRVR:
		arc6502Map(&bus, 0x0000, 0x00FF, board.ram, board.ram);
		arc6502Map(&bus, 0x0100, 0x01FF, board.ram, board.ram);
		arc6502Map(&bus, 0x9000, 0x9FFF, hw.rom + 0x9000, NULL);
		arc6502Map(&bus, 0xFF00, 0xFFFF, hw.rom + 0xFF00, NULL);
		bus.readOther = nitedrvrRead, bus.writeOther = nitedrvrWrite, bus.event = event, bus.acknowledge = taken;
		break;
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const rom = arcMemory("maincpu");
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].name, arcGame.set->machine)) {
			hw.m = &machines[i];
		}
	}
	if (!hw.m || !rom || rom->size > sizeof(hw.rom) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data, rom->size);
	hw.frame = (int64_t) hw.m->line * hw.m->lines, hw.blank = (int64_t) hw.m->line * (hw.m->lines - hw.m->height);
	static const char* const tags[3][8] = { { "IN2", "IN1", "DSW" }, { "CTRL1", "CTRL2", "CTRL3", "CTRL4", "DSW", "IN1", "IN2" },
		{ "DSW1", "DSW0", "DSW2", "IN0", "GEARS", "STEER" } };
	for (unsigned i = 0; i < 8 && tags[hw.m->kind][i]; i++) {
		hw.in[i] = arcPort(tags[hw.m->kind][i]);
	}
	arcPortLines(tags[hw.m->kind][0], &hw.blankBit, 1);

	canvas.height = hw.m->height;
	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = hw.m->height;
	arcOutput.frameRate = (double) hw.m->dots / (double) hw.frame, arcOutput.soundRate = hw.m->samples * arcOutput.frameRate;
	mapSet();
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), hw.m->kind == CANYON ? 0x0800 : hw.m->kind == COPSNROB ? 0x0C00 : 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.objects, 0x100, hw.m->kind == COPSNROB ? 0x0800 : 0x0400 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	const struct ArcNodeEntry* const circuit = hw.m->kind == CANYON ? canyonCircuit() : hw.m->kind == COPSNROB ? copsnrobCircuit() : nitedrvrCircuit();
	if (!arcDiscreteLoad(circuit, hw.m->dots, NULL, problem, size)) {
		unload();
		return false;
	}
	hw.sounds = hw.m->kind == NITEDRVR ? 1 : 2;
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
	board.cpu.event = NEVER;
	board.late = arcMameLike;
}

static void frame(void) {
	if (!board.late) {                           // the blank begins
		if (board.dog && !board.isDogOff && !--board.dog) {
			reset();
		}
		if (hw.m->kind == CANYON) {
			board.cpu.cpu.nmi = true;
		} else if (hw.m->kind == NITEDRVR) {
			board.cpu.cpu.irq = 1;
		}
		arc6502Seen(&board.cpu);
	}
	int64_t const cycles = arcCycles(&board.clock, (uint64_t) hw.frame);
	board.cpu.event = hw.m->kind == NITEDRVR ? arcCycles(&board.clock, (uint64_t) (board.flash / FLASH_PART)) : NEVER;
	arc6502Run(&board.cpu, &bus, blankCycles(&board.clock, (uint64_t) hw.frame, hw.m->dots));

	arcCanvasStart(&canvas, 0);
	uint32_t colors[4] = { 0x000000, 0xFFFFFF, 0, 0 };
	switch (hw.m->kind) {
	case CANYON:
		canyonShow();
		colors[0] = colors[2] = 0x808080, colors[1] = 0x000000, colors[3] = 0xFFFFFF;
		bool const isTested = *hw.in[CANYON_IN2] & 0x10;
		board.dog = isTested != board.isDogOff ? hw.m->dog : board.dog;
		board.isDogOff = isTested;
		break;
	case COPSNROB:
		copsnrobShow();
		break;
	case NITEDRVR:
		nitedrvrShow();
		colors[board.isTurnedOver] = 0x000000, colors[!board.isTurnedOver] = 0xFFFFFF;
		break;
	}
	arcCanvasShow(&canvas, 0, 0, colors);

	static int32_t sums[2 * MAX_SAMPLES], both[2 * MAX_SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcDiscreteFrame((uint64_t) hw.frame);
	for (unsigned n = 0; n < hw.sounds; n++) {
		memset(both, 0, sizeof(both));
		arcStreamMix(hw.sound[n], both, hw.m->samples);
		for (unsigned i = 0; i < 2u * hw.m->samples; i++) {
			sums[i] += hw.sounds == 1 || (i & 1) == n ? both[i] : 0;
		}
	}
	arcSoundFinish(sums, hw.m->samples);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, (uint64_t) hw.frame);
	board.flash -= hw.m->kind == NITEDRVR ? hw.frame * FLASH_PART : 0;
	board.cpu.event = NEVER;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard atariMonoBoard = { "Atari's boards of 1976 and 1977", load, unload, power, frame, mode };
