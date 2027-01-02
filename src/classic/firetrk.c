/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/firetrk.cpp (BSD-3-Clause). */

// Atari's driving boards of 1977 to 1979: a 6800, a road that rolls under a car in the middle, letters at both sides, and circuits that notice what
// the car is on. firetrk adds a trailer, montecar other cars.

#include "blank.h"
#include "firetrkcircuits.h"
#include "../cpu6801.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

// Time is in dots of the picture. A frame begins with the blank.
enum { WIDTH = 320, HEIGHT = 240, LINE = 384, LINES = 262, FRAME = LINE * LINES, BLANK = LINE * (LINES - HEIGHT), DOG = 5, SAMPLES = 798 };
enum { DOTS = 6048000, HERTZ = 1008000, TEST_HERTZ = 756000, CYCLE = 6, TEST_CYCLE = 8 };
enum { PULSE = 64 };                         // of the interrupts that come every 32 lines
enum { LEFT = 42, RIGHT = 278, CAR_X = 144, CAR_Y = 104, ROAD_X = 37 };  // where the road is seen
enum Kind { FIRETRK, SUPERBUG, MONTECAR };
enum { BIT_0, BIT_6, BIT_7, DIP_0, DIP_1, STEER_1, STEER_2, GEAR, HORN, PORTS };
enum { SCROLL_X, SCROLL_Y, CAR, OTHER, OTHER_X, OTHER_Y, LATCHES };

static struct {
	struct Arc6801 cpu;
	struct ArcClock clock;
	uint8_t ram[0x100];                      // superbug's; the others have only what is seen
	uint8_t letters[0x100], road[0x100];
	uint8_t latch[LATCHES];
	uint8_t crashed[2], skids[2];
	uint8_t dial[2], turned[2], isStill[2];  // which way a wheel was turned, and that it wasn't since the program asked last
	uint8_t gear, gears, flash, blink, dog, isTested, switched, horn, late;
	uint8_t spare[4];
} board;

static struct {
	enum Kind kind;
	uint8_t rom[0x2000];
	const uint8_t *cars, *others, *roads;    // their dots: cars of a bit a dot, or montecar's of two; the trailer or the other car
	struct ArcTiles letters, road;
	const uint32_t* in[PORTS];
	uint32_t colors[46];
	struct ArcStream* sound;
} hw;
static struct Arc6801Bus bus;

static int64_t now(void) {                   // of the instruction under way
	return arcTicks(&board.clock, board.cpu.clock);
}
static void tell(int node, unsigned data) {
	int64_t const at = now();
	arcDiscreteWrite((uint64_t) (at > 0 ? at : 0), node, data);
}
static uint8_t port(unsigned n) {
	return (uint8_t) *hw.in[n];
}

// --- What the program reads ---

enum Line { GEAR_0, GEAR_1, GEAR_2, TURNED_1, TURNED_2, STILL_1, STILL_2, CRASH, CRASH_1, CRASH_2, SKID, SKID_1, SKID_2, BEAM, NO_BEAM };
struct Answer {                              // a bit of a port that the board itself answers
	uint8_t port, bit;
	enum Line line;
};
static const struct Answer answers[3][10] = {
	{ { BIT_0, 2, TURNED_1 }, { BIT_0, 3, TURNED_2 }, { BIT_0, 6, SKID }, { BIT_6, 5, NO_BEAM }, { BIT_7, 2, STILL_1 }, { BIT_7, 3, STILL_2 }, { BIT_7, 6, CRASH },
		{ PORTS, 0, BEAM } },
	{ { BIT_0, 0, GEAR_1 }, { BIT_0, 2, TURNED_1 }, { BIT_0, 6, SKID_1 }, { BIT_7, 0, GEAR_2 }, { BIT_7, 1, GEAR_0 }, { BIT_7, 2, STILL_1 }, { BIT_7, 6, CRASH_1 },
		{ PORTS, 0, BEAM } },
	{ { BIT_6, 0, GEAR_0 }, { BIT_6, 1, GEAR_1 }, { BIT_6, 2, GEAR_2 }, { BIT_6, 5, BEAM }, { BIT_6, 6, TURNED_1 }, { BIT_6, 7, SKID_2 }, { BIT_7, 6, STILL_1 },
		{ BIT_7, 7, SKID_1 }, { PORTS, 0, BEAM } },
};

