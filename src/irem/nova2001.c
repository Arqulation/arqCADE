/* Copyright (c) Howie Cohen, Frank Palazzolo, Alex Pasadyn, David Haywood, Phil Stroffolino, Uki, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's upl/nova2001.cpp and nova2001_v.cpp (BSD-3-Clause). */

// UPL's boards of 1983 to 1985: one Z80 or two with common RAM, two AY-3-8910s whose ports have the switches or the scroll registers, a map that
// scrolls, another that doesn't, and 64 sprites. Sprites have the same 16 colors in all of their palettes, but for the second, which is another one in
// each: palette n has color n there. On the two boards with PROMs for their colors the maps have it that way too.

#include "nova2001.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 12000000, CPU_TICKS = 4,  // the crystal, whose ticks are the board's
	TICKS_FRAME = HERTZ / 60, QUARTERS = 4,  // (60 Hz, 256 lines and the second Z80's four interrupts in a frame are guesses of MAME's)
	WIDTH = 256, HEIGHT = 192, TOP = 32,
	TICKS_BLANK = TICKS_FRAME / 4,   // 64 lines
	WORK = 0x800, VIDEO = 0x800, SPRITES = 0x800, PALETTE = 0x200, CODE = 0x10000, CODE_2 = 0x8000,
	PROM_COLORS = 32,
};
enum { FRONT_PENS = 0, BACK_PENS = 256, BODY_PENS = 512, PENS = 768 };
enum Kind { NOVA, NINJA, PENGUIN, RAIDER };
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES1, SWITCHES2, PORTS };

static const struct Machine {
	char name[10];
	uint8_t kind;
	uint8_t steps;                   // of the AY-3-8910s to one of the sound's samples
	uint16_t stepTicks;              // ticks to each of them
	uint16_t slices;                 // how often the two Z80s take turns in a frame
	double gain;
} machines[] = {
	{ "nova2001", NOVA, 4, 6 * PSG_CLOCKS, QUARTERS, 0.125 },
	{ "ninjakun", NINJA, 8, 4 * PSG_CLOCKS, 100, 0.1 },
	{ "pkunwar", PENGUIN, 4, 8 * PSG_CLOCKS, QUARTERS, 0.125 },
	{ "raiders5", RAIDER, 4, 8 * PSG_CLOCKS, 400, 0.125 },
};

static struct {
	struct ArcZ80 cpu[2];
	struct ArcClock clock[2], psgClock;
	struct Psg psg[2];
	uint8_t work[WORK];              // on boards with two Z80s it is common to both
	uint8_t front[VIDEO], back[VIDEO], sprites[SPRITES], palette[PALETTE];
	uint8_t across, down, flip;
	uint8_t asks;                    // ninjakun's Z80s have a bit each to ask the other
	uint8_t late;
	uint8_t spare[3];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles frontTiles, backTiles, bodies;
	uint32_t colors[PENS];
	uint16_t pens[PENS / 16][16], clear[PENS / 16][16];
} hw;
static struct ArcZ80Bus bus[2];
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream tones[2];

static bool is(enum Kind k) {
	return hw.machine->kind == k;
}

static bool two(void) {
	return is(NINJA) || is(RAIDER);
}

// --- Drawing ---

static uint32_t color(unsigned c) {      // blue, green, red, and two bits that are the lower ones of all three
	unsigned const low = c & 3;
	return ((c & 0x0C) | low) * 0x110000u | ((c >> 2 & 0x0C) | low) * 0x1100u | ((c >> 4 & 0x0C) | low) * 0x11u;
}

