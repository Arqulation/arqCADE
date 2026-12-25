/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/mappy.cpp and mappy_v.cpp (BSD-3-Clause). */

// Namco's boards of 1982 to 1985 with two 6809s, one of them for the sound of eight voices, and two controllers for coins, sticks and switches. superpac's
// has a still map, mappy's one that moves up and down below still columns, and phozon's a third 6809 and shapes of small tiles.

#include "mappy.h"
#include "namcoio.h"
#include "turns.h"
#include "../cpu6809.h"
#include "../tiles.h"
#include "../wsg8.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, SUB, THIRD, CPUS };
enum Kind { SUPERPAC, PHOZON, MAPPY };
enum {
	DOTS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224,
	UNITS = 5, FRAME_UNITS = FRAME * UNITS, BLANK_UNITS = (LINES - HEIGHT) * LINE * UNITS, CYCLE = 4 * UNITS, CYCLES = FRAME / 4,  // units (turns.h) to a dot
	SAMPLE = DOTS / WSG8_RATE, SAMPLES = FRAME / SAMPLE,             // dots to a sample
	SLICE = DOTS / 6000 * UNITS, MIXED = DOTS / 50 * UNITS,          // MAME: the longest turn, and when it mixes its sound
	WORKS = 1536,                                                    // units from the blank to the controllers' work: 50 us
	BLANKS = 8, PATIENCE = 182,                                      // the dog's: blanks, or three seconds
	RAM = 0x2800, OWN = 0x800, COLORS = 32, SETS = 64,
};
enum { LATE_CLEAR, LATE_HOLD };                                     // what happens later: an interrupt's line, and a reset
enum { SWITCH_SUB, SWITCH_MAIN, SWITCH_THIRD, SWITCH_SOUND, SWITCH_CONTROLLERS, SWITCH_GO, SWITCH_THIRD_GO };