static bool isOn(enum Line line) {
	switch (line) {
	case GEAR_0: case GEAR_1: case GEAR_2: return board.gear == (unsigned) line - GEAR_0;
	case TURNED_1: case TURNED_2: return board.turned[line - TURNED_1];
	case STILL_1: case STILL_2: return board.isStill[line - STILL_1];
	case CRASH: return board.crashed[0] | board.crashed[1];
	case CRASH_1: case CRASH_2: return board.crashed[line - CRASH_1];
	case SKID: return board.skids[0] | board.skids[1];
	case SKID_1: case SKID_2: return board.skids[line - SKID_1];
	case BEAM: return now() < BLANK;
	case NO_BEAM: return now() >= BLANK;
	}
	return false;
}

static uint8_t inputRead(unsigned bit) {     // a line of each of three ports
	static const uint8_t none[3] = { PORTS, BIT_6, BIT_0 }, places[3] = { 0, 6, 7 };
	for (unsigned n = 0; n < (hw.kind == FIRETRK ? 2 : 1); n++) {
		uint8_t const dial = port(STEER_1 + n);
		int const by = arcMameLike ? dial - board.dial[n] : (int8_t) (dial - board.dial[n]);
		if (by) {
			board.isStill[n] = 0, board.turned[n] = by < 0;
			board.dial[n] = dial;
		}
	}
	uint8_t data = 0;
	for (unsigned n = BIT_0; n <= BIT_7; n++) {
		unsigned on = n == none[hw.kind] ? 0 : port(n) >> bit & 1;
		for (const struct Answer* a = answers[hw.kind]; a->port != PORTS; a++) {
			on = a->port == n && a->bit == bit ? isOn(a->line) : on;
		}
		data |= (uint8_t) (on << places[n]);
	}
	if (hw.kind == MONTECAR) {
		data |= (uint8_t) (board.crashed[0] << 1 | board.crashed[1]);
	}
	return data;
}

static uint8_t switchRead(unsigned pair) {
	uint8_t const all = port(DIP_0);
	uint8_t const two = hw.kind == MONTECAR ? (uint8_t) ((all >> (3 - pair) & 1) | (all >> (7 - pair) & 1) << 1) : all >> 2 * pair & 3;
	return port(DIP_1) | two;
}

// --- What it writes ---

enum Write { NONE, TO_SCROLL_Y, TO_SCROLL_X, TO_CRASH, TO_SKID, TO_CAR, TO_STEER, TO_DOG, TO_BLINK, TO_MOTOR, TO_BANG, TO_SCREECH, TO_OTHER_X, TO_OTHER_Y, TO_OTHER, TO_OUT,
	TO_OUT2, TO_MORE };
static const uint8_t writes[2][16] = {
	{ TO_SCROLL_Y, TO_SCROLL_X, TO_CRASH, TO_SKID, TO_CAR, TO_STEER, TO_DOG, TO_BLINK, TO_MOTOR, TO_BANG, TO_SCREECH, TO_OTHER_X, TO_OTHER_Y, TO_OTHER, TO_OUT, TO_OUT2 },
	{ TO_SCROLL_Y, TO_SCROLL_X, TO_CRASH, TO_SKID, TO_CAR, TO_STEER, TO_DOG, TO_BLINK, NONE, TO_MORE, NONE, TO_OUT, TO_MOTOR, TO_BANG, TO_SCREECH, NONE },
};

