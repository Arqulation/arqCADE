/* Copyright (c) Luca Elia, David Haywood, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/megasys1.cpp, megasys1_v.cpp and ms1_gatearray.cpp (BSD-3-Clause). */

// Jaleco's Mega System 1 of 1988 to 1993: a 68000, three maps (jalmaps.h), and sprites that are drawn into a picture of their own, which the program may
// have left standing, so that they trail. A PROM says for every dot which of the four is seen, by which of them have something there and by a number from
// 0 to 15 that the program chooses. On most of System A's boards a gate array has the program's lines crossed, and answers a sequence of words with one of
// its own in the place of a piece of the ROM. The sound's side is in ms1sound.c. The first board (System Z) has two maps, and its sprites straight out
// of the work RAM; the last (System D) two maps and no processor for the sound. Many of System B's and C's have a TMP91640 between the 68000 and the
// controls, which reads the ports for it.

#include "megasys1.h"
#include "jalgate.h"
#include "jalmaps.h"
#include "ms1sound.h"
#include "../simd.h"
#include "../tlcs90.h"

#include <stdio.h>
#include <string.h>

enum {
	BLANK = 240, TOP = 16, WIDTH = 256, HEIGHT = 224, LAYERS = 3,
	WORK = 0x8000, OBJECTS = 0x1000, BODIES = 0x400, BODIES_AT = 0x4000, COLORS = 0x400,  // words
	PROGRAM = 0x40000, MCU_ROM = 0x4000, MCU_RAM = 0x100, MCU_RAM_AT = 0xFDC0,
	SLICES = 8,                      // of a line, in which the two 68000s take turns; and with a guard, for whose answers a program waits 700 cycles at most
	GUARDED_SLICES = 48,
};
enum System { SYSTEM_Z, SYSTEM_A, SYSTEM_B, SYSTEM_C, SYSTEM_D };

enum Kind {
	ONE_ASK = 1,                     // only the blank interrupts, and only when the first word of the work RAM isn't 0
	FOURFOLD = 2,                    // the second map's small tiles count as its large ones do
	COPY = 4, OTHER_PORTS = 8,       // copies of System B's: other lines interrupt, and the ports are straight on the bus; in another order
	SIMULATED = 16,                  // a guard whose ROM hasn't been read hands out the ports: MAME's answers for it
	GUARDED = 32,                    // the same guard, a TMP91640, with its ROM
};
static const struct Machine {
	const char* name;
	uint8_t system, array, voices, kind;
} machines[] = {
	{ "system_Z", SYSTEM_Z, JAL_PLAIN, MS1_Z80, 0 }, { "system_A", SYSTEM_A, JAL_PLAIN, MS1_FULL, 0 },
	{ "system_A_p47bl", SYSTEM_A, JAL_PLAIN, MS1_NIBBLES, 0 }, { "system_A_kickoffb", SYSTEM_A, JAL_PLAIN, MS1_ONE, 0 },
	{ "system_A_d65006", SYSTEM_A, JAL_D65006, MS1_FULL, 0 }, { "system_A_gs88000", SYSTEM_A, JAL_GS88000, MS1_FULL, 0 },
	{ "system_A_unkarray", SYSTEM_A, JAL_UNKNOWN, MS1_FULL, 0 }, { "system_A_iganinju", SYSTEM_A, JAL_PLAIN, MS1_FULL, ONE_ASK },
	{ "system_A_d65006_iganinju", SYSTEM_A, JAL_D65006, MS1_FULL, ONE_ASK }, { "system_A_gs88000_soldam", SYSTEM_A, JAL_GS88000, MS1_FULL, FOURFOLD },
	{ "system_A_d65006_soldam", SYSTEM_A, JAL_D65006, MS1_FULL, FOURFOLD }, { "system_B_monkelf", SYSTEM_B, JAL_PLAIN, MS1_CROSSED, COPY },
	{ "system_Bbl", SYSTEM_B, JAL_PLAIN, MS1_NONE, COPY | OTHER_PORTS }, { "system_B_hayaosi1", SYSTEM_B, JAL_PLAIN, MS1_SLOW, SIMULATED },
	{ "system_C_iosim", SYSTEM_C, JAL_PLAIN, MS1_CROSSED, SIMULATED }, { "system_D", SYSTEM_D, JAL_PLAIN, MS1_ALONE, 0 },
	{ "system_B_iomcu", SYSTEM_B, JAL_PLAIN, MS1_CROSSED, GUARDED }, { "system_C_iomcu", SYSTEM_C, JAL_PLAIN, MS1_CROSSED, GUARDED },
};
static const struct Raster {         // a tick is a dot, where the boards have been measured; else 56.18 Hz, as the first of them had
	uint32_t hertz;
	uint16_t line, lines;
} rasters[] = {
	{ 5618 * 256 * 4, 400, 256 }, { 6000000, 406, 263 }, { 6000000, 384, 278 }, { 6000000, 384, 278 }, { 5618 * 256 * 4, 400, 256 },
};
static const uint32_t processors[] = { 6000000, 6000000, 8000000, 12000000, 8000000 };
static const struct Places {         // on the bus: units of 4 KiB; the work RAM's of 64 KiB
	uint32_t mask;
	uint16_t registers, palette, ports, objects, maps[LAYERS], work, workEnd;
} places[] = {
	{ 0x0FFFFF, 0x84, 0x88, 0x80, 0x8C, { 0x90, 0x94, 0 }, 0x0F, 0x0F }, { 0x0FFFFF, 0x84, 0x88, 0x80, 0x8C, { 0x90, 0x94, 0x98 }, 0x0F, 0x0F },
	{ 0x0FFFFF, 0x44, 0x48, 0xE0, 0x4E, { 0x50, 0x54, 0x58 }, 0x06, 0x07 }, { 0x1FFFFF, 0xC2, 0xF8, 0xD8, 0xD2, { 0xE0, 0xE8, 0xF0 }, 0x1C, 0x1F },
	{ 0xFFFFFF, 0xC2, 0xD8, 0x100, 0xCA, { 0xE8, 0xD0, 0 }, 0x1F, 0x1F },
};
enum Register { MAP_0 = 0, MAP_1 = 4, MAP_2 = 8, SHOWN = 12, BODY_HOW, SCREEN_HOW, TO_SOUND, BODY_BANK, NOTHING };
enum { SPLIT = 0x100, STAYS = 0x10, TURNED = 1, SILENCE = 0x10 };  // bits of what BODY_HOW and SCREEN_HOW have
enum { WORD = 1, RESET = 2 };        // what the main 68000 has stopped for
enum Port { SYSTEM, PLAYER1, PLAYER2, SWITCHES, SWITCHES_1, SWITCHES_2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct JalMap maps[LAYERS];
	uint16_t work[WORK], objects[OBJECTS], palette[COLORS];
	uint16_t laterObjects[2][OBJECTS], laterBodies[2][BODIES];  // as they were one and two blanks ago
	uint16_t shown, bodyHow, screenHow, bodyBank;               // registers
	struct JalGate gate;
	uint16_t guard, sent;                                       // the guard's answer; the word for the sound's processor
	uint8_t trails[HEIGHT][WIDTH];                              // the sprites' picture: a color's four bits above a dot's
	uint8_t asks, stops, late;
	uint8_t toGuard;                                            // what the 68000 last said to the TMP91640
	struct Tlcs90 mcu;
	struct ArcClock mcuClock;
	uint8_t mcuRam[MCU_RAM];                                    // the half of its RAM that a TMP90C840 hasn't got
} board;
static struct {
	const struct Machine* machine;
	const struct Raster* raster;
	const struct Places* at;
	const uint32_t* port[PORTS];
	const uint8_t* codes;                                       // the guard's commands
	uint16_t* program;
	uint32_t programSize;
	struct JalMapWires maps[LAYERS];
	struct ArcTiles bodies;
	uint8_t pick[16][32], valid;                                // which of the four is seen
	bool noPort;
} hw;
static struct Arc68kBus bus;
static struct Tlcs90Bus mcuBus;

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