static void colorWrite(unsigned at, uint8_t data) {
	uint32_t const c = color(data);
	board.palette[at] = data, hw.colors[at] = c;
	for (unsigned i = 0; i < 16 && at < 16; i++) {
		if (at != 1) {
			hw.colors[BODY_PENS + i * 16 + at] = c;
		}
	}
	if (at < 16) {
		hw.colors[BODY_PENS + at * 16 + 1] = c;
	}
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	unsigned const place = row * 32 + column, other = board.back[0x400 + place], code = board.back[place];
	switch (hw.machine->kind) {
	case NOVA: return (struct ArcCell) { code, hw.pens[BACK_PENS / 16 + (other & 15)], false, false };
	case NINJA: return (struct ArcCell) { code | (other & 0xC0) << 2, hw.pens[BACK_PENS / 16 + (other & 15)], false, false };
	case RAIDER: return (struct ArcCell) { code | (other & 1) << 8, hw.pens[BACK_PENS / 16 + (other >> 4)], false, false };
	default: return (struct ArcCell) { code | (other & 7) << 8, hw.pens[BACK_PENS / 16 + (other >> 4)], false, false };
	}
}

static const uint16_t none[16] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
	ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
static uint8_t wanted;                   // ninjakun's front map: the tiles with this in bit 4, which are before the sprites with 0

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const place = row * 32 + column, other = board.front[0x400 + place], code = board.front[place];
	switch (hw.machine->kind) {
	case NOVA: return (struct ArcCell) { code, hw.clear[FRONT_PENS / 16 + (other & 15)], false, false };
	case NINJA: return (struct ArcCell) { code | (other & 0x20) << 3, (other & 0x10) == wanted ? hw.clear[FRONT_PENS / 16 + (other & 15)] : none, false, false };
	default: return (struct ArcCell) { code, hw.clear[FRONT_PENS / 16 + (other >> 4)], false, false };
	}
}

// pkunwar has one map, whose tiles with bit 3 are before the sprites too
static struct ArcCell overCell(unsigned column, unsigned row) {
	struct ArcCell c = backCell(column, row);
	unsigned const other = board.back[0x400 + row * 32 + column];
	c.pens = other & 8 ? hw.clear[BACK_PENS / 16 + (other >> 4)] : none;
	return c;
}

static void drawBodies(struct ArcCanvas* c, bool turned) {
	unsigned const pens = is(PENGUIN) || is(NOVA) ? 0 : BODY_PENS / 16;
	bool const wide = is(NOVA) || is(NINJA);
	for (unsigned at = 0; at < SPRITES; at += 32) {
		const uint8_t* const s = board.sprites + at;
		if (s[3] & (wide ? 0x80 : 0x08)) {
			continue;
		}
		unsigned const code = wide ? s[0] : s[0] >> 2 | (s[3] & 7u) << 6, which = wide ? s[3] & 15 : s[3] >> 4;
		bool const flipX = wide ? s[3] & 0x10 : s[0] & 1, flipY = wide ? s[3] & 0x20 : s[0] & 2;
		int const x = s[1] - (wide ? (s[3] & 0x40) << 2 : 0), y = (turned ? 240 - s[2] : s[2]) - TOP, atX = turned ? 240 - x : x;
		arcDraw(c, &hw.bodies, code, hw.clear[pens + which], flipX != turned, flipY != turned, atX, y);
		if (!wide) {                     // (without a ninth bit the right edge goes on at the left one)
			arcDraw(c, &hw.bodies, code, hw.clear[pens + which], flipX != turned, flipY != turned, atX - 256, y);
		}
	}
}