static void latchWrite(enum Write which, unsigned low, uint8_t data) {
	bool const isOthers = hw.kind == MONTECAR;
	switch (which) {
	case TO_SCROLL_Y: board.latch[SCROLL_Y] = data; break;
	case TO_SCROLL_X: board.latch[SCROLL_X] = data; break;
	case TO_CAR: board.latch[CAR] = data; break;
	case TO_OTHER_X: board.latch[OTHER_X] = data; break;
	case TO_OTHER_Y: board.latch[OTHER_Y] = data; break;
	case TO_OTHER: board.latch[OTHER] = data; break;
	case TO_CRASH:                               // (montecar: all that the other car touched)
		board.crashed[1] = 0;
		board.skids[1] = isOthers ? 0 : board.skids[1], board.crashed[0] = isOthers ? board.crashed[0] : 0;
		break;
	case TO_SKID:
		board.skids[0] = 0;
		if (isOthers) {
			board.crashed[0] = 0;
		} else {
			board.skids[1] = 0;
			tell(FIRETRUCK_SKID_EN, 1);
		}
		break;
	case TO_STEER: board.isStill[0] = board.isStill[1] = 1; break;
	case TO_DOG: board.dog = DOG; break;
	case TO_BLINK:
		if (isOthers) {
			tell(MONTECAR_SKID_EN, 1);
		} else {
			board.blink = 1;
		}
		break;
	case TO_MOTOR:
		if (hw.kind != SUPERBUG) {
			tell(FIRETRUCK_SIREN_DATA, data >> 4);
		}
		tell(FIRETRUCK_MOTOR_DATA, data & 0x0F);
		break;
	case TO_BANG: tell(FIRETRUCK_CRASH_DATA, data >> 4); break;
	case TO_SCREECH: tell(FIRETRUCK_SKID_EN, 0); break;
	case TO_OUT:
		if (hw.kind == SUPERBUG) {                 // (what is in the address)
			tell(SUPERBUG_ATTRACT_EN, low & 2);
			board.flash = low >> 2 & 1;
		} else if (isOthers) {
			tell(MONTECAR_ATTRACT_INV, data & 0x04);
		} else {
			board.flash = data >> 2 & 1;
			tell(FIRETRUCK_ATTRACT_EN, data & 0x10);
			tell(FIRETRUCK_BELL_EN, data & 0x80);
		}
		break;
	case TO_OUT2:
		if (isOthers) {
			board.flash = data >> 7;
			tell(MONTECAR_BEEPER_EN, data & 0x10);
			tell(MONTECAR_DRONE_LOUD_DATA, data & 0x0F);
			break;
		}
		tell(FIRETRUCK_XTNDPLY_EN, data);
		break;
	case TO_MORE: tell(SUPERBUG_ASR_EN, data); break;
	case NONE: break;
	}
}

static uint8_t read(uint16_t at) {
	if (hw.kind == SUPERBUG) {
		at &= 0x1FFF;
		if (at < 0x0100) {
			return board.ram[at];
		} else if (at >= 0x0200 && at < 0x0220) {
			return inputRead(at & 7);
		} else if (at >= 0x0240 && at < 0x0260) {
			return switchRead(at & 3);
		}
		return at >= 0x0400 && at < 0x0420 ? board.letters[at & 0x1F] : at >= 0x0500 && at < 0x0600 ? board.road[at & 0xFF] : 0;
	}
	at &= 0x3FFF;
	return at < 0x0800 ? board.letters[at & 0xFF] : at < 0x1000 ? board.road[at & 0xFF] : at < 0x1800 ? 0 : at < 0x1C00 ? inputRead(at & 7) : switchRead(at & 3);
}