enum { CLEAR = 0x0F, BODY = 3, BLACK = 0xFFFF };
static uint16_t dots[HEIGHT][WIDTH];
static uint32_t hues[COLORS];
static int drawn;                    // the lines that are, since the last blank

static void hueSet(unsigned at) {
	unsigned const c = board.palette[at];
	unsigned red, green, blue;
	if (hw.machine->system == SYSTEM_D) {
		red = c >> 11 & 31, green = c >> 6 & 31, blue = c >> 1 & 31;
	} else {
		red = (c >> 11 & 30) | (c >> 3 & 1), green = (c >> 7 & 30) | (c >> 2 & 1), blue = (c >> 3 & 30) | (c >> 1 & 1);
	}
	hues[at] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
}

struct Body {
	unsigned tile, color, grain;     // grain: dots are repeated in squares, from the first or the last of each on
	bool flipX, flipY, last;
	int x, y;
};

static void bodyDraw(const struct Body* b, int from, int to, uint8_t taken[HEIGHT][WIDTH]) {
	const uint8_t* const tile = hw.bodies.dots + (size_t) (b->tile % hw.bodies.count) * 256;
	for (int i = 0; i < 16; i++) {
		int const line = b->y + i - TOP;
		if (line < from || line >= to) {
			continue;
		}
		unsigned const down = (unsigned) (b->flipY ? 15 - i : i);
		const uint8_t* const row = tile + (b->last ? down | b->grain : down & ~b->grain) * 16;
		for (int k = 0; k < 16; k++) {
			int const x = b->x + k;
			unsigned const across = (unsigned) (b->flipX ? 15 - k : k);
			uint8_t const dot = row[b->last ? across | b->grain : across & ~b->grain];
			if (dot != CLEAR && x >= 0 && x < WIDTH && !taken[line][x]) {
				taken[line][x] = 1;
				board.trails[line][x] = (uint8_t) (b->color << 4 | dot);
			}
		}
	}
}

static int place(unsigned at) {      // nine bits, the highest of them the sign
	return (int) (at & 0x1FF) - (at & 0x100 ? 0x200 : 0);
}

static struct Body bodyOf(const uint16_t* words) {
	unsigned const look = words[4];
	return (struct Body) {
		.tile = words[7], .color = look & 15, .grain = look >> 8 & 15, .last = look & 0x1000, .flipX = look & 0x40, .flipY = look & 0x80,
		.x = place(words[5]), .y = place(words[6]),
	};
}