static void draw(void) {
	bool const turned = board.flip;
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	unsigned const shift = is(NOVA) ? (turned ? 7 : 0) : is(PENGUIN) || turned ? 0 : 256 - 7;
	bool const moves = !is(PENGUIN);
	arcMap(&c, &hw.backTiles, 32, 32, ((moves ? board.across : 0u) + shift) & 255, ((moves ? board.down : 0u) + TOP) & 255, turned, turned, backCell);
	if (is(NINJA)) {
		wanted = 0x10, arcMap(&c, &hw.frontTiles, 32, 32, 0, TOP, turned, turned, frontCell);
	}
	drawBodies(&c, turned);
	wanted = 0;
	if (is(PENGUIN)) {
		arcMap(&c, &hw.backTiles, 32, 32, 0, TOP, turned, turned, overCell);
	} else {
		arcMap(&c, &hw.frontTiles, 32, 32, 0, TOP, turned, turned, frontCell);
	}
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- The ports ---

static unsigned running;                 // which Z80

static uint64_t now(void) {
	return arcTicks(&board.clock[running], arcZ80Now());
}

static uint8_t input(enum Port p) {
	uint8_t const data = (uint8_t) *hw.port[p];
	// The blank's line is a bit of one of them, low during it.
	unsigned const at = is(NINJA) || is(NOVA) ? SYSTEM : PLAYER1, bit = is(NINJA) ? 0x02 : 0x80;
	return p != at ? data : (uint8_t) ((data & ~bit) | (now() < TICKS_BLANK ? 0 : bit) | (is(NINJA) ? board.asks << 2 : 0));
}

static uint8_t firstIn(unsigned port) {
	return input(is(NINJA) ? (port ? SWITCHES2 : SWITCHES1) : port ? PLAYER2 : PLAYER1);
}

static uint8_t secondIn(unsigned port) {
	return input(is(NOVA) ? (port ? SWITCHES2 : SWITCHES1) : port ? SWITCHES1 : SYSTEM);
}

static void scroll(unsigned port, uint8_t data) {
	*(port ? &board.down : &board.across) = data;
}

static struct PsgWiring wiring[2];

static void tonesTo(uint64_t ticks) {
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wiring[i], arcCycles(&board.psgClock, ticks), &tones[i]);
	}
}

static void toneWrite(unsigned which, bool number, uint8_t data) {
	if (number) {
		psgAddress(&board.psg[which], data);
	} else {
		tonesTo(now());
		psgWrite(&board.psg[which], &wiring[which], data);
	}
}

// --- The Z80s' buses ---

// On the two later boards the second map's memory moves with its scroll registers for the Z80s too.
static uint8_t* backPlace(uint16_t address) {
	unsigned const at = address & 0x7FF;
	return &board.back[((at + (board.across >> 3) + (board.down >> 3 << 5)) & 0x3FF) | (at & 0x400)];
}

static uint8_t novaRead(uint16_t a) {
	return a >> 1 == 0xC000 >> 1 ? psgRead(&board.psg[a & 1], &wiring[a & 1]) : a == 0xC006 ? input(PLAYER1) : a == 0xC007 ? input(PLAYER2) :
		a == 0xC00E ? input(SYSTEM) : 0;
}

static void novaWrite(uint16_t a, uint8_t data) {
	if (a >= 0xC000 && a < 0xC004) {
		toneWrite(a & 1, a & 2, data);
	} else if (a >= 0xB800 && a < 0xC000) {
		board.flip = ~data & 1;
	}
}

// The first two bytes of each are for the first AY-3-8910, the next for the second: its number, and its data
static uint8_t toneRead(unsigned at) {
	return at & 1 ? psgRead(&board.psg[at >> 1], &wiring[at >> 1]) : 0;
}

static uint8_t ninjaRead(uint16_t a) {
	if (a >> 11 == 0xC800 >> 11) {
		return *backPlace(a);
	}
	return a >= 0xD800 && a < 0xDA00 ? board.palette[a & 0x1FF] : a >= 0x8000 && a < 0x8004 ? toneRead(a & 3) : a >= 0xA000 && a < 0xA003 ? input(a & 3) : 0;
}

static void ninjaWrite(uint16_t a, uint8_t data) {
	if (a >> 11 == 0xC800 >> 11) {
		*backPlace(a) = data;
	} else if (a >= 0xD800 && a < 0xDA00) {
		colorWrite(a & 0x1FF, data);
	} else if (a >= 0x8000 && a < 0x8004) {
		toneWrite(a >> 1 & 1, !(a & 1), data);
	} else if (a == 0xA002) {
		if (running) {
			board.asks = data == 0x40 ? board.asks | 2 : data == 0x80 ? board.asks & ~1 : board.asks;
		} else {
			board.asks = data == 0x80 ? board.asks | 1 : data == 0x40 ? board.asks & ~2 : board.asks;
		}
	} else if (a == 0xA003) {
		board.flip = (data ^ running) & 1;
	}
}

