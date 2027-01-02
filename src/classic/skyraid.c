/* Copyright (c) Stefan Jokisch
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/skyraid.cpp (BSD-3-Clause). */

// The board of skyraid: a 6502, and a ground out of a ROM with planes and missiles over it, that is drawn 128 dots wide and then stretched, each pair of
// lines between two edges out of another ROM, so that it seems to go into the distance.

#include "skyraidcircuits.h"
#include "../cpu6502.h"

#include <stdio.h>
#include <string.h>

// Time is in the processor's cycles: MAME's picture has 60 frames a second, and nothing here sees where its lines are. A frame begins with the blank.
enum { WIDTH = 512, HEIGHT = 240, INNER = 128, HERTZ = 1008000, FRAME = HERTZ / 60, DOG = 4, SAMPLES = 800 };
enum { LANGUAGE, DSW, COIN, SYSTEM, STICK_Y, STICK_X, PORTS };

static struct {
	struct Arc6502 cpu;
	struct ArcClock clock;
	uint8_t ram[0x100], letters[0x80];
	uint8_t places[16], objects[16];         // four missiles, then four planes: two bytes each
	uint8_t scroll, range, dog, late;
	uint8_t spare[4];
} board;

static struct {
	uint8_t rom[0x1000];
	const uint8_t *chars, *sprites, *missiles, *terrain, *edges;
	const uint32_t* in[PORTS];
	struct ArcStream* sound;
} hw;
static struct Arc6502Bus bus;

static uint8_t port(unsigned n) {
	return (uint8_t) *hw.in[n];
}

static bool isLetters(uint16_t at) {
	return at >= 0x0800 && at < 0x1000 && !(at & 0x0300);
}

static uint8_t read(uint16_t at) {
	if (isLetters(at)) {
		return board.letters[at & 0x7F];
	}
	switch (at) {
	case 0x1000: return (uint8_t) (port(LANGUAGE) | (port(STICK_X) > board.range ? 0x40 : 0) | (port(STICK_Y) > board.range ? 0x80 : 0));
	case 0x1001: return port(DSW);
	case 0x1400: return port(COIN);
	case 0x1401: return port(SYSTEM);
	default: return 0;
	}
}

static void write(uint16_t at, uint8_t data) {
	if (isLetters(at)) {
		board.letters[at & 0x7F] = data;
	} else if (at >= 0x0400 && at < 0x0410) {
		board.places[at & 15] = data;
	} else if (at >= 0x1C00 && at < 0x1C10) {
		board.objects[at & 15] = data;
	} else if (at == 0x4000) {
		board.scroll = data;
	} else if (at == 0x4400) {
		static const struct { int node; uint8_t bit; } lines[5] = { { SKYRAID_PLANE_SWEEP_EN, 0x01 }, { SKYRAID_MISSILE_EN, 0x02 }, { SKYRAID_EXPLOSION_EN, 0x04 },
			{ SKYRAID_PLANE_ON_EN, 0x10 }, { SKYRAID_ATTRACT_EN, 0x20 } };
		int64_t const now = arcTicks(&board.clock, board.cpu.clock - 1);
		for (unsigned i = 0; i < 5; i++) {
			arcDiscreteWrite((uint64_t) now, lines[i].node, data & lines[i].bit);
		}
	} else if (at == 0x4800) {
		board.range = data & 0x3F;
	} else if (at == 0x5000) {
		board.dog = DOG;
	}
}

// --- The picture ---

static const uint8_t grays[20] = { 0x00, 0x18, 0x30, 0x48, 0x60, 0x78, 0x90, 0xA8,  // the ground
	0x10, 0xE0, 0xA0, 0x48, 0x10, 0x48, 0xA0, 0xE0,                                  // planes
	0x00, 0xFF, 0x00, 0xE0 };                                                        // missiles; letters

// The monitor is mounted upside down: what is the last line here is the first one that is seen. (MAME's picture is compared as it is before that.)
static unsigned row(unsigned y) {
	return arcMameLike ? y : HEIGHT - 1 - y;
}