static void bodiesDraw(int from, int to) {
	static uint8_t taken[HEIGHT][WIDTH];
	memset(taken[from], 0, (size_t) (to - from) * WIDTH);
	if (hw.machine->system == SYSTEM_Z) {
		memset(board.trails[from], 0xFF, (size_t) (to - from) * WIDTH);
		for (int i = 127; i >= 0; i--) {
			struct Body b = bodyOf(board.work + BODIES_AT + 8 * i);
			b.grain = 0, b.last = false;
			bodyDraw(&b, from, to, taken);
		}
		return;
	}
	unsigned const fades = board.bodyHow & STAYS ? board.bodyHow & 15 : 16;  // the colors below this one go away
	unsigned const mask = board.bodyHow & SPLIT ? 7 : 15;
	for (int y = from; y < to; y++) {
		for (int x = 0; x < WIDTH; x++) {
			uint8_t* const dot = &board.trails[y][x];
			*dot = (unsigned) (*dot >> 4 & mask) < fades ? 0xFF : *dot;
		}
	}
	for (int i = OBJECTS / 4 - 4; i >= 0; i -= 4) {        // (the last of them lies above the others)
		for (unsigned turned = 0; turned < 4; turned++) {  // a list for each way in which a sprite can be turned
			const uint16_t* const object = board.laterObjects[1] + (unsigned) i + turned * (OBJECTS / 4);
			const uint16_t* const words = board.laterBodies[1] + (object[0] & 0x7F) * 8;
			if ((words[4] >> 6 & 3) != turned) {
				continue;
			}
			struct Body b = bodyOf(words);
			b.x = place(words[5] + object[1]), b.y = place(words[6] + object[2]);
			b.tile = ((words[7] + object[3]) & 0xFFF) + (board.bodyBank & 1) * 0x1000;
			bodyDraw(&b, from, to, taken);
		}
	}
}

static void lineDraw(int y) {
	static const uint16_t firsts[2][4] = { { 0, 0x100, 0x200, 0x300 }, { 0, 0x200, 0, 0x100 } };
	bool const z = hw.machine->system == SYSTEM_Z, turned = board.screenHow & TURNED, split = board.bodyHow & SPLIT;
	int const line = turned ? HEIGHT - 1 - y : y;
	unsigned const shown = z ? 0x0B : board.shown, layers = z || hw.machine->system == SYSTEM_D ? 2 : LAYERS;
	const uint8_t* const pick = hw.pick[z ? 0 : board.shown >> 8 & 15];
	const uint16_t* const first = firsts[z];
	uint16_t map[LAYERS][WIDTH];
	for (unsigned l = 0; l < LAYERS; l++) {
		if (l < layers) {
			jalMapLine(&board.maps[l], &hw.maps[l], (unsigned) line + TOP, map[l], WIDTH);
		} else {
			memset(map[l], 0xFF, sizeof(map[l]));
		}
	}
#ifndef __clang__
	// Sixteen dots at once, as bytes: the order's number of each, then which of the four it says is seen
	typedef uint8_t Bytes __attribute__((vector_size(16)));
	Bytes const each = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	Bytes orders[2];
	memcpy(orders, pick, sizeof(orders));
	_Static_assert(WIDTH % 16 == 0, "whole groups of sixteen");
	for (int x = 0; x < WIDTH; x += 16) {
		Bytes body, maps[LAYERS];
		memcpy(&body, &board.trails[line][x], sizeof(body));
		Bytes const there = (Bytes) ((body & 15) != CLEAR) & (uint8_t) (shown & 8 ? 0xFF : 0);
		Bytes at = (body >> 7 & (uint8_t) split) | (there & 16);
		for (unsigned l = 0; l < LAYERS; l++) {
			Bytes one, two;
			memcpy(&one, &map[l][x], sizeof(one)), memcpy(&two, &map[l][x + 8], sizeof(two));
			maps[l] = __builtin_shuffle(one, two, each * 2);  // (the lower halves)
			at |= (Bytes) ((maps[l] & 15) != JAL_CLEAR) & (uint8_t) (shown >> l & 1 ? 2u << l : 0);
		}
		Bytes const which = __builtin_shuffle(orders[0], orders[1], at);
		Bytes low = (Bytes) (which >= BODY) & there & body & (uint8_t) (split ? 0x7F : 0xFF), high = (Bytes) (which >= BODY) & there & (uint8_t) (first[BODY] >> 8);
		for (unsigned l = 0; l < LAYERS; l++) {
			low |= (Bytes) (which == (uint8_t) l) & maps[l], high |= (Bytes) (which == (uint8_t) l) & (uint8_t) (first[l] >> 8);
		}
		if (turned) {
			low = __builtin_shuffle(low, 15 - each), high = __builtin_shuffle(high, 15 - each);
		}
		Bytes const zip = (each >> 1) + (each & 1) * 16;
		Bytes const one = __builtin_shuffle(low, high, zip), two = __builtin_shuffle(low, high, zip + 8);
		uint16_t* const to = &dots[y][turned ? WIDTH - 16 - x : x];
		memcpy(to, &one, sizeof(one)), memcpy(to + 8, &two, sizeof(two));
	}
#else
	for (int x = 0; x < WIDTH; x++) {
		uint8_t const body = board.trails[line][x];
		unsigned const low = split && body & 0x80, there = shown & 8 && (body & 15) != CLEAR;
		unsigned at = low | there << 4;
		for (unsigned l = 0; l < LAYERS; l++) {
			at |= (shown >> l & 1 && (map[l][x] & 15) != JAL_CLEAR ? 2u : 0u) << l;
		}
		unsigned const which = pick[at];
		uint16_t const dot = which < BODY ? (uint16_t) (first[which] + (map[which][x] & 0xFF))
			: there ? (uint16_t) (first[BODY] + (body & (split ? 0x7F : 0xFF))) : 0;
		dots[y][turned ? WIDTH - 1 - x : x] = dot;
	}
#endif
}

static void paint(int from, int to) {
	if (arcPictureSkipped) {
		return;
	}
	for (int y = from; y < to; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hues[dots[y][x]];
		}
	}
}