static void write(uint16_t at, uint8_t data) {
	if (hw.kind == SUPERBUG) {
		at &= 0x1FFF;
		if (at < 0x0100) {
			board.ram[at] = data;
		} else if (at < 0x0300) {
			latchWrite((enum Write) writes[1][(at - 0x0100) >> 5], at & 0x0F, data);
		} else if (at >= 0x0400 && at < 0x0420) {
			board.letters[at & 0x1F] = data;
		} else if (at >= 0x0500 && at < 0x0600) {
			board.road[at & 0xFF] = data;
		}
		return;
	}
	at &= 0x3FFF;
	if (at < 0x1000) {
		(at < 0x0800 ? board.letters : board.road)[at & 0xFF] = data;
	} else if (at < 0x1800 && !(at & 0x0300)) {
		latchWrite((enum Write) writes[0][(at >> 7 & 8) | (at >> 5 & 7)], 0, data);
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

struct Thing {                               // a car or a trailer
	const uint8_t* rom;
	int x, y, size;
	uint8_t code;
	bool flipX, flipY, isTurned;             // turned: a quarter further round, from the other way through its ROM
};

static struct Thing thing(unsigned n) {
	struct Thing t = { .x = CAR_X, .y = CAR_Y, .size = 32 };
	uint8_t const how = board.latch[n ? OTHER : CAR], x = board.latch[OTHER_X], y = board.latch[OTHER_Y];
	if (hw.kind == MONTECAR) {
		t.rom = n ? hw.others : hw.cars;
		t.code = how & 7, t.flipX = how & 0x10, t.flipY = how & 0x08;
		if (n) {
			t.x = (t.flipX ? x - 31 : 224 - x) + 34, t.y = t.flipY ? y - 31 : 224 - y;
		}
	} else if (n) {
		t.rom = hw.others, t.size = 64;
		t.code = how & 7, t.flipX = how & 0x08, t.flipY = how & 0x10;
		t.x = (t.flipX ? x - 63 : 192 - x) + 36, t.y = t.flipY ? y - 63 : 192 - y;
	} else {
		t.rom = hw.cars;
		t.code = (hw.kind == SUPERBUG ? ~how : how) & 3, t.flipX = how & 0x04, t.flipY = how & 0x08, t.isTurned = how & 0x10;
	}
	return t;
}

static unsigned bitAt(const uint8_t* rom, unsigned bit) {
	return rom[bit >> 3] >> (~bit & 7) & 1;
}

static unsigned thingDot(const struct Thing* t, int x, int y) {
	unsigned const last = (unsigned) t->size - 1;
	unsigned across = t->flipX ? last - (unsigned) x : (unsigned) x, down = t->flipY ? last - (unsigned) y : (unsigned) y;
	if (hw.kind == MONTECAR) {
		unsigned const at = t->code * 0x800u + down * 64 + across * 2;
		return bitAt(t->rom, at) << 1 | bitAt(t->rom, at + 1);
	} else if (t->size == 64) {
		return bitAt(t->rom, t->code * 0x1000u + down * 64 + across);
	}
	if (t->isTurned) {
		unsigned const from = across;
		across = down, down = from;
	}
	if (hw.kind == SUPERBUG) {                   // a bit of each car side by side
		return bitAt(t->rom, t->code + across * 0x100 + 4 + down * 8);
	}
	// (the last line comes from where another one does)
	return bitAt(t->rom, t->code * 0x800u + across * 64 + (down == 31 ? 0x3B : down / 4 * 8 + 4 + down % 4));
}

static unsigned roadDot(uint8_t code, unsigned x, unsigned y) {
	code &= 0x3F;
	if (hw.kind == SUPERBUG) {                   // four bits of each byte, the last first
		return bitAt(hw.roads, code * 0x200u + y * 32 + (x / 4 * 8 + 7 - x % 4));
	}
	return bitAt(hw.roads, code * 0x100u + y * 16 + x);
}

// What is under the n-th thing: 1 for what it crashes on, 2 for what it skids on
static unsigned under(uint8_t code, unsigned dot) {
	if (hw.kind == MONTECAR) {
		static const uint8_t what[4][2] = { { 0, 0 }, { 2, 0 }, { 2, 1 }, { 2, 2 } };
		return what[(code & 0x30) == 0x30 ? 0 : (const uint8_t[]) { 3, 2, 2, 1 }[code >> 6]][dot];
	}
	code &= 0x3F;
	if (dot) {
		return 0;
	}
	return hw.kind == SUPERBUG ? code < 8 ? 2 : code >= 0x10 : code >= 0x0C && code < 0x10 ? 2 : code >= 0x10 || code < 4;
}

static void touch(unsigned n) {
	struct Thing const t = thing(n);
	for (int y = t.y < 0 ? 0 : t.y; y < t.y + t.size && y < HEIGHT; y++) {
		for (int x = t.x < LEFT ? LEFT : t.x; x < t.x + t.size && x < RIGHT; x++) {
			if (thingDot(&t, x - t.x, y - t.y)) {
				unsigned const across = (unsigned) (x - ROAD_X + board.latch[SCROLL_X]) & 0xFF, down = (unsigned) (y + board.latch[SCROLL_Y]) & 0xFF;
				uint8_t const code = board.road[down / 16 * 16 + across / 16];
				unsigned const what = under(code, roadDot(code, across & 15, down & 15));
				board.crashed[n] |= what == 1, board.skids[n] |= what == 2;
			}
		}
	}
}

static const uint16_t (*roadPens)[2];
static struct ArcCell cell(unsigned column, unsigned row) {
	uint8_t const code = board.road[row * 16 + column], kind = code & 0x3F;
	bool const isDark = board.blink && (hw.kind == FIRETRK ? kind >= 0x04 && kind < 0x0C : hw.kind == SUPERBUG && kind >= 0x08 && kind < 0x10);
	return (struct ArcCell) { kind, roadPens[(isDark ? 0 : code >> 6) | (board.flash ? 4 : 0)], false, false };
}

static void show(void) {
	// Colors: black, two grays, white. montecar: the places in its table of colors, which has a byte for what is over what.
	static const uint16_t pens[8][2] = { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 3, 3 }, { 2, 3 }, { 1, 3 }, { 0, 3 } };
	static const uint16_t montecarPens[8][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 8, 9 }, { 10, 11 }, { 12, 13 }, { 14, 15 } };
	bool const isOthers = hw.kind == MONTECAR;
	uint16_t const black = isOthers ? 44 : 0;
	roadPens = isOthers ? montecarPens : pens;
	arcCanvasStart(&canvas, black);
	canvas.left = LEFT, canvas.right = RIGHT;
	arcMap(&canvas, &hw.road, 16, 16, (unsigned) (board.latch[SCROLL_X] - ROAD_X) & 0xFF, board.latch[SCROLL_Y], false, false, cell);
	for (unsigned n = 0; n < (hw.kind == SUPERBUG ? 1 : 2); n++) {
		struct Thing const t = thing(n);
		unsigned const color = !n ? 24 : 28 + 4 * ((board.latch[CAR] >> 6 & 2) | (board.latch[OTHER] >> 7));
		for (int y = t.y < 0 ? 0 : t.y; y < t.y + t.size && y < HEIGHT; y++) {
			for (int x = t.x < LEFT ? LEFT : t.x; x < t.x + t.size && x < RIGHT; x++) {
				unsigned const dot = thingDot(&t, x - t.x, y - t.y);
				if (dot) {
					dots[y * WIDTH + x] = (uint16_t) (isOthers ? color + dot : board.flash ? 0 : 3);
				}
			}
		}
	}
	canvas.left = 0, canvas.right = WIDTH;
	uint16_t const ink[2] = { black, isOthers ? 45 : 3 };
	unsigned const rows = isOthers ? 32 : 16, height = isOthers ? 8 : 16;
	for (unsigned i = 0; i < rows; i++) {
		arcDraw(&canvas, &hw.letters, board.letters[i] % hw.letters.count, ink, false, false, isOthers ? 24 : 296, (int) (i * height));
		arcDraw(&canvas, &hw.letters, board.letters[rows + i] % hw.letters.count, ink, false, false, isOthers ? 16 : 8, (int) (i * height));
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- The board ---

static void clockSet(void) {                 // the switch for the test slows the processor
	board.clock.hertz = (uint64_t) (board.isTested ? TEST_HERTZ : HERTZ) * arcCpuPercent / 100;
	board.clock.base = DOTS;
}

static void reset(void) {
	arc6801Reset(&board.cpu, &bus);
	arcDiscreteReset();
	board.dog = DOG, board.isTested = 0;
	clockSet();
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6801Loaded(&board.cpu);
	for (unsigned n = 0; n < 2; n++) {
		board.crashed[n] &= 1, board.skids[n] &= 1, board.turned[n] &= 1, board.isStill[n] &= 1;
	}
	board.flash &= 1, board.isTested &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.road);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 1 };
	for (unsigned i = 0; i < 16; i++) {          // letters: the lower halves of their bytes, and which byte comes first
		unsigned const byte = (i / 4 + (hw.kind == FIRETRK ? 3 : 1)) % 4;
		l.x[i] = byte * 8 + 4 + i % 4, l.y[i] = i * 32;
	}
	l.count = 32, l.step = 0x200;
	if (hw.kind == MONTECAR) {
		for (unsigned i = 0; i < 8; i++) {
			l.x[i] = i < 4 ? 12 + i : i, l.y[i] = i * 16;
		}
		l.width = l.height = 8, l.count = 64, l.step = 0x80;
	}
	if (!arcTilesLoad(&hw.letters, arcMemory("chars"), &l)) {
		return false;
	}
	bool const isHalf = hw.kind == SUPERBUG;
	l = (struct ArcLayout) { .width = 16, .height = 16, .planes = 1, .count = 64, .step = isHalf ? 0x200 : 0x100 };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = isHalf ? i / 4 * 8 + 7 - i % 4 : i, l.y[i] = i * (isHalf ? 32 : 16);
	}
	return arcTilesLoad(&hw.road, arcMemory("tiles"), &l);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const char* const machine = arcGame.set->machine;
	hw.kind = !strcmp(machine, "superbug") ? SUPERBUG : !strcmp(machine, "montecar") ? MONTECAR : FIRETRK;
	static const char* const others[3] = { "trailer", "cars", "drone" };
	static const uint32_t carSizes[3] = { 0x400, 0x400, 0x800 }, otherSizes[3] = { 0x1000, 0x400, 0x800 };
	const struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory* const cars = arcMemory("cars");
	const struct ArcMemory* const other = arcMemory(others[hw.kind]);
	const struct ArcMemory* const roads = arcMemory("tiles");
	const struct ArcMemory* const colors = arcMemory("proms");
	if (!rom || rom->size < (hw.kind == SUPERBUG ? 0x2000u : 0x4000u) || !cars || cars->size < carSizes[hw.kind] || !other || other->size < otherSizes[hw.kind]
			|| !roads || roads->size < (hw.kind == SUPERBUG ? 0x1000u : 0x800u) || (hw.kind == MONTECAR && (!colors || colors->size < 0x200)) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom->data + (hw.kind == SUPERBUG ? 0 : 0x2000), 0x2000);
	hw.cars = cars->data, hw.others = other->data, hw.roads = roads->data;
	static const uint32_t grays[4] = { 0x000000, 0x5B5B5B, 0xA4A4A4, 0xFFFFFF };
	static const uint8_t places[44] = { 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x03, 0x03, 0x03, 0x02, 0x03, 0x01, 0x03, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x01, 0x02,
		0x02, 0x00, 0x10, 0x20, 0x30, 0x00, 0x04, 0x08, 0x0C, 0x00, 0x44, 0x48, 0x4C, 0x00, 0x84, 0x88, 0x8C, 0x00, 0xC4, 0xC8, 0xCC };
	for (unsigned i = 0; i < 46; i++) {
		if (hw.kind != MONTECAR) {
			hw.colors[i] = grays[i & 3];
		} else if (i >= 44) {
			hw.colors[i] = i == 44 ? 0x000000 : 0xFFFFFF;
		} else {
			uint8_t const color = colors->data[0x100 + places[i]];
			hw.colors[i] = (color & 4 ? 0xFF0000u : 0) | (color & 2 ? 0x00FF00u : 0) | (color & 1 ? 0x0000FFu : 0);
		}
	}
	static const char* const tags[PORTS] = { "BIT_0", "BIT_6", "BIT_7", "DIP_0", "DIP_1", "STEER_1", "STEER_2", "GEAR", "HORN" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6802, bus.bare = true, bus.read = read, bus.write = write;
	for (unsigned page = 0; page < 0x100; page++) {
		if (hw.kind == SUPERBUG ? (page & 0x1F) >= 0x08 : page & 0x20) {
			bus.pages[page] = hw.rom + (page & 0x1F) * 0x100;
		}
	}
	arcWork = hw.kind == SUPERBUG ? (struct ArcWork) { board.ram, 0x100, 0 } : (struct ArcWork) { board.letters, 0x100, 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.road, 0x100, hw.kind == SUPERBUG ? 0x0500 : 0x0800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!arcDiscreteLoad(hw.kind == FIRETRK ? firetrkCircuit() : hw.kind == SUPERBUG ? superbugCircuit() : montecarCircuit(), DOTS, NULL, problem, size)) {
		unload();
		return false;
	}
	hw.sound = arcDiscreteOutput(0, arcOutput.soundRate, 1.0);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arc6801Power(&board.cpu, &bus);
	arcDiscretePower();
	reset();
	board.late = arcMameLike;
}

