/* Copyright (c) Bryan McPhail, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/karnov.cpp (BSD-3-Clause). */

// Data East's first board with a 68000, of 1987: a map of large tiles, one of letters and 512 sprites in the colors of two PROMs, the sound half of
// the boards of its time, and an 8751 with a part of the program that also counts the coins. The copies have an 8031 in its place, or nothing.

#include "karnov.h"

#include <stdio.h>
#include <string.h>

#include "../cpu8051.h"
#include "../tiles.h"
#include "deckarn.h"
#include "decosound.h"
#include "../slices.h"

enum {
	BASE_HERTZ = 12000000, TICKS_LINE = 2 * 384, LINES = 272, TICKS_FRAME = LINES * TICKS_LINE, TICKS_BLANK = 32 * TICKS_LINE,
	MAME_REFRESH = 60, MAME_BLANK = 2500 * 12,  // MAME's guess, and its blank's 2.5 ms
	CPU_HERTZ = 10000000, GUARD_HERTZ = 8000000, SLICE = 48,
	WIDTH = 256, TOP = 8, HEIGHT = 240, SIZE = 256,
	RAM_WORDS = 0x2000, SPRITE_WORDS = 0x800, MAP_WORDS = 0x400, HUES = 0x400, SPRITE_COLORS = 0x100, MAP_COLORS = 0x200,
};
enum Kind { PLAIN, NO_GUARD, OTHER_GUARD };  // the second and third: copies
enum { LETTERS, TILES, SPRITES, TILE_SETS };
enum { INPUTS, SYSTEM, SWITCHES, COINS, PORTS };
enum { ACROSS, DOWN };

static struct {
	struct Arc68k cpu;
	struct Arc8051 guard;
	struct ArcClock clock, guardClock;
	uint16_t ram[RAM_WORDS], sprites[SPRITE_WORDS], shown[SPRITE_WORDS], text[MAP_WORDS], map[MAP_WORDS];
	uint16_t scroll[2], toGuard, fromGuard;
	uint8_t ports[4];             // what is on the guard's
	uint8_t asksBlank, asksGuard, blankAsks;
	uint8_t coins, late;
	uint32_t length, rest;        // this picture's, in ticks, and what is left over of it
	uint8_t spare[8];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[TILE_SETS];
	uint32_t hues[HUES];
	enum Kind kind;
	bool byColumns;               // the letters' map
} hw;
static struct Arc68kBus bus;
static struct Arc8051Bus guardBus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void lines(void) {
	arc68kIrq(&board.cpu, board.asksBlank ? 7 : board.asksGuard ? 6 : 0);
}

static void acknowledge(int level) {
	if (level == 6 && hw.kind == NO_GUARD) {
		board.asksGuard = 0;
		lines();
	}
}

// --- The guard ---

static void guardTo(uint64_t ticks) {
	if (hw.kind != NO_GUARD) {
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	}
}

static uint8_t guardIn(unsigned port) {
	return port < 2 && hw.kind == PLAIN ? board.ports[port] : port == 3 ? (uint8_t) *hw.port[COINS] : 0xFF;
}

static uint16_t withByte(uint16_t word, unsigned upper, uint8_t data) {
	return upper ? (uint16_t) ((word & 0x00FF) | data << 8) : (uint16_t) ((word & 0xFF00) | data);
}

static void guardOut(unsigned port, uint8_t data) {
	uint8_t const falls = board.ports[port] & ~data;
	board.ports[port] = data;
	if (port != 2) {
		return;
	}
	if (falls & 0x01) {
		board.guard.int0 = 0;
	}
	if (falls & 0x02) {
		board.guard.int1 = 0;
	}
	if (falls & 0x04) {
		board.asksGuard = 1;
		lines();
	}
	for (unsigned i = 0; i < 2; i++) {
		if (falls & 0x10 << i) {
			board.ports[i] = (uint8_t) (board.toGuard >> 8 * i);
		}
		if (falls & 0x40 << i) {
			board.fromGuard = withByte(board.fromGuard, i, board.ports[i]);
		}
	}
}

static void otherOut(unsigned port, uint8_t data) {
	uint8_t const falls = board.ports[port] & ~data;
	board.ports[port] = data;
	if (port == 1 && falls & 1) {
		board.guard.int1 = 0;
	}
	if (port == 1 && falls & 2) {
		board.asksGuard = 1;
		lines();
	}
}

static uint8_t otherRead(uint16_t address) {
	return (uint8_t) ((address & 0xFF) < 2 ? board.toGuard >> 8 * (address & 1) : 0);
}

static void otherWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFF) < 2) {
		board.fromGuard = withByte(board.fromGuard, address & 1, data);
	}
}

// --- The 68000's memory ---