static struct {
	struct Arc6809 cpu[CPUS];
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Wsg8 wsg;
	struct NamcoIo io[2];
	int64_t mixes, works;          // when MAME's sound comes next, and when the controllers do their work
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	uint8_t ram[RAM], own[OWN];
	uint8_t switches, due, flipped, scroll, upper, quiet, kicked, late;  // due: which controllers work; upper: which half of the switches is read
} board;
static const struct Machine {
	const char* name;
	uint8_t kind, io[2];
	bool patient;                  // the dog waits for three seconds
} machines[] = {
	{ "superpac", SUPERPAC, { NAMCOIO_56XX, NAMCOIO_56XX }, false }, { "pacnpal", SUPERPAC, { NAMCOIO_56XX, NAMCOIO_59XX }, false },
	{ "grobda", SUPERPAC, { NAMCOIO_58XX, NAMCOIO_56XX }, false }, { "phozon", PHOZON, { NAMCOIO_58XX, NAMCOIO_56XX }, false },
	{ "mappy", MAPPY, { NAMCOIO_58XX, NAMCOIO_58XX }, false }, { "digdug2", MAPPY, { NAMCOIO_58XX, NAMCOIO_56XX }, true },
	{ "todruaga", MAPPY, { NAMCOIO_58XX, NAMCOIO_56XX }, true }, { "motos", MAPPY, { NAMCOIO_56XX, NAMCOIO_56XX }, false },
};
static struct {
	const struct Machine* m;
	bool deaf;                     // digdug2: nothing kicks the dog
	const uint32_t* in[7];         // COINS, P1, P2, BUTTONS, DSW2, DSW1, DSW0
	struct ArcTiles tiles, sprites;
	uint16_t chars[SETS][4], over[SETS][4];  // the characters' colors, and those of the ones before the sprites
	uint16_t shapes[SETS][16];
	unsigned shapeSets;
	uint32_t colors[COLORS];
	int64_t hair;
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus bus[CPUS];
static struct ArcStream voices;
static unsigned running;           // which 6809

// --- Time ---

static int64_t units(void) {       // when the instruction began
	return board.cpu[running].clock * CYCLE * 100 / arcCpuPercent;
}

static void late(unsigned what, uint8_t data) {  // the others have to come as far first
	laterAdd(&board.later, units(), what, data);
	arc6809Stop();
}

static void soundNow(void) {
	int64_t const at = units() / UNITS / SAMPLE;
	wsg8To(&board.wsg, &hw.waves, at > SAMPLES ? SAMPLES : at, &voices);
}

// --- The controllers ---

static uint8_t controllerIn(unsigned port) {
	return (uint8_t) *hw.in[port];
}

static uint8_t switchesIn(unsigned port) {
	switch (port) {
	case 0: return (uint8_t) (*hw.in[4] >> (board.upper ? 4 : 0));
	case 1: return (uint8_t) *hw.in[5];
	case 2: return (uint8_t) (*hw.in[5] >> 4);
	default: return (uint8_t) *hw.in[6];
	}
}

static void switchesOut(unsigned port, uint8_t data) {
	board.upper = port ? board.upper : data & 1;
}

static void work(void) {
	struct NamcoIoWiring const wires[2] = {
		{ (enum NamcoIoKind) hw.m->io[0], controllerIn, NULL }, { (enum NamcoIoKind) hw.m->io[1], switchesIn, switchesOut },
	};
	for (unsigned i = 0; i < 2; i++) {
		if (board.due >> i & 1) {
			namcoIoRun(&board.io[i], &wires[i]);
		}
	}
	board.due = 0;
	board.works = INT64_MAX;
}

// --- The latch ---

static void hold(unsigned cpu, bool held) {
	if (board.cpu[cpu].held && !held) {
		arc6809Reset(&board.cpu[cpu], &bus[cpu]);
	}
	board.cpu[cpu].held = held;
}

static void switchWrite(unsigned at) {   // the number is in the address
	unsigned const which = at >> 1 & 7;
	bool const on = at & 1;
	if ((board.switches >> which & 1) == on) {
		return;
	}
	board.switches ^= (uint8_t) (1 << which);
	switch (which) {
	case SWITCH_SUB: case SWITCH_MAIN:
		if (!on) {
			late(LATE_CLEAR, which == SWITCH_SUB ? SUB : MAIN);
		}
		break;
	case SWITCH_THIRD:
		if (hw.m->kind == MAPPY) {
			board.flipped = on;
		} else if (hw.m->kind == PHOZON && !on) {
			late(LATE_CLEAR, THIRD);
		}
		break;
	case SWITCH_SOUND:
		soundNow();
		wsg8On(&board.wsg, on);
		break;
	case SWITCH_CONTROLLERS:
		if (!on) {
			namcoIoReset(&board.io[0]);
			namcoIoReset(&board.io[1]);
		}
		break;
	case SWITCH_GO: late(LATE_HOLD, (uint8_t) (SUB << 1 | !on)); break;
	case SWITCH_THIRD_GO:
		if (hw.m->kind == PHOZON) {
			late(LATE_HOLD, (uint8_t) (THIRD << 1 | !on));
		}
		break;
	default: break;
	}
}

// --- The bus ---

static uint8_t readOther(uint16_t at) {
	uint16_t const shared = running == SUB ? 0x0000 : 0x4000;
	if ((at & 0xFC00) == shared) {
		soundNow();
		return wsg8Read(&board.wsg, &hw.waves, at);
	}
	if (running == MAIN && (at & 0xFFE0) == 0x4800) {
		return namcoIoRead(&board.io[at >> 4 & 1], at & 15);
	}
	if (running == MAIN && at == 0x2000 && hw.m->kind == SUPERPAC) {
		board.flipped = 1;
		return 0xFF;
	}
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	uint16_t const shared = running == SUB ? 0x0000 : 0x4000;
	if ((at & 0xFC00) == shared) {
		if (wsg8Heard(&hw.waves, at & 0x3FF)) {
			soundNow();
		}
		wsg8Write(&board.wsg, &hw.waves, at, data);
	} else if (running == SUB) {
		if ((at & 0xFFF0) == 0x2000 && hw.m->kind != PHOZON) {
			switchWrite(at & 15);
		}
	} else if (running == THIRD) {
		return;
	} else if ((at & 0xFFE0) == 0x4800) {
		namcoIoWrite(&board.io[at >> 4 & 1], at & 15, data);
	} else if ((at & 0xFFF0) == 0x5000) {
		switchWrite(at & 15);
	} else if (at == (hw.m->kind == PHOZON ? 0x7000 : 0x8000) && !hw.deaf) {
		board.quiet = 0, board.kicked = 1;
	} else if (at == 0x2000 && hw.m->kind == SUPERPAC) {
		board.flipped = data & 1;
	} else if ((at & 0xF800) == 0x3800 && hw.m->kind == MAPPY) {
		board.scroll = (uint8_t) (at >> 3);
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT], shapes[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 }, shapeCanvas = { shapes, WIDTH, HEIGHT, 0, 0, 0, 0 };

static void mapShow(bool over) {         // over: only the characters before the sprites, without their clear dots
	bool const tall = hw.m->kind == MAPPY;
	int const rows = tall ? 60 : 28;
	for (int column = 0; column < 36; column++) {
		int const inner = column - 2;
		bool const edge = inner & 0x20;
		int const scroll = tall && !edge ? board.scroll : 0;
		for (int row = 0; row < rows; row++) {
			int y = row * 8 - scroll;
			y += y <= -8 ? rows * 8 : 0;
			if (y >= HEIGHT) {
				continue;
			}
			unsigned at;
			if (tall) {
				at = (unsigned) (!edge ? inner + (row << 5) : row & 0x20 ? 0x7FF : ((row + 2) & 15) + (row & 0x10) + ((inner & 3) << 5) + 0x780);
			} else {
				at = (unsigned) (edge ? row + 2 + ((inner & 31) << 5) : inner + ((row + 2) << 5));
			}
			uint8_t const how = board.ram[at + (tall ? 0x800 : 0x400)];
			if (over && !(how & 0x40)) {
				continue;
			}
			unsigned const tile = board.ram[at] | (hw.m->kind == PHOZON ? (how & 0x80u) << 1 : 0);
			int const x = column * 8;
			arcDraw(&canvas, &hw.tiles, tile, over ? hw.over[how & 63] : hw.chars[how & 63], board.flipped, board.flipped, board.flipped ? WIDTH - 8 - x : x,
				board.flipped ? HEIGHT - 8 - y : y);
		}
	}
}

static void spritesShow(struct ArcCanvas* c) {
	const uint8_t* const a = &board.ram[hw.m->kind == MAPPY ? 0x1780 : 0x0F80];  // number and color, place, and the rest of both
	const uint8_t *const b = a + 0x800, *const d = b + 0x800;
	for (unsigned i = 0; i < 0x80; i += 2) {
		if (d[i + 1] & 2) {
			continue;
		}
		bool const small = hw.m->kind == PHOZON;
		static const uint8_t sizes[4] = { 1, 0, 3, 0 };
		int const size = small ? 8 : 16, wide = small ? sizes[d[i] >> 2 & 3] : d[i] >> 2 & 1, high = small ? sizes[d[i] >> 4 & 3] : d[i] >> 3 & 1;
		bool const flipX = (d[i] & 1) ^ board.flipped, flipY = (d[i] >> 1 & 1) ^ board.flipped;
		unsigned const tile = small ? (unsigned) a[i] << 2 | d[i] >> 6 : a[i] & ~(unsigned) (wide | high << 1);
		int const left = b[i + 1] + 0x100 * (d[i + 1] & 1) - (small ? 69 : 40);
		int const top = ((256 - b[i] + (small ? 0 : 1) - size * high) & 0xFF) - 32;
		for (int y = 0; y <= high; y++) {
			for (int x = 0; x <= wide; x++) {
				unsigned const u = (unsigned) (flipX ? wide - x : x), v = (unsigned) (flipY ? high - y : y);
				unsigned const part = (u & 1) | (v & 1) << 1 | (u & 2) << 1 | (v & 2) << 2;
				arcDraw(c, &hw.sprites, tile + part, hw.shapes[a[i + 1] % hw.shapeSets], flipX, flipY, left + size * x, top + size * y);
			}
		}
	}
}

static void show(void) {
	if (hw.m->kind == PHOZON) {
		board.flipped = board.ram[0x1F7F] & 1;
	}
	arcCanvasStart(&canvas, 0);
	mapShow(false);
	if (hw.m->kind != SUPERPAC) {
		spritesShow(&canvas);
		mapShow(true);
	} else {                               // its two darkest colors are before the characters as well
		arcCanvasStart(&shapeCanvas, ARC_CLEAR);
		spritesShow(&shapeCanvas);
		for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
			dots[i] = shapes[i] == ARC_CLEAR ? dots[i] : shapes[i];
		}
		mapShow(true);
		for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
			dots[i] = shapes[i] < 2 ? shapes[i] : dots[i];
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Turns ---

static bool ended;                 // the blank, at which MAME ends a turn as well

static int64_t least(int64_t a, int64_t b) {
	return a < b ? a : b;
}

static int64_t next(void) {
	return least(least(laterNext(&board.later), ended ? INT64_MAX : BLANK_UNITS - hw.hair), least(board.works, board.mixes));
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATE_CLEAR) {
				board.cpu[one.data % CPUS].irq = 0;
			} else {
				hold((one.data >> 1) % CPUS, one.data & 1);
			}
		} else if (board.works <= at) {
			work();
		} else if (!ended && BLANK_UNITS - hw.hair <= at) {
			ended = true;
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

static void run(unsigned n, int64_t until) {
	running = n;
	arc6809Run(&board.cpu[n], &bus[n], (until * arcCpuPercent + 99) / 100);
	board.at[n] = arcCpuPercent == 100 ? board.cpu[n].clock : (board.cpu[n].clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void run0(int64_t until) { run(MAIN, until); }
static void run1(int64_t until) { run(SUB, until); }
static void run2(int64_t until) { run(THIRD, until); }

// --- The board ---

static void loadedState(void) {
	for (unsigned i = 0; i < CPUS; i++) {
		arc6809Loaded(&board.cpu[i]);
		board.at[i] = board.cpu[i].clock;
	}
	laterLoaded(&board.later);
	wsg8Loaded(&board.wsg);
	namcoIoLoaded(&board.io[0]);
	namcoIoLoaded(&board.io[1]);
	arcStreamLoaded(&voices);
	board.due &= 3, board.flipped &= 1, board.upper &= 1, board.kicked &= 1, board.late &= 1;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.works = board.works < 0 ? 0 : board.works;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites) {
		return false;
	}
	bool const small = hw.m->kind == PHOZON, deep = hw.m->kind == MAPPY;
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 2, .count = tiles->size / 16, .step = 128, .plane = { 0, 4 } };
	struct ArcLayout s = { .width = small ? 8 : 16, .height = small ? 8 : 16, .planes = deep ? 4 : 2, .plane = { 0, 4, 8, 12 } };
	s.step = small ? 128 : deep ? 1024 : 512, s.count = sprites->size * 8 / s.step;
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			t.x[i] = i < 4 ? 64 + i : i - 4, t.y[i] = 8 * i;
		}
		s.x[i] = (i & 3) + (i >> 2) * (deep ? 128 : 64);
		s.y[i] = deep ? 16 * (i & 7) + (i >> 3) * 512 : 8 * (i & 7) + (i >> 3) * 256;
	}
	return arcTilesLoad(&hw.tiles, tiles, &t) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static void colorsLoad(const uint8_t* proms, unsigned shapeBits) {
	uint8_t levels[2][256];
	bool const three = hw.m->kind == PHOZON;                             // a PROM for each of red, green and blue
	struct ArcWire const wires[2] = { { 3, { 1000, 470, 220 }, 0, 0 }, { 2, { 470, 220 }, 0, 0 } }, wide = { 4, { 2200, 1000, 470, 220 }, 0, 0 };
	arcWires(three ? &wide : wires, three ? 1 : 2, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const p = proms[i];
		hw.colors[i] = three ? (uint32_t) levels[0][p & 15] << 16 | (uint32_t) levels[0][proms[i | 0x100] & 15] << 8 | levels[0][proms[i | 0x200] & 15]
			: (uint32_t) levels[0][p & 7] << 16 | (uint32_t) levels[0][p >> 3 & 7] << 8 | levels[1][p >> 6];
	}
	const uint8_t* const table = proms + (three ? 0x300 : COLORS);
	uint8_t const charBank = three ? 0 : 16, turned = hw.m->kind == SUPERPAC ? 15 : 0, clear = three ? 15 : 31;
	for (unsigned i = 0; i < 4 * SETS; i++) {
		uint16_t const color = (uint16_t) (((table[i] & 15) ^ turned) | charBank);
		hw.chars[i >> 2][i & 3] = color;
		hw.over[i >> 2][i & 3] = color == clear ? ARC_CLEAR : color;
	}
	uint8_t const shapeBank = three ? 16 : 0;
	for (unsigned i = 0; i < hw.shapeSets << shapeBits; i++) {
		uint16_t const color = (table[4 * SETS + i] & 15) | shapeBank;
		hw.shapes[i >> shapeBits][i & ((1u << shapeBits) - 1)] = (color & 15) == 15 ? ARC_CLEAR : color;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const programs[CPUS] = { "maincpu", "sub", "sub2" };
	static const char* const ports[7] = { "COINS", "P1", "P2", "BUTTONS", "DSW2", "DSW1", "DSW0" };
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(*machines); i++) {
		hw.m = strcmp(machines[i].name, set->machine) ? hw.m : &machines[i];
	}
	const struct ArcMemory *const proms = arcMemory("proms"), *const waves = arcMemory("namco");
	unsigned const cpus = hw.m && hw.m->kind == PHOZON ? CPUS : CPUS - 1;
	bool fine = hw.m && proms && waves && waves->size >= 0x100;
	const uint8_t* rom[CPUS] = { NULL };
	for (unsigned i = 0; i < cpus && fine; i++) {
		const struct ArcMemory* const m = arcMemory(programs[i]);
		fine = m && m->size >= 0x10000;
		rom[i] = fine ? m->data : NULL;
	}
	unsigned const shapeBits = hw.m && hw.m->kind == MAPPY ? 4 : 2;
	hw.shapeSets = shapeBits == 4 && strcmp(set->machine, "todruaga") ? 16 : 64;
	fine = fine && proms->size >= (hw.m->kind == PHOZON ? 0x300u : COLORS) + 4 * SETS + (hw.shapeSets << shapeBits);
	if (!fine || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	colorsLoad(proms->data, shapeBits);
	hw.deaf = !strcmp(set->init, "digdug2");
	hw.waves = (struct Wsg8Wiring) { .waves = waves->data };
	for (unsigned i = 0; i < 7; i++) {
		hw.in[i] = arcPort(ports[i]);
	}
	for (unsigned i = 0; i < CPUS; i++) {
		bus[i].readOther = readOther, bus[i].writeOther = writeOther;
	}
	arc6809Map(&bus[MAIN], 0x0000, hw.m->kind == MAPPY ? 0x27FF : 0x1FFF, board.ram, board.ram);
	arc6809Map(&bus[MAIN], hw.m->kind == SUPERPAC ? 0xA000 : 0x8000, 0xFFFF, rom[MAIN] + (hw.m->kind == SUPERPAC ? 0xA000 : 0x8000), NULL);
	arc6809Map(&bus[SUB], 0xE000, 0xFFFF, rom[SUB] + 0xE000, NULL);
	if (hw.m->kind == PHOZON) {
		arc6809Map(&bus[THIRD], 0x0000, 0x1FFF, board.ram, board.ram);
		arc6809Map(&bus[THIRD], 0xA000, 0xA7FF, board.own, board.own);
		arc6809Map(&bus[THIRD], 0xE000, 0xFFFF, rom[THIRD] + 0xE000, NULL);
	}
	static void (*const runs[CPUS])(int64_t) = { run0, run1, run2 };
	for (unsigned i = 0; i < cpus; i++) {
		hw.turns.cpus[hw.turns.count++] = (struct TurnsCpu) { runs[i], &board.at[i], CYCLE, &board.cpu[i].held, 0 };
	}
	hw.turns.longest = SLICE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.ram, RAM, 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.wsg.ram, WSG8_RAM, 0x4000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	return true;
}

static void reset(void) {                  // its memories stay as they are
	board.switches = 0;
	memset(&board.later, 0, sizeof(board.later));
	board.flipped = hw.m->kind == MAPPY ? 0 : board.flipped;
	for (unsigned i = 0; i < CPUS; i++) {
		if (bus[i].read[0xFF]) {
			arc6809Reset(&board.cpu[i], &bus[i]);
		}
		board.cpu[i].irq = 0, board.cpu[i].held = i != MAIN;
	}
	wsg8On(&board.wsg, false);
	for (unsigned i = 0; i < 2; i++) {
		memset(board.io[i].ram, 0, sizeof(board.io[i].ram));
		namcoIoReset(&board.io[i]);
	}
	board.due = board.quiet = board.kicked = 0;
	board.works = INT64_MAX;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	hw.hair = arcMameLike;
	for (unsigned i = 0; i < CPUS; i++) {
		if (bus[i].read[0xFF]) {
			arc6809Power(&board.cpu[i], &bus[i]);
		}
	}
	namcoIoPower(&board.io[0]);
	namcoIoPower(&board.io[1]);
	wsg8Power(&board.wsg);
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 1.0);
	board.mixes = MIXED;
	reset();
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if ((!hw.m->patient || board.kicked) && ++board.quiet >= (hw.m->patient ? PATIENCE : BLANKS)) {
		reset();
		return;
	}
	board.cpu[MAIN].irq |= board.switches >> SWITCH_MAIN & 1;
	board.cpu[SUB].irq |= board.switches >> SWITCH_SUB & 1;
	board.cpu[THIRD].irq |= hw.m->kind == PHOZON && board.switches >> SWITCH_THIRD & 1;
	if (board.switches >> SWITCH_CONTROLLERS & 1) {
		board.due = 3, board.works = WORKS - hw.hair;
	}
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0, ended = false;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	wsg8To(&board.wsg, &hw.waves, SAMPLES, &voices);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	for (unsigned i = 0; i < hw.turns.count; i++) {
		board.cpu[i].clock -= (int64_t) CYCLES * arcCpuPercent / 100;
		board.at[i] -= CYCLES;
	}
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
	board.works -= board.works == INT64_MAX ? 0 : FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard mappyBoard = { "Namco's boards of two 6809s, of 1982 to 1985", load, unload, power, frame, mode };