static void show(void) {
	static uint8_t inner[HEIGHT][INNER];
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned at = 16 * (board.scroll + (y + 1) / 2) & 0x7FF;
		for (unsigned x = 0; x < INNER; ) {
			uint8_t const run = hw.terrain[at++ & 0x7FF];
			unsigned const count = 32 - (run & 31), shown = count < INNER - x ? count : INNER - x;
			memset(inner[y] + x, run >> 5, shown);
			x += shown;
		}
	}
	for (unsigned n = 0; n < 4; n++) {           // planes: 32 dots square, of two bits
		unsigned const code = ~board.objects[8 + 2 * n] & 15;
		int const left = board.places[9 + 2 * n] / 2, top = board.places[8 + 2 * n] - 31;
		if (!(board.objects[9 + 2 * n] & 1)) {
			continue;
		}
		unsigned const color = code & 8 ? 8 : 12;
		for (int y = 0; y < 32; y++) {
			const uint8_t* const line = hw.sprites + (code & 7) * 0x100 + y * 8;
			for (int x = 0; x < 32 && top + y >= 0 && top + y < HEIGHT && left + x < INNER; x++) {
				unsigned const dot = line[x >> 2] >> 2 * (~x & 3) & 3;
				if (dot != 2) {
					inner[top + y][left + x] = (uint8_t) (color + dot);
				}
			}
		}
	}
	for (unsigned n = 0; n < 4; n++) {           // missiles: 16 dots square
		unsigned const code = ~board.objects[2 * n] & 7;
		int const left = (board.places[1 + 2 * n] - 31) / 2, top = board.places[2 * n] - 15;
		for (int y = 0; y < 16; y++) {
			const uint8_t* const line = hw.missiles + code * 32 + y * 2;
			for (int x = 0; x < 16 && top + y >= 0 && top + y < HEIGHT; x++) {
				if (left + x >= 0 && left + x < INNER && line[x >> 3] >> (~x & 7) & 1) {
					inner[top + y][left + x] = 17;
				}
			}
		}
	}
	uint32_t colors[20];
	for (unsigned i = 0; i < 20; i++) {
		colors[i] = grays[i] * 0x010101u;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const line = arcPicture + row(y) * WIDTH;
		unsigned const from = hw.edges[y & ~1u], to = 0x100u + hw.edges[y | 1];
		memset(line, 0, WIDTH * sizeof(*line));
		for (unsigned x = from; x < to; x++) {
			line[x] = colors[inner[y][INNER * (x - from) / (to - from)]];
		}
	}
	for (unsigned i = 0; i < 0x80; i++) {        // letters: twice as wide, and upside down in their ROM
		unsigned const top = 136 + 16 * ((i >> 5) ^ 1);
		for (unsigned y = 0; y < 8; y++) {
			uint32_t* const line = arcPicture + row(top + y) * WIDTH + (i & 31) * 16;
			uint8_t const dots = hw.chars[(board.letters[i] & 0x3F) * 8 + 7 - y];
			for (unsigned x = 0; x < 16; x++) {
				line[x] = dots >> (7 - x / 2) & 1 ? colors[19] : line[x];
			}
		}
	}
}

// --- The board ---

static void taken(void) {
	board.cpu.cpu.irq = 0;
}

static void reset(void) {
	arc6502Reset(&board.cpu, &bus);
	arcDiscreteReset();
	board.cpu.cpu.irq = 0;
	board.dog = DOG;
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100;
	board.clock.base = HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arc6502Loaded(&board.cpu);
	board.late &= 1;
	board.cpu.event = INT64_MAX;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static const uint8_t* memory(const char* name, uint32_t size) {
	const struct ArcMemory* const m = arcMemory(name);
	return m && m->size >= size ? m->data : NULL;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const uint8_t* const rom = memory("maincpu", 0x8000);
	hw.chars = memory("chars", 0x200), hw.sprites = memory("sprites", 0x800), hw.missiles = memory("missiles", 0x100);
	hw.terrain = memory("terrain", 0x800), hw.edges = memory("trapezoid", 0x100);
	if (!rom || !hw.chars || !hw.sprites || !hw.missiles || !hw.terrain || !hw.edges) {
		unload();
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	}
	memcpy(hw.rom, rom + 0x7000, 0x1000);
	static const char* const tags[PORTS] = { "LANGUAGE", "DSW", "COIN", "SYSTEM", "STICKY", "STICKX" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.in[i] = arcPort(tags[i]);
	}

	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	memset(&bus, 0, sizeof(bus));
	bus.kind = ARC_6502;
	for (unsigned at = 0; at < 0x0400; at += 0x0100) {
		arc6502Map(&bus, at, at + 0x00FF, board.ram, board.ram);
	}
	arc6502Map(&bus, 0x7000, 0x7FFF, hw.rom, NULL);
	arc6502Map(&bus, 0xF000, 0xFFFF, hw.rom, NULL);
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = taken;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.letters, sizeof(board.letters), 0x0800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!arcDiscreteLoad(skyraidCircuit(), HERTZ, NULL, problem, size)) {
		unload();
		return false;
	}
	hw.sound = arcDiscreteOutput(0, arcOutput.soundRate, 1.0);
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

static void frame(void) {
	if (!board.late) {
		if (board.dog && !--board.dog) {
			reset();
		}
		board.cpu.cpu.irq = 1;
		arc6502Seen(&board.cpu);
	}
	int64_t const cycles = arcCycles(&board.clock, FRAME);
	arc6502Run(&board.cpu, &bus, cycles);
	if (!arcPictureSkipped) {
		show();
	}

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcDiscreteFrame(FRAME);
	arcStreamMix(hw.sound, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	arc6502Frame(&board.cpu, cycles);
	arcClockFrame(&board.clock, FRAME);
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard skyraidBoard = { "Atari's board with a ground that goes into the distance", load, unload, power, frame, mode };