static bool isBlank(void) {
	return !isOver(&board.clock, readCycle68k(), arcMameLike ? MAME_BLANK : TICKS_BLANK, MAME_REFRESH)
		|| isTherePart(&board.clock, readCycle68k(), board.length, board.rest, MAME_REFRESH, MAME_REFRESH);  // (an instruction may end after the frame)
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address & 0xFFFFFE) {
	case 0x0C0000: return (uint16_t) *hw.port[INPUTS];
	case 0x0C0002: return (uint16_t) ((*hw.port[SYSTEM] & ~0x80u) | (isBlank() ? 0x80 : 0));
	case 0x0C0004: return (uint16_t) *hw.port[SWITCHES];
	case 0x0C0006:
		guardTo(nowTicks());
		return hw.kind == NO_GUARD ? 0x56A : board.fromGuard;
	default: return address >= 0x0A0000 && address < 0x0A0800 ? board.text[address >> 1 & (MAP_WORDS - 1)] : 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const word = address >> 1 & (MAP_WORDS - 1);
	if (address >= 0x0A0000 && address < 0x0A1000) {
		put(&board.text[word], data, mask);
		return;
	} else if (address >= 0x0A1000 && address < 0x0A2000) {  // by rows, or by columns
		put(&board.map[address & 0x800 ? (word & 31) << 5 | word >> 5 : word], data, mask);
		return;
	}
	switch (address & 0xFFFFFE) {
	case 0x0C0000:
		board.asksGuard = hw.kind == NO_GUARD ? board.asksGuard : 0;
		lines();
		break;
	case 0x0C0002:
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case 0x0C0004: memcpy(board.shown, board.sprites, sizeof(board.shown)); break;
	case 0x0C0006:
		guardTo(nowTicks());
		if (hw.kind == NO_GUARD) {
			board.asksGuard = 1;
			lines();
		} else {
			board.toGuard = data;
			board.guard.int1 = 1;
		}
		break;
	case 0x0C0008: put(&board.scroll[ACROSS], data, mask); break;
	case 0x0C000A: put(&board.scroll[DOWN], data, mask); break;
	case 0x0C000C: case 0x0C000E:
		board.blankAsks = address >> 1 & 1;
		board.asksBlank = 0;
		lines();
		break;
	default: break;
	}
}

// --- The picture ---

static uint16_t pens[2][HUES];   // the color of each dot: as it is, or none for each eighth
static uint16_t dots[2][SIZE * SIZE];
static struct ArcCanvas back = { .dots = dots[0], .width = SIZE, .height = SIZE }, front = { .dots = dots[1], .width = SIZE, .height = SIZE };

static struct ArcCell mapCell(unsigned column, unsigned row) {
	uint16_t const v = board.map[row * 32 + column];
	return (struct ArcCell) { v & 0x7FF, pens[0] + MAP_COLORS + 16 * (v >> 12), false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	uint16_t const v = board.text[hw.byColumns ? column * 32 + row : row * 32 + column];
	return (struct ArcCell) { v & 0xFFF, pens[1] + 8 * (v >> 14), false, false };
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint8_t over[HEIGHT][DECKARN_WIDTH];
	unsigned const turn = board.scroll[ACROSS] & 0x8000 ? 0xFF : 0;  // (the whole is upside down then, the sprites by their own chip)
	arcCanvasStart(&back, 0);
	arcCanvasStart(&front, ARC_CLEAR);
	arcMap(&back, &hw.tiles[TILES], 32, 32, board.scroll[ACROSS] & 0x1FF, board.scroll[DOWN] & 0x1FF, false, false, mapCell);
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, letterCell);
	deckarnDraw(board.shown, SPRITE_WORDS, &hw.tiles[SPRITES], turn, TOP, TOP + HEIGHT, over);
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = ((TOP + y) ^ turn) * SIZE;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = line + (x ^ turn);
			unsigned const hue = front.dots[at] != ARC_CLEAR ? front.dots[at] : over[y][x] ? SPRITE_COLORS + over[y][x] : back.dots[at];
			arcPicture[y * WIDTH + x] = hw.hues[hue];
		}
	}
}