static void drawTo(int end) {
	int const from = drawn;
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= from) {
		return;
	}
	drawn = end;
	if (board.screenHow & TURNED) {
		bodiesDraw(HEIGHT - end, HEIGHT - from);
	} else {
		bodiesDraw(from, end);
	}
	for (int y = from; y < end; y++) {
		lineDraw(y);
	}
	if (!arcMameLike) {
		paint(from, end);
	}
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// Before something changes that the picture is made of, what the screen has shown is drawn, with the line that it is at. (MAME draws up to the line
// before that one, and has one set of colors for the whole of a picture.)
static void changes(bool map) {
	int const line = (int) (nowTicks() / hw.raster->line) - (hw.raster->lines - BLANK) - TOP;
	if (!arcMameLike) {
		drawTo(line + 1);
	} else if (map) {
		drawTo(line);
	}
}

static void programMap(void) {
	unsigned const system = hw.machine->system;
	for (uint32_t at = 0; at < 1 << 24; at += hw.at->mask + 1) {
		uint32_t const first = system == SYSTEM_Z || system == SYSTEM_B || system == SYSTEM_D ? PROGRAM : 2 * PROGRAM;
		arc68kMap(&bus, at, at + first - 1, hw.program, NULL);
		if (system == SYSTEM_B) {
			arc68kMap(&bus, at + 0x80000, at + 0x80000 + PROGRAM - 1, hw.program + PROGRAM / 2, NULL);
		}
		if (board.gate.answers) {
			bus.read[(at + jalGatePlace(&board.gate)) >> ARC_68K_PAGE] = NULL;
		}
	}
}

// --- The main 68000's bus ---

static void askSet(void) {
	int level = 7;
	while (level && !(board.asks >> level & 1)) {
		level--;
	}
	arc68kIrq(&board.cpu, level);
}

static void ask(unsigned level) {
	board.asks |= (uint8_t) (1 << level);
	askSet();
}

static void taken(int level) {
	board.asks &= (uint8_t) ~(1 << level);
	askSet();
}

static enum Register registerAt(unsigned at) {
	unsigned const system = hw.machine->system;
	if (system >= SYSTEM_C) {
		switch (at) {
		case 0x000: case 0x002: case 0x004: return (enum Register) (MAP_0 + at / 2);
		case 0x008: case 0x00A: case 0x00C: return (enum Register) (MAP_1 + at / 2 - 4);
		case 0x100: case 0x102: case 0x104: return system == SYSTEM_C ? (enum Register) (MAP_2 + (at & 0xFF) / 2) : NOTHING;
		case 0x108: return system == SYSTEM_C ? BODY_BANK : NOTHING;
		case 0x200: return BODY_HOW;
		case 0x208: return SHOWN;
		case 0x308: return SCREEN_HOW;
		default: return NOTHING;
		}
	}
	switch (at) {
	case 0x000: return system == SYSTEM_Z ? NOTHING : SHOWN;
	case 0x008: case 0x00A: case 0x00C: return system == SYSTEM_Z ? NOTHING : (enum Register) (MAP_2 + at / 2 - 4);
	case 0x100: return system == SYSTEM_Z ? NOTHING : BODY_HOW;
	case 0x200: case 0x202: case 0x204: return (enum Register) (MAP_0 + (at & 0xFF) / 2);
	case 0x208: case 0x20A: case 0x20C: return (enum Register) (MAP_1 + (at & 0xFF) / 2 - 4);
	case 0x300: return SCREEN_HOW;
	case 0x308: return TO_SOUND;
	default: return NOTHING;
	}
}

static uint16_t registerRead(unsigned at) {
	enum Register const which = registerAt(at);
	return which < SHOWN ? board.maps[which / 4].scroll[which & 3] : which == BODY_HOW ? board.bodyHow : 0;
}

static void soundSend(uint16_t data) {
	board.sent = data;
	board.stops |= WORD;
	arc68kStop();
}

static void registerWrite(unsigned at, uint16_t data, uint16_t mask) {
	enum Register const which = registerAt(at);
	if (which == NOTHING) {
		return;
	}
	if (which == TO_SOUND) {
		soundSend(data);
		return;
	}
	changes(which < SHOWN);
	switch (which) {
	case SHOWN:
		put(&board.shown, data, mask);
		if (arcMameLike) {               // (MAME draws what it hasn't yet after the change)
			drawTo((int) (nowTicks() / hw.raster->line) - (hw.raster->lines - BLANK) - TOP + 1);
		}
		break;
	case BODY_HOW: put(&board.bodyHow, data, mask); break;
	case BODY_BANK: put(&board.bodyBank, data, mask); break;
	case SCREEN_HOW:
		put(&board.screenHow, data, mask);
		board.stops |= RESET;
		arc68kStop();
		break;
	default:
		if (hw.machine->kind & COPY && !(hw.machine->kind & OTHER_PORTS) && !(which & 3)) {  // (its program counts on this; what does it is unknown)
			data = (uint16_t) (data - ((data & 15) > (which == MAP_0 ? 13 : which == MAP_1 ? 11 : 15) ? 16 : 0));
		}
		put(&board.maps[which / 4].scroll[which & 3], data, mask);
		break;
	}
}

// The guard and the main 68000 take turns, GUARDED_SLICES of them in a line. But the guard only hears of the 68000 when that comes to its port, and all
// that the 68000 notices by itself is an interrupt. So the guard does a whole line ahead, the slices in which it asks are noted, and the 68000 runs up to
// the next of those. If it does come to the port, the guard is put back and does the line up to there again, and the rest of it is done in turns.
static struct {
	bool on, again;
	unsigned done, to;               // slices: up to where the 68000 has heard of the guard's asking, and where it runs to
	uint64_t line, asks;             // the line's start; a bit for a slice
	struct Tlcs90 mcu;
	uint8_t ram[MCU_RAM];
	uint16_t guard;
} ahead;
static uint64_t sliceEnd(unsigned n) {
	return ahead.line + n * hw.raster->line / GUARDED_SLICES;
}
static unsigned sliceOf(const struct ArcClock* clock, int64_t now) {  // (from 1 on)
	unsigned n = 1;
	while (n <= GUARDED_SLICES && arcCycles(clock, sliceEnd(n)) <= now) {
		n++;
	}
	return n;
}