static uint8_t penguinRead(uint16_t a) {
	return a >= 0xA000 && a < 0xA004 ? toneRead(a & 3) : 0;
}

static void penguinWrite(uint16_t a, uint8_t data) {
	if (a >= 0xA000 && a < 0xA004) {
		toneWrite(a >> 1 & 1, !(a & 1), data);
	}
}

static uint8_t raiderRead(uint16_t a) {
	return a >= 0x9000 && a < 0x9800 ? *backPlace(a) : a >= 0xC000 && a < 0xC004 ? toneRead(a & 3) : a >= 0xD000 && a < 0xD200 ? board.palette[a & 0x1FF] : 0;
}

static void raiderPort(unsigned at, uint8_t data) {
	if (at < 2) {
		scroll(at, data);
	} else if (at == 2) {
		board.flip = data & 1;
	}
}

static void raiderWrite(uint16_t a, uint8_t data) {
	if (a >= 0x9000 && a < 0x9800) {
		*backPlace(a) = data;
	} else if (a >= 0xD000 && a < 0xD200) {
		colorWrite(a & 0x1FF, data);
	} else if (a >= 0xC000 && a < 0xC004) {
		toneWrite(a >> 1 & 1, !(a & 1), data);
	} else if (a >> 12 == 0xA) {
		raiderPort(a & 0xFFF, data);
	}
}

static uint8_t secondRead(uint16_t a) {
	return a >= 0x8000 && a < 0x8004 ? toneRead(a & 3) : 0;
}