// Four bits a color from two PROMs, over the resistors of a chip RM-C3
static void huesMake(const struct ArcMemory* proms) {
	for (unsigned i = 0; i < HUES; i++) {
		unsigned word = proms->data[i] | (unsigned) proms->data[HUES + i] << 8;
		hw.hues[i] = 0;
		for (unsigned part = 0; part < 3; part++, word >>= 4) {
			uint32_t const level = 0x0E * (word & 1) + 0x1F * (word >> 1 & 1) + 0x43 * (word >> 2 & 1) + 0x8F * (word >> 3 & 1);
			hw.hues[i] |= level << (16 - 8 * part);
		}
		pens[0][i] = (uint16_t) i, pens[1][i] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.guardClock.hertz = GUARD_HERTZ, board.guardClock.base = (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	arc8051Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= board.clock.base, board.guardClock.rest %= board.guardClock.base, board.rest %= MAME_REFRESH;
	board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(unsigned set, const char* tag, bool large) {
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const quarter = from ? (uint32_t) from->size / 4 * 8 : 0;
	struct ArcLayout l = { .width = large ? 16 : 8, .height = large ? 16 : 8, .planes = large ? 4 : 3, .step = large ? 256 : 64 };
	l.count = quarter / l.step;
	if (large) {
		l.plane[0] = 3 * quarter, l.plane[1] = 0, l.plane[2] = quarter, l.plane[3] = 2 * quarter;
	} else {
		l.plane[0] = 3 * quarter, l.plane[1] = 2 * quarter, l.plane[2] = quarter;
	}
	for (unsigned i = 0; i < l.width; i++) {
		l.x[i] = !large ? i : i < 8 ? 128 + i : i - 8;
		l.y[i] = i * 8;
	}
	return from && arcTilesLoad(&hw.tiles[set], from, &l);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1_P2", "SYSTEM", "DSW", "COIN" };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu"), *const proms = arcMemory("proms");
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(machine, "karnovjbl") ? NO_GUARD : !strcmp(machine, "chelnovjbl") ? OTHER_GUARD : PLAIN;
	hw.byColumns = !strcmp(machine, "wndrplnt");
	if (!program || program->size < 0x60000 || !sound || sound->size < 0x10000 || !proms || proms->size < 2 * HUES
		|| (hw.kind != NO_GUARD && (!guard || guard->size < (hw.kind == PLAIN ? 0x1000 : 0x2000)))
		|| !tilesLoad(LETTERS, "char", false) || !tilesLoad(TILES, "tiles", true) || !tilesLoad(SPRITES, "sprites", true)) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	huesMake(proms);
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x05FFFF, program->data, NULL);
	arc68kMap(&bus, 0x060000, 0x063FFF, board.ram, board.ram);
	arc68kMap(&bus, 0x080000, 0x080FFF, board.sprites, board.sprites);
	if (hw.kind == PLAIN) {
		guardBus = (struct Arc8051Bus) { .rom = guard->data, .mask = 0xFFF, .in = guardIn, .out = guardOut };
	} else if (hw.kind == OTHER_GUARD) {
		guardBus = (struct Arc8051Bus) { .rom = guard->data, .mask = 0x1FFF, .read = otherRead, .write = otherWrite, .in = guardIn, .out = otherOut };
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike ? MAME_REFRESH : (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x060000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);

	static const struct DecoPlace places[] = { { 0x0800, 0x0800, DECO_LATCH }, { 0x1000, 0x1001, DECO_OPN }, { 0x1800, 0x1801, DECO_OPL } };
	struct DecoSound const parts = { .cpu = DECO_6502, .kind = ARC_6502, .hertz = 1500000, .program = sound->data, .programFrom = 0x8000, .ramSize = 0x600,
		.places = places, .count = 3, .opn = 1500000, .opl = 3000000, .opl2 = hw.kind == NO_GUARD, .oplAsks = true, .latchNmi = true, .fmGain = 0.25,
		.psgGain = 0.25, .oplGain = 1.0 };
	decoSoundLoad(&parts, BASE_HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	memset(board.ports, 0xFF, sizeof(board.ports));
	arc8051Reset(&board.guard);
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.length = TICKS_FRAME;
	if (arcMameLike) {
		uint32_t const due = BASE_HERTZ + board.rest;
		board.length = due / MAME_REFRESH, board.rest = due % MAME_REFRESH;
	}
	uint8_t const coins = (~*hw.port[COINS] & 0xE0) != 0;
	board.guard.int0 |= coins && !board.coins && hw.kind == PLAIN;
	board.coins = coins;
	if (!board.late && board.blankAsks) {
		board.asksBlank = 1;
		lines();
	}
	board.late = 0;
	uint32_t const step = hw.kind == NO_GUARD ? board.length : SLICE;
	for (uint32_t t = 0; t < board.length;) {
		t = t + step < board.length ? t + step : board.length;
		arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, t, MAME_REFRESH));
		guardTo(t);
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(board.length, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, board.length));
	board.guard.clock -= hw.kind == NO_GUARD ? 0 : arcClockFrame(&board.guardClock, board.length);
}

static void mode(void) {
}

const struct ArcBoard karnovBoard = { "Data East's first board with a 68000, of 1987", load, unload, power, frame, mode };