static void guardAsks(void) {
	if (ahead.on || ahead.again) {
		unsigned const n = sliceOf(&board.mcuClock, board.mcu.clock);
		if (ahead.on) {
			ahead.asks |= 1ull << n;
			return;
		} else if (n <= ahead.done) {
			return;                      // (it has been heard)
		}
	}
	ask(2);
}

// The TMP91640. Its data bus is the ports' where its program looks beyond the first 64 KiB, a bank for each
static uint8_t mcuRead(uint32_t address) {
	static const uint8_t ports[8] = { PORTS, PLAYER1, PLAYER2, SWITCHES_1, SWITCHES_2, SYSTEM, PORTS, PORTS };
	unsigned const bank = address >> 16;
	if (address - MCU_RAM_AT < MCU_RAM) {
		return board.mcuRam[address - MCU_RAM_AT];
	}
	if (bank == 7) {
		guardAsks();
	}
	return bank < 8 && ports[bank] < PORTS ? (uint8_t) *hw.port[ports[bank]] : 0;
}

static void mcuWrite(uint32_t address, uint8_t data) {
	if (address - MCU_RAM_AT < MCU_RAM) {
		board.mcuRam[address - MCU_RAM_AT] = data;
	}
}

static uint8_t mcuPins(unsigned port) {
	return port == 1 ? board.toGuard : 0xFF;
}

static void mcuDrive(unsigned port, uint8_t data) {
	if (port == 2) {
		board.guard = data;
	}
}

static void mcuTo(uint64_t ticks) {
	tlcs90Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
}

static void guardAhead(void) {
	ahead.mcu = board.mcu, ahead.guard = board.guard;
	memcpy(ahead.ram, board.mcuRam, sizeof(ahead.ram));
	ahead.asks = 0, ahead.done = 0, ahead.on = true;
	mcuTo(sliceEnd(GUARDED_SLICES));
}

// The 68000 comes to its port
static void guardNow(void) {
	uint64_t const now = nowTicks();
	if (ahead.on) {
		unsigned const n = sliceOf(&board.clock, arcCycles(&board.clock, now));
		ahead.on = false;
		for (unsigned i = ahead.done + 1; i < n; i++) {
			if (ahead.asks >> i & 1) {
				ask(2);
			}
		}
		board.mcu = ahead.mcu, board.guard = ahead.guard;
		memcpy(board.mcuRam, ahead.ram, sizeof(ahead.ram));
		ahead.done = n - 1, ahead.again = true;
		mcuTo(sliceEnd(n - 1));
		ahead.again = false;
		ahead.to = n < ahead.to ? n : ahead.to;
		arc68kStop();
	}
	mcuTo(now);
}

static uint16_t portsRead(uint32_t address) {
	static const uint8_t orders[2][5] = { { PLAYER1, PLAYER2, SWITCHES_1, SWITCHES_2, SYSTEM }, { SYSTEM, PLAYER1, PLAYER2, SWITCHES_1, SWITCHES_2 } };
	unsigned const at = (address & 0xFFF) >> 1;
	if (hw.machine->system <= SYSTEM_A) {
		return at < 4 ? (uint16_t) *hw.port[at] : at == 4 && hw.machine->system == SYSTEM_A ? ms1SoundAnswer() : 0;
	}
	if (hw.machine->system == SYSTEM_D) {
		return at ? 0 : board.guard == 0x02 ? 0x03 : board.guard == 0x51 ? (uint16_t) *hw.port[PLAYER1]
			: board.guard == 0x52 ? (uint16_t) *hw.port[PLAYER2] : board.guard;
	}
	if (hw.machine->kind & COPY) {
		return at >= 1 && at < 6 ? (uint16_t) *hw.port[orders[hw.machine->kind & OTHER_PORTS ? 1 : 0][at - 1]] : 0;
	}
	if (hw.machine->kind & GUARDED && !at) {
		guardNow();
	}
	return at ? 0 : board.guard;
}