static void secondWrite(uint16_t a, uint8_t data) {
	if (a >= 0x8000 && a < 0x8004) {
		toneWrite(a >> 1 & 1, !(a & 1), data);
	} else if (a >> 12 == 0xE) {
		raiderPort(a & 0xFFF, data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void portOut(uint16_t port, uint8_t data) {
	if (is(PENGUIN) && !(port & 0xFF)) {
		board.flip = data & 1;
	}
}

static void taken(void) {
	board.cpu[running].irq = 0;
}

// --- Loading ---

static bool colorsLoad(void) {
	for (unsigned i = 0; i < PENS; i++) {
		hw.pens[i / 16][i % 16] = (uint16_t) i, hw.clear[i / 16][i % 16] = i % 16 ? (uint16_t) i : ARC_CLEAR;
	}
	if (two()) {
		return true;
	}
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < PROM_COLORS) {
		return false;
	}
	for (unsigned i = 0; i < 512; i++) {
		hw.colors[i] = color(proms->data[((i & 15) == 1 ? i >> 4 & 15 : i & 15) | (i >> 4 & 16)]);
	}
	return true;
}

static bool tilesFrom(struct ArcTiles* t, const struct ArcMemory* all, uint32_t from, uint32_t size, bool bodies) {
	if (!all || all->size < from + size) {
		return false;
	}
	struct ArcMemory const part = { .data = all->data + from, .size = size };
	unsigned const width = bodies ? 16 : 8, bits = width * width * 4;
	struct ArcLayout l = { .width = (uint8_t) width, .height = (uint8_t) width, .planes = 4, .count = size * 8 / bits, .step = bits, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {  // (a body is four tiles)
		l.x[i] = i / 8 * 256 + i % 8 * 4, l.y[i] = i / 8 * 512 + i % 8 * 32;
	}
	return arcTilesLoad(t, &part, &l);
}

// On two of the boards the lower fourteen address lines of the graphics' ROMs are crossed: each is one further than its number says.
static void uncross(const char* tag) {
	static uint8_t before[0x4000];
	const struct ArcMemory* const rom = arcMemory(tag);
	for (size_t part = 0; rom && part + sizeof(before) <= rom->size; part += sizeof(before)) {
		memcpy(before, rom->data + part, sizeof(before));
		for (unsigned at = 0; at < sizeof(before); at++) {
			rom->data[part + ((at << 1 | at >> 13) & 0x3FFF)] = before[at];
		}
	}
}

static bool tilesLoad(void) {
	const char* const init = arcGame.set->init;
	if (!strcmp(init, "pkunwar") || !strcmp(init, "raiders5")) {
		uncross("gfx1"), uncross("gfx2");
	}
	const struct ArcMemory *const first = arcMemory("gfx1"), *const second = arcMemory("gfx2");
	if (!first || first->size < 0x8000 || !tilesFrom(&hw.bodies, first, 0, (uint32_t) first->size, true)) {
		return false;
	}
	uint32_t const all = (uint32_t) first->size;
	switch (hw.machine->kind) {
	case NOVA: return tilesFrom(&hw.frontTiles, first, 0, 0x2000, false) && tilesFrom(&hw.backTiles, first, 0x4000, 0x2000, false);
	case PENGUIN: return tilesFrom(&hw.backTiles, first, 0, all, false);
	default: return second && tilesFrom(&hw.frontTiles, first, 0, is(NINJA) ? all : all / 4, false) && tilesFrom(&hw.backTiles, second, 0, (uint32_t) second->size, false);
	}
}

static void clocksSet(void) {
	for (unsigned i = 0; i < 2; i++) {
		board.clock[i].hertz = (uint64_t) (HERTZ / CPU_TICKS) * (i ? 100 : arcCpuPercent) / 100, board.clock[i].base = HERTZ;
	}
	board.psgClock.hertz = 1, board.psgClock.base = hw.machine->stepTicks;
}

static void stateLoaded(void) {
	clocksSet();
	board.psgClock.rest %= board.psgClock.base;
	for (unsigned i = 0; i < 2; i++) {
		board.clock[i].rest %= HERTZ;
		arcZ80Loaded(&board.cpu[i]);
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&tones[i]);
	}
	for (unsigned i = 0; i < PALETTE && two(); i++) {
		colorWrite(i, board.palette[i]);
	}
	board.flip &= 1, board.late &= 1, board.asks &= 3;
}

static void unload(void) {
	arcTilesFree(&hw.frontTiles), arcTilesFree(&hw.backTiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static void mapsLoad(const uint8_t* program, const uint8_t* second) {
	static uint8_t (*const reads[])(uint16_t) = { novaRead, ninjaRead, penguinRead, raiderRead };
	static void (*const writes[])(uint16_t, uint8_t) = { novaWrite, ninjaWrite, penguinWrite, raiderWrite };
	memset(bus, 0, sizeof(bus));
	for (unsigned i = 0; i < 2; i++) {
		bool const other = i && is(RAIDER);
		bus[i].readOther = other ? secondRead : reads[hw.machine->kind], bus[i].writeOther = other ? secondWrite : writes[hw.machine->kind];
		bus[i].in = nothing, bus[i].out = portOut, bus[i].acknowledge = taken;
	}
	arcZ80Map(&bus[0], 0x0000, 0x7FFF, program, NULL);
	switch (hw.machine->kind) {
	case NOVA:
		arcZ80Map(&bus[0], 0xA000, 0xA7FF, board.front, board.front), arcZ80Map(&bus[0], 0xA800, 0xAFFF, board.back, board.back);
		arcZ80Map(&bus[0], 0xB000, 0xB7FF, board.sprites, board.sprites), arcZ80Map(&bus[0], 0xE000, 0xE7FF, board.work, board.work);
		break;
	case NINJA:
		arcZ80Map(&bus[1], 0x0000, 0x1FFF, second, NULL), arcZ80Map(&bus[1], 0x2000, 0x7FFF, program + 0x2000, NULL);
		for (unsigned i = 0; i < 2; i++) {  // (what one has at E000 is at E400 for the other)
			arcZ80Map(&bus[i], 0xC000, 0xC7FF, board.front, board.front), arcZ80Map(&bus[i], 0xD000, 0xD7FF, board.sprites, board.sprites);
			arcZ80Map(&bus[i], 0xE000, 0xE3FF, board.work + i * 0x400, board.work + i * 0x400);
			arcZ80Map(&bus[i], 0xE400, 0xE7FF, board.work + 0x400 - i * 0x400, board.work + 0x400 - i * 0x400);
		}
		break;
	case PENGUIN:
		arcZ80Map(&bus[0], 0x8000, 0x87FF, board.sprites, board.sprites), arcZ80Map(&bus[0], 0x8800, 0x8FFF, board.back, board.back);
		arcZ80Map(&bus[0], 0xC000, 0xC7FF, board.work, board.work), arcZ80Map(&bus[0], 0xE000, 0xFFFF, program + 0xE000, NULL);
		break;
	default:
		arcZ80Map(&bus[0], 0x8000, 0x87FF, board.sprites, board.sprites), arcZ80Map(&bus[0], 0x8800, 0x8FFF, board.front, board.front);
		arcZ80Map(&bus[0], 0xE000, 0xE7FF, board.work, board.work);
		arcZ80Map(&bus[1], 0x0000, 0x3FFF, second, NULL), arcZ80Map(&bus[1], 0xA000, 0xA7FF, board.work, board.work);
		break;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("sub");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !program || program->size < (is(PENGUIN) ? 0x10000u : 0x8000u) || (two() && (!second || second->size < (is(NINJA) ? 0x2000u : 0x4000u)))
			|| !colorsLoad() || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	mapsLoad(program->data, second ? second->data : NULL);
	uint8_t const steps = hw.machine->steps;
	wiring[0] = (struct PsgWiring) { .steps = steps, .in = is(NOVA) ? NULL : firstIn, .out = is(NOVA) ? scroll : NULL };
	wiring[1] = (struct PsgWiring) { .steps = steps, .in = is(NINJA) ? NULL : secondIn, .out = is(NINJA) ? scroll : NULL };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) HERTZ / hw.machine->stepTicks / steps;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, is(PENGUIN) ? 0xC000 : 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.back, VIDEO, 0 };
	arcWatched[2] = (struct ArcWork) { board.sprites, SPRITES, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones[0]), arcStreamPart(&tones[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		arcZ80Power(&board.cpu[i]);
		board.cpu[i].event = INT64_MAX, board.cpu[i].vector = 0xFF;
		psgPower(&board.psg[i]);
		arcStreamSet(&tones[i], arcOutput.soundRate, arcOutput.soundRate, hw.machine->gain);
	}
	for (unsigned i = 0; i < PALETTE && two(); i++) {
		colorWrite(i, 0);
	}
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const slices = hw.machine->slices;
	clocksSet();
	board.cpu[0].irq |= !board.late, board.cpu[1].irq |= !board.late;
	board.late = 0;
	for (unsigned i = 1; i <= slices; i++) {
		uint32_t const until = TICKS_FRAME / slices * i;
		for (running = 0; running < (two() ? 2u : 1u); running++) {
			arcZ80Run(&board.cpu[running], &bus[running], arcCycles(&board.clock[running], until));
		}
		board.cpu[1].irq |= i < slices && !(i % (slices / QUARTERS));
	}
	draw();
	tonesTo(TICKS_FRAME);

	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tones[0], sums, n), arcStreamMix(&tones[1], sums, n);
	arcSoundFinish(sums, n);
	for (unsigned i = 0; i < (two() ? 2u : 1u); i++) {
		arcZ80Frame(&board.cpu[i], arcClockFrame(&board.clock[i], TICKS_FRAME));
	}
	int64_t const steps = arcClockFrame(&board.psgClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps), psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard nova2001Board = { "UPL's boards of 1983 to 1985", load, unload, power, frame, mode };