static void switchesSeen(void) {             // what something happens on when it is pressed
	uint8_t const service = hw.kind == FIRETRK ? port(BIT_0) >> 7 : hw.kind == MONTECAR ? port(BIT_7) >> 2 & 1 : 0;
	if (service != board.switched) {
		board.switched = service, board.isTested = service;
		board.dog = DOG;
		clockSet();
	}
	if (hw.kind == FIRETRK) {
		uint8_t const horn = port(HORN) & 1;
		if (horn != board.horn) {
			board.horn = horn;
			arcDiscreteWrite(0, FIRETRUCK_HORN_EN, horn);
		}
		return;
	}
	uint8_t const gears = port(GEAR) & 15;
	for (unsigned n = 0; n < 4; n++) {
		board.gear = gears & ~board.gears & 1u << n ? (uint8_t) n : board.gear;
	}
	board.gears = gears;
}

static void runTo(int64_t ticks) {
	arc6801Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) ticks));
}

static void frame(void) {
	if (!board.late) {
		if (board.dog && !board.isTested && !--board.dog) {
			reset();
		}
		switchesSeen();
		if (!board.isTested) {
			arc6801Nmi(&board.cpu);
		}
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	for (unsigned line = 32; line < LINES + HEIGHT; line += 32) {
		// The lines 256, then 32 to 224 of the next picture: the first is 16 after the blank began.
		unsigned const at = line == 32 ? 256 - HEIGHT : LINES - HEIGHT + line - 32;
		if (at >= LINES) {
			break;
		}
		runTo((int64_t) at * LINE);
		arc6801Line(&board.cpu, true);
		runTo((int64_t) at * LINE + PULSE);
		arc6801Line(&board.cpu, false);
	}
	arc6801Run(&board.cpu, &bus, blankCycles(&board.clock, FRAME, DOTS));
	if (!arcPictureSkipped) {
		show();
	}
	touch(0);
	if (hw.kind != SUPERBUG) {
		touch(1);
	}
	board.blink = 0;

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcDiscreteFrame(FRAME);
	arcStreamMix(hw.sound, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	arc6801Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard firetrkBoard = { "Atari's driving boards of 1977 to 1979", load, unload, power, frame, mode };