static void guardWrite(uint16_t data, uint16_t mask) {
	if (hw.machine->kind & GUARDED) {
		guardNow();
		board.toGuard = (uint8_t) data;
		tlcs90Set(&board.mcu, TLCS90_INT0, true), tlcs90Set(&board.mcu, TLCS90_INT0, false);  // (its program has it look at the edge)
		return;
	}
	if (hw.machine->system == SYSTEM_D) {
		put(&board.guard, data, mask);
		if ((board.guard & 0x90) == 0x90) {
			ms1SoundBank(nowTicks(), board.guard & 7);
		}
		ask(4);
		return;
	}
	static const uint8_t ports[5] = { SYSTEM, PLAYER1, PLAYER2, SWITCHES_1, SWITCHES_2 };
	for (unsigned i = 0; hw.codes && i < 7; i++) {
		if ((data & 0xFF) == hw.codes[i]) {
			board.guard = i < 5 ? (uint16_t) *hw.port[ports[i]] : i == 5 ? 0x0D : 0x06;
			ask(2);
			return;
		}
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	unsigned const system = hw.machine->system;
	address &= hw.at->mask;
	unsigned const page = address >> 12;
	if (address < JAL_GATED && hw.machine->array != JAL_PLAIN) {
		uint16_t data = hw.program[address >> 1];
		jalGateRead(&board.gate, hw.machine->array, address, &data);
		return data;
	}
	if (page == hw.at->registers) {
		return registerRead(address & 0xFFF);
	}
	if (page == hw.at->palette || (system == SYSTEM_D && page > hw.at->palette && page < hw.at->palette + 4u)) {
		return address & 0x800 ? 0 : board.palette[address >> 1 & (COLORS - 1)];
	}
	if (page == hw.at->ports) {
		return portsRead(address);
	}
	if (system == SYSTEM_C && page == 0xC8) {
		return address & 0xFFE ? 0 : ms1SoundAnswer();
	}
	if (system == SYSTEM_D) {
		switch (address) {
		case 0xE0000: return (uint16_t) *hw.port[SWITCHES];
		case 0xF0000: return (uint16_t) *hw.port[SYSTEM];
		case 0xF8000: return ms1SoundVoices(nowTicks());
		default: return 0;
		}
	}
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const system = hw.machine->system;
	address &= hw.at->mask;
	unsigned const page = address >> 12, bank = address >> 16;
	if (bank >= hw.at->work && bank <= hw.at->workEnd) {
		board.work[address >> 1 & (WORK - 1)] = data;  // (the RAM looks at neither strobe: a byte, which is on both halves of the bus, fills a word)
	} else if (page == hw.at->registers) {
		registerWrite(address & 0xFFF, data, mask);
	} else if (page == hw.at->palette || (system == SYSTEM_D && page > hw.at->palette && page < hw.at->palette + 4u)) {
		if (!(address & 0x800)) {
			unsigned const at = address >> 1 & (COLORS - 1);
			changes(false);
			put(&board.palette[at], data, mask);
			hueSet(at);
		}
	} else if (page == hw.at->ports && !(address & 0xFFE)) {
		if (hw.machine->kind & (SIMULATED | GUARDED) || system == SYSTEM_D) {
			guardWrite(data, mask);
		}
	} else if (system == SYSTEM_C && address == 0xC8000) {
		soundSend(data);
	} else if (system == SYSTEM_D && address == 0xF8000 && mask & 0x00FF) {
		ms1SoundCommand(nowTicks(), (uint8_t) data);
	} else if (address >= 0x20000 && address < 0x30000 && jalGateWrite(&board.gate, hw.machine->array, address, data, mask)) {
		programMap();
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) processors[hw.machine->system] * arcCpuPercent / 100;
	if (hw.machine->kind & COPY && hw.machine->kind & OTHER_PORTS) {
		board.clock.hertz = board.clock.hertz * 3 / 4;  // (6 MHz, measured)
	}
	board.clock.base = board.mcuClock.base = hw.raster->hertz;
	board.mcuClock.hertz = processors[hw.machine->system];
	board.clock.rest %= board.clock.base, board.mcuClock.rest %= board.clock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.asks &= 0xFE, board.gate.answers &= hw.machine->array != JAL_PLAIN, board.stops = 0, board.late &= 1;
	arc68kLoaded(&board.cpu);
	if (hw.machine->kind & GUARDED) {
		tlcs90Loaded(&board.mcu);
	}
	askSet();
	programMap();
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

// The PROM as it is; two of its lines count. A copy has none, and gets the order that MAME has for it.
static void picksLoad(const struct ArcMemory* prom) {
	bool good = false;                  // (a copy without the PROM has a region of FFs for it)
	for (unsigned i = 0; prom && prom->size >= 0x200 && i < 0x200; i++) {
		good |= prom->data[i] != 0xFF;
	}
	for (unsigned code = 0; code < 16; code++) {
		for (unsigned i = 0; i < 32; i++) {
			bool const low = i & 1, body = i & 0x10;
			unsigned const usual = i & 8 ? 2 : body && !low ? BODY : i & 4 ? 1 : body ? BODY : 0;
			unsigned const first = i & 4 ? 1 : body ? BODY : 0;         // the first board's, which has no choice
			hw.pick[code][i] = (uint8_t) (hw.machine->system == SYSTEM_Z ? first : good ? prom->data[code * 32 + i] & 3 : usual);
		}
		// Where nothing is there the PROM has map 0 whatever the code. By MAME it is the lowest map of the code's order that is seen, and chimerab's first
		// pictures speak for that: map 0's color there is one that its program seems not to know of.
		for (unsigned maps = 7, top; good && maps; maps &= ~(1u << top)) {
			top = prom->data[code * 32 + maps * 2] & 3;
			if (top == BODY || !(maps >> top & 1)) {
				break;
			}
			hw.pick[code][0] = hw.pick[code][1] = (uint8_t) top;
		}
	}
}

static unsigned swapped(unsigned word, const uint8_t* order, unsigned bits) {
	unsigned out = 0;
	for (unsigned i = 0; i < bits; i++) {
		out = out << 1 | (word >> order[i] & 1);
	}
	return out;
}

static bool uncrossTiles(const char* tag, const uint8_t* data, const uint8_t* address) {
	struct ArcMemory* const rom = (struct ArcMemory*) arcMemory(tag);
	if (!rom || rom->size & 0xFFFF) {
		return false;
	}
	static uint8_t before[0x10000];
	for (uint32_t bank = 0; bank < rom->size; bank += 0x10000) {        // (the lines above A15 aren't crossed)
		for (uint32_t i = 0; i < 0x10000; i++) {
			before[i] = (uint8_t) swapped(rom->data[bank + i], data, 8);
		}
		for (uint32_t i = 0; i < 0x10000; i++) {
			rom->data[bank + i] = before[swapped(i, address, 16)];
		}
	}
	return true;
}

static bool romsPrepare(void) {
	static const struct { const char* name; uint8_t data[8], address[16]; } crossed[] = {
		{ "rodland_gfx", { 6, 4, 5, 3, 7, 2, 1, 0 }, { 15, 14, 10, 12, 11, 8, 9, 3, 7, 6, 5, 4, 13, 2, 1, 0 } },
		{ "jitsupro_gfx", { 4, 3, 5, 7, 6, 2, 1, 0 }, { 15, 14, 8, 12, 11, 3, 9, 13, 7, 6, 5, 4, 10, 2, 1, 0 } },
		{ "stdragon_gfx", { 3, 7, 5, 6, 4, 2, 1, 0 }, { 15, 14, 3, 12, 11, 13, 9, 10, 7, 6, 5, 4, 8, 2, 1, 0 } },
	};
	const char* const init = arcGame.set->init;
	for (size_t i = 0; i < sizeof(crossed) / sizeof(crossed[0]); i++) {
		if (!strcmp(init, crossed[i].name)) {
			return uncrossTiles("scroll1", crossed[i].data, crossed[i].address) && uncrossTiles("sprites", crossed[i].data, crossed[i].address);
		}
	}
	if (!strcmp(init, "lordofkbp")) {                                   // the copy's own trick: the upper half's odd bytes are inverted, more or less
		for (uint32_t i = 0x10000; i < 0x20000; i++) {
			hw.program[i] = (uint16_t) ((hw.program[i] & 0xFF00) | (((i & 1 ? 0x51 : 0xC7) - hw.program[i]) & 0xFF));
		}
	}
	return true;
}

static bool bodiesLoad(void) {
	const struct ArcMemory* const rom = arcMemory("sprites");
	if (!rom || rom->size < 128) {
		return false;
	}
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .count = rom->size / 128, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i & 7) * 4 + (i >> 3) * 512, l.y[i] = i * 32;
	}
	return arcTilesLoad(&hw.bodies, rom, &l);
}

