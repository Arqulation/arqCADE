/* Copyright (c) Tomasz Slanina, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/freekick.cpp (BSD-3-Clause). */

// Nihon System's boards of 1986 to 1988 for games of bats, balls and dials: a Z80, on most in a module that encrypts its program, a fixed map of
// characters, 64 objects and four SN76489As. The Z80 is called 120 times a second, whatever the picture does, and once more at every blank.

#include "freekick.h"
#include "../ppi.h"
#include "../sega/mc8123.h"
#include "../sn.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 224, TOP = 16, DOTS_LINE = 384, LINES = 263, CALLS = 120, CHIPS = 4,
	RAM = 0x1000, MAP = 0x800, OBJECTS = 64, REST = 0x700, OPCODES = 0x10000, COLORS = 0x200,
};
enum Kind { BAT, BANKED, KICK };                  // which map of addresses
enum Latch { TURNED, TURNED_Y, BLANK_CALLS = 4, DIAL = 6 };
enum Port { IN0, IN1, IN2, IN3, DSW1, DSW2, DSW3, PORTS };

static const struct Machine {
	char name[12];
	uint8_t kind;
	uint8_t chips;                                // which SN76489As are there, a bit each
	uint32_t base, hertz;                         // of the picture's crystal, and of the Z80 and its SN76489As
	uint8_t dot;                                  // what a dot takes of the crystal's ticks
	bool dips, guard;                             // there are third DIP switches; an 8748 that nobody has read out answers questions
} machines[] = {
	{ "gigasm", BAT, 15, 12000000, 3000000, 2, false, false },
	{ "gigas", BAT, 15, 12000000, 3000000, 2, false, false },
	{ "oigas", BAT, 15, 12000000, 3000000, 2, false, true },
	{ "omega", BAT, 15, 18432000, 3072000, 3, true, false },       // (its dividers are MAME's guess)
	{ "pbillrd", BANKED, 15, 12000000, 3000000, 2, false, false },
	{ "pbillrdm", BANKED, 15, 12000000, 3000000, 2, false, false },
	{ "pbillrdbl", BANKED, 5, 12000000, 3072000, 2, false, false },  // (a copy with one crystal of 18.432 MHz; MAME leaves its picture at the others')
	{ "freekick", KICK, 15, 12000000, 3000000, 2, true, false },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, noiseClock;
	struct Sn noise[CHIPS];
	struct ArcPpi ppi[2];
	uint8_t ram[RAM], map[MAP], objects[OBJECTS * 4], rest[REST];
	uint32_t next;                                // when the Z80 is called next, in the clock's ticks from the frame's start
	uint16_t question, answer;                    // of the 8748
	uint8_t step;
	uint8_t latch;                                // the LS259's outputs
	uint8_t bank, dial, kept;
	uint8_t blank;                                // the line that calls the Z80 at a blank
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	const struct Machine* is;
	const uint32_t* port[PORTS];
	uint8_t *program, *opcodes, *codes;           // codes: the opcodes' own memory, if it isn't the program's
	const uint8_t* tune;
	struct ArcTiles characters, objects;
	uint32_t colors[COLORS];
	uint32_t ticks, called;                       // of a frame, and between two calls
	double mix;
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream noises[CHIPS];

static void noisesTo(uint64_t ticks) {
	int64_t const step = arcCycles(&board.noiseClock, ticks);
	for (unsigned n = 0; n < CHIPS; n++) {
		snTo(&board.noise[n], 3, step, &noises[n]);
	}
}

// --- The bus ---

static void bankSet(void) {
	for (unsigned page = 0; page < 0x40; page++) {
		unsigned const at = 0x8000u + board.bank * 0x4000u + (page << 8);
		bus.read[0x80 + page] = hw.program + at, bus.fetch[0x80 + page] = hw.opcodes + at;
	}
}

static uint8_t dialRead(void) {
	return (uint8_t) *hw.port[board.dial ? IN3 : IN2];
}

static void latchWrite(uint16_t at, uint8_t data) {
	unsigned const n = at & 7;
	board.latch = (uint8_t) ((board.latch & ~(1u << n)) | (data & 1u) << n);
	if (n == BLANK_CALLS && !(data & 1)) {
		board.blank = 0;
	} else if (n == DIAL && hw.is->kind == KICK) {
		board.dial = data & 1;
	}
}

static uint8_t readOther(uint16_t at) {
	if (hw.is->kind != KICK) {
		switch (at) {
		case 0xE000: return (uint8_t) *hw.port[IN0];
		case 0xE800: return (uint8_t) *hw.port[IN1];
		case 0xF000: return (uint8_t) *hw.port[DSW1];
		case 0xF800: return (uint8_t) *hw.port[DSW2];
		default: return 0;
		}
	}
	switch (at) {
	case 0xEC00: case 0xEC01: case 0xEC03: return arcPpiRead(&board.ppi[0], at & 3, 0);
	case 0xEC02:                                  // the sound's data, which the Z80 reads through here
		return arcPpiRead(&board.ppi[0], 2, hw.tune[(arcPpiPins(&board.ppi[0], 0, 0) | arcPpiPins(&board.ppi[0], 1, 0) << 8) & 0x7FFF]);
	case 0xF000: case 0xF001: case 0xF002: return arcPpiRead(&board.ppi[1], at & 3, (uint8_t) *hw.port[DSW1 + (at & 3)]);
	case 0xF003: return arcPpiRead(&board.ppi[1], 3, 0);
	case 0xF800: return (uint8_t) *hw.port[IN0];
	case 0xF801: return (uint8_t) *hw.port[IN1];
	case 0xF803: return dialRead();
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if ((at & 0xFFFC) == 0xFC00) {
		if (hw.is->chips >> (at & 3) & 1) {
			noisesTo(arcTicks(&board.clock, arcZ80Now()));
			snWrite(&board.noise[at & 3], data);
		}
	} else if ((at & 0xFFF8) == (hw.is->kind == KICK ? 0xF800 : 0xE000)) {
		latchWrite(at, data);
	} else if (hw.is->kind == BANKED && at == 0xF000) {
		board.bank = data & 1;
		bankSet();
	} else if (hw.is->kind == KICK && ((at & 0xFFFC) == 0xEC00 || (at & 0xFFFC) == 0xF000)) {
		arcPpiWrite(&board.ppi[at >= 0xF000], at & 3, data);
	}
}

// What the 8748 answers was worked out from what the program asks and wants to hear.
static uint8_t guardRead(void) {
	static const uint16_t answers[][2] = {
		{ 0xC500, 0x17EF }, { 0xC520, 0x19C1 }, { 0xC540, 0x19C1 }, { 0xC560, 0x1AFC }, { 0xC580, 0x1F28 }, { 0xC5A0, 0x1F28 }, { 0xC5C0, 0x1F28 }, { 0xC680, 0x2E8A },
		{ 0xC5E0, 0x25CC }, { 0xC600, 0x25CC }, { 0xC620, 0x25CC }, { 0xC640, 0x25CC }, { 0xC660, 0x25CC }, { 0xC6C0, 0x09D7 }, { 0xC6E0, 0x09D7 }, { 0xC6A0, 0x3168 },
		{ 0xC720, 0x2207 }, { 0xC700, 0x0E34 }, { 0xC710, 0x0FDD }, { 0xC4F0, 0x05B6 }, { 0xC4E0, 0xAE1E },
	};
	switch (++board.step) {
	case 2: return (uint8_t) ~(board.question >> 8);
	case 3: return (uint8_t) ~board.question;
	case 4:
		for (unsigned i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
			board.answer = answers[i][0] == board.question ? answers[i][1] : board.answer;
		}
		return board.answer >> 8;
	case 5: board.step = 0; return (uint8_t) board.answer;
	default: return 0;
	}
}

static uint8_t in(uint16_t port) {
	if (hw.is->kind == KICK) {
		return (port & 0xFF) == 0xFF ? board.kept : 0;
	}
	if (hw.is->kind == BANKED) {
		return 0;
	}
	switch (port & 0xFF) {
	case 0: return dialRead();
	case 1: return hw.is->dips ? (uint8_t) *hw.port[DSW3] : 0;
	case 2: return hw.is->guard;
	case 3: return hw.is->guard ? guardRead() : 0;
	default: return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	if (hw.is->kind == KICK && (port & 0xFF) == 0xFF) {
		board.kept = data;
	} else if (hw.is->kind == BAT && (port & 0xFF) == 0) {
		board.dial = data & 1;
	} else if (hw.is->guard && (port & 0xFF) == 5) {
		board.step = data > 0xC0 && data < 0xE0 ? 1 : board.step;
		if (board.step == 1) {
			board.question = (uint16_t) (data << 8);
		} else if (board.step == 2) {
			board.question |= data;
		}
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	static uint16_t pens[8];
	unsigned const at = row * 32 + column, color = board.map[0x400 + at];
	for (unsigned i = 0; i < 8; i++) {
		pens[i] = (uint16_t) ((color & 31) * 8 + i);
	}
	return (struct ArcCell) { board.map[at] | (color & 0xE0u) << 3, pens, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turnX = !(board.latch >> TURNED & 1), turnY = hw.is->kind == BANKED ? !(board.latch >> TURNED_Y & 1) : turnX;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.characters, 32, 32, 0, TOP, turnX, turnY, character);
	for (unsigned n = 0; n < OBJECTS; n++) {
		const uint8_t* const o = board.objects + n * 4;
		bool const kick = hw.is->kind == KICK, plain = hw.is->kind == BANKED;
		uint8_t const look = kick ? o[2] : o[1];
		int const high = kick ? o[0] : o[2];
		unsigned const tile = (kick ? o[1] : o[0]) | (plain ? 0 : (look & 0x20u) << 3);
		int const x = turnX ? 240 - o[3] : o[3], y = (kick ? 248 : 240) - (turnY ? 256 - high : high);
		uint16_t pens[8] = { ARC_CLEAR };
		for (unsigned i = 1; i < 8; i++) {
			pens[i] = (uint16_t) (0x100 + (look & (plain ? 15 : 31)) * 8 + i);
		}
		arcDraw(&canvas, &hw.objects, tile, pens, (kick && look & 0x80) != turnX, (kick && look & 0x40) != turnY, x, y - TOP);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = hw.is->hertz, board.noiseClock.hertz = hw.is->hertz / SN_CLOCKS;
	board.clock.base = board.noiseClock.base = hw.is->base;
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	board.clock.rest %= hw.is->base, board.noiseClock.rest %= hw.is->base;
	for (unsigned n = 0; n < CHIPS; n++) {
		snLoaded(&board.noise[n]);
		arcStreamLoaded(&noises[n]);
	}
	board.next = board.next < hw.called ? board.next : 0;
	board.bank &= 1, board.dial &= 1, board.blank &= 1, board.late &= 1, board.step = board.step < 5 ? board.step : 0;
	if (hw.is->kind == BANKED) {
		bankSet();
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.objects);
	free(hw.codes);
	memset(&hw, 0, sizeof(hw));
}

// Where the opcodes are: in the same ROMs, behind the data in them (on copies), or encrypted by the module's key.
static bool opcodesFind(const struct ArcMemory* program) {
	const char* const init = arcGame.set->init;
	const struct ArcMemory* const key = arcMemory("maincpu:key");
	uint32_t const apart = !strcmp(init, "gigasb") ? 0xC000 : !strcmp(init, "pbillrdbl") ? 0x10000 : 0, length = hw.is->kind == BANKED ? 0x10000 : 0xC000;
	hw.program = program->data, hw.opcodes = program->data + apart;
	if (program->size < apart + (hw.is->kind == KICK ? 0xD000 : length)) {
		return false;
	}
	if (key) {
		hw.codes = calloc(1, OPCODES);
		if (key->size < 0x2000 || !hw.codes) {
			return false;
		}
		mc8123Decrypt(key->data, hw.program, hw.codes, length);
		hw.opcodes = hw.codes;
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW1", "DSW2", "DSW3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tune = arcMemory("sound_data"), *const proms = arcMemory("proms");
	const struct ArcMemory *const characters = arcMemory("tiles"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.is;
	}
	bool good = hw.is && program && opcodesFind(program) && characters && objects && proms && proms->size >= 3 * COLORS
		&& (hw.is->kind != KICK || (tune && tune->size >= 0x8000));
	if (good) {
		uint32_t const part = characters->size / 3 * 8, large = objects->size / 3 * 8;
		struct ArcLayout const small = { 8, 8, 3, characters->size / 24, 64, { 2 * part, part, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
		struct ArcLayout wide = { 16, 16, 3, objects->size / 96, 256, { 0, 2 * large, large }, { 0 }, { 0 } };
		for (unsigned i = 0; i < 16; i++) {
			wide.x[i] = (i & 7) + (i & 8) * 16, wide.y[i] = i * 8;
		}
		good = arcTilesLoad(&hw.characters, characters, &small) && arcTilesLoad(&hw.objects, objects, &wide);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
		for (unsigned c = 0; c < 3; c++) {
			unsigned level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += proms->data[c * COLORS + i] >> bit & 1 ? weights[bit] : 0;
			}
			hw.colors[i] = hw.colors[i] << 8 | level;
		}
	}
	hw.tune = tune ? tune->data : NULL;
	hw.ticks = (uint32_t) DOTS_LINE * LINES * hw.is->dot, hw.called = hw.is->base / CALLS;
	hw.mix = (double) hw.is->hertz / SN_CLOCKS / 3;

	bool const kick = hw.is->kind == KICK;
	uint16_t const ram = kick ? 0xD000 : 0xC000, map = kick ? 0xE000 : 0xD000;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, kick ? 0xCFFF : 0xBFFF, hw.program, NULL);
	arcZ80Map(&bus, ram, ram + RAM - 1, board.ram, board.ram);
	arcZ80Map(&bus, map, map + MAP - 1, board.map, board.map);
	arcZ80Map(&bus, map + 0x800, map + 0x8FF, board.objects, board.objects);
	if (!kick) {
		arcZ80Map(&bus, 0xD900, 0xDFFF, board.rest, board.rest);
	}
	if (hw.opcodes != hw.program) {
		for (unsigned page = 0; page < 0xC0; page++) {
			bus.fetch[page] = hw.opcodes + (page << 8);
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.is->base / hw.ticks;
	arcOutput.soundRate = hw.mix;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), ram };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), map };
	arcWatched[2] = (struct ArcWork) { board.objects, sizeof(board.objects), map + 0x800u };
	arcWatched[3] = (struct ArcWork) { board.rest, sizeof(board.rest), 0xD900 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&noises[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		snPower(&board.noise[n]);
		arcStreamSet(&noises[n], hw.mix, hw.mix, hw.is->chips >> n & 1 ? 0.5 : 0);
	}
	arcPpiReset(&board.ppi[0]);
	arcPpiReset(&board.ppi[1]);
	if (hw.is->kind == BANKED) {
		bankSet();
	}
	board.next = hw.called;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late && board.latch >> BLANK_CALLS & 1 && !board.blank) {
		board.cpu.nmi = board.blank = 1;
	}
	board.late = 0;
	for (; board.next < hw.ticks; board.next += hw.called) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, board.next));
		board.cpu.irq = 1;
	}
	board.next -= hw.ticks;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.ticks));
	show();
	noisesTo(hw.ticks);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	int64_t const steps = arcClockFrame(&board.noiseClock, hw.ticks);
	for (unsigned i = 0; i < CHIPS; i++) {
		snFrame(&board.noise[i], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard freekickBoard = { "Nihon System's NS6201", load, unload, power, frame, mode };