static void unload(void) {
	arcTilesFree(&hw.bodies);
	for (unsigned l = 0; l < LAYERS; l++) {
		arcTilesFree(&hw.maps[l].tiles);
	}
	memset(&hw, 0, sizeof(hw));
}

static void busSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	const struct Places* const p = hw.at;
	bool const c = hw.machine->system == SYSTEM_C, d = hw.machine->system == SYSTEM_D;
	for (uint32_t at = 0; at < 1 << 24; at += p->mask + 1) {
		for (unsigned bank = p->work; bank <= p->workEnd; bank++) {
			arc68kMap(&bus, at + (bank << 16), at + (bank << 16) + 0xFFFF, board.work, d ? board.work : NULL);
		}
		arc68kMap(&bus, at + (p->objects << 12), at + (p->objects << 12) + 0x1FFF, board.objects, board.objects);
		if (hw.machine->system <= SYSTEM_A) {
			arc68kMap(&bus, at + 0x8E000, at + 0x8FFFF, board.objects, board.objects);
		}
		for (unsigned l = 0; l < LAYERS; l++) {
			for (uint32_t again = 0; p->maps[l] && again <= (c ? 0x4000 : 0); again += 0x4000) {
				uint32_t const start = at + (p->maps[l] << 12) + again;
				arc68kMap(&bus, start, start + 0x3FFF, board.maps[l].ram, board.maps[l].ram);
			}
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "SYSTEM", "P1", "P2", "DSW", "DSW1", "DSW2" };
	static const uint8_t codes[2][7] = { { 0x51, 0x52, 0x53, 0x54, 0x55, 0xFC, 0x06 }, { 0x56, 0x52, 0x53, 0x55, 0x54, 0xFA, 0x06 } };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	unsigned const system = hw.machine->system;
	bool const two = system == SYSTEM_Z || system == SYSTEM_D;
	hw.raster = &rasters[hw.machine->kind & COPY ? hw.machine->kind & OTHER_PORTS ? SYSTEM_Z : SYSTEM_A : system], hw.at = &places[system];
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	bool const real = !strncmp(arcGame.wiredAs->name, "hachoo", 6);         // (the one program that wants to know which voices play)
	if (!program || program->size < (system == SYSTEM_Z || system == SYSTEM_D ? PROGRAM : 2 * PROGRAM)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data, hw.programSize = program->size;
	arcWordsToHost(program->data, program->size);
	if (!strcmp(arcGame.set->init, "monkelf")) {                        // its priority PROM has half of the addresses and the other four bits
		struct ArcMemory* const prom = (struct ArcMemory*) arcMemory("proms");
		for (int i = 0x1FE; prom && prom->size >= 0x200 && i >= 0; i -= 2) {
			prom->data[i] = prom->data[i + 1] = prom->data[i / 2] >> 4;
		}
		hw.program[0x744 / 2] = 0x4E71;                                 // (a question to a port that nobody has an answer for)
	}
	if (hw.machine->array) {
		jalUncross(hw.machine->array, hw.program, hw.programSize);
	}
	if (!romsPrepare() || !bodiesLoad() || !jalMapLoad(&hw.maps[0], "scroll1", 1, 4) || !jalMapLoad(&hw.maps[1], "scroll2", hw.machine->kind & FOURFOLD ? 4 : 1, 4)
		|| (!two && !jalMapLoad(&hw.maps[2], "scroll3", 1, 4)) || !ms1SoundLoad((enum Ms1Voices) hw.machine->voices, hw.raster->hertz, !real)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	picksLoad(arcMemory("proms"));
	const struct ArcMemory* const mcu = arcMemory("iomcu");
	if (hw.machine->kind & GUARDED) {
		if (!mcu || mcu->size < MCU_ROM) {
			unload();
			snprintf(problem, size, "ROMs are missing");
			return false;
		}
		memset(&mcuBus, 0, sizeof(mcuBus));
		mcuBus.readOther = mcuRead, mcuBus.writeOther = mcuWrite, mcuBus.in = mcuPins, mcuBus.out = mcuDrive;
		tlcs90Map(&mcuBus, 0x0000, MCU_ROM - 1, mcu->data, NULL);
	}
	hw.codes = !strcmp(arcGame.set->init, "hayaosi1") ? codes[0] : !strcmp(arcGame.set->init, "chimeraba") ? codes[1] : NULL;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	busSet();
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) hw.raster->hertz / hw.raster->line / hw.raster->lines;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), (uint32_t) hw.at->work << 16 };
	arcWatched[0] = arcWork;
	for (unsigned l = 0; l < LAYERS; l++) {
		arcWatched[1 + l] = (struct ArcWork) { (uint8_t*) board.maps[l].ram, sizeof(board.maps[l].ram), 0 };
	}
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.objects, sizeof(board.objects), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
	board.guard = hw.machine->kind & SIMULATED ? 0x0006 : 0;
	memset(board.trails, 0xFF, sizeof(board.trails));
	for (unsigned l = 0; l < LAYERS; l++) {
		jalMapPower(&board.maps[l]);
	}
	clocksSet();
	programMap();
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
	ms1SoundPower();
	tlcs90Power(&board.mcu);
	arc68kPower(&board.cpu, &bus);
}

// The levels that are asked for when a line begins
static void lineAsks(unsigned line) {
	unsigned const system = hw.machine->system, kind = hw.machine->kind;
	if (kind & GUARDED && (line == TOP || line == BLANK)) {
		tlcs90Set(&board.mcu, TLCS90_INT1, line == TOP);  // (it looks at the ports when the picture begins)
	}
	if (kind & COPY) {
		if (line == BLANK || line == 0 || line == 128) {
			ask(line == BLANK ? 4 : line ? 1 : 2);
		}
	} else if (kind & ONE_ASK) {
		if (line == BLANK && board.work[0]) {
			ask(2);
		}
	} else if (system == SYSTEM_D) {
		if (line == BLANK) {
			ask(2);
		}
	} else if (line == BLANK || line == 80 + TOP || (line == TOP && !(kind & GUARDED))) {  // (a guard that is there asks itself)
		bool const later = system >= SYSTEM_B;
		ask(line == BLANK ? later ? 4 : 2 : line == TOP ? later ? 2 : 3 : 1);
	}
}

static void stopped(void) {              // the sound's side has to get there before it hears of it
	if (board.stops) {
		ms1SoundTo(arcTicks(&board.clock, board.cpu.clock));
		if (board.stops & RESET) {
			ms1SoundHold(board.screenHow & SILENCE);
		}
		if (board.stops & WORD) {
			ms1SoundSend(board.sent, hw.machine->system == SYSTEM_C ? 2 : 4);
		}
		board.stops = 0;
	}
}

static void runTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.clock, ticks);
	while (board.cpu.clock < until) {
		arc68kRun(&board.cpu, &bus, until);
		stopped();
	}
	ms1SoundTo(ticks);
	if (hw.machine->kind & GUARDED) {
		mcuTo(ticks);
	}
}

static void guardedLine(uint64_t start) {
	unsigned const sound = hw.machine->system == SYSTEM_C ? GUARDED_SLICES / SLICES : GUARDED_SLICES;  // (system B's 68000 hears nothing of it)
	ahead.line = start;
	guardAhead();
	for (unsigned at = 0; at < GUARDED_SLICES; at = ahead.to) {
		ahead.to = at + 1;
		while (ahead.on && ahead.to % sound && !(ahead.asks >> ahead.to & 1)) {
			ahead.to++;
		}
		int64_t until;
		while (board.cpu.clock < (until = arcCycles(&board.clock, sliceEnd(ahead.to)))) {
			arc68kRun(&board.cpu, &bus, until);
			stopped();
		}
		if (ahead.to % sound == 0) {
			ms1SoundTo(sliceEnd(ahead.to));
		}
		if (!ahead.on) {
			mcuTo(sliceEnd(ahead.to));
		} else {
			if (ahead.asks >> ahead.to & 1) {
				ask(2);
			}
			ahead.done = ahead.to;
		}
	}
	ahead.on = false;
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const length = (uint32_t) hw.raster->line * hw.raster->lines;
	unsigned const slices = hw.machine->kind & GUARDED ? GUARDED_SLICES : SLICES;
	clocksSet();
	drawn = 0;
	for (unsigned n = 0; n < hw.raster->lines; n++) {
		unsigned const line = (BLANK + n) % hw.raster->lines;
		if (!board.late || n) {
			lineAsks(line);
		}
		if (hw.machine->kind & GUARDED && !arcMameLike) {
			guardedLine((uint64_t) n * hw.raster->line);
			continue;
		}
		for (unsigned i = 1; i <= slices; i++) {
			runTo((uint64_t) n * hw.raster->line + i * hw.raster->line / slices);
		}
	}
	board.late = 0;
	drawTo(HEIGHT);
	if (arcMameLike) {
		paint(0, HEIGHT);
	}
	memcpy(board.laterObjects[1], board.laterObjects[0], sizeof(board.objects));
	memcpy(board.laterObjects[0], board.objects, sizeof(board.objects));
	memcpy(board.laterBodies[1], board.laterBodies[0], sizeof(board.laterBodies[0]));
	memcpy(board.laterBodies[0], board.work + BODIES_AT, sizeof(board.laterBodies[0]));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
	if (hw.machine->kind & GUARDED) {
		tlcs90Frame(&board.mcu, arcClockFrame(&board.mcuClock, length));
	}
	ms1SoundFrame(length);
}

static void mode(void) {
}

const struct ArcBoard megasys1Board = { "Jaleco's Mega System 1", load, unload, power, frame, mode };
