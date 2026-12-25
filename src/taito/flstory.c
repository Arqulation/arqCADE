/* Copyright (c) Nicola Salmoria, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/flstory.cpp and taito/nycaptor.cpp (BSD-3-Clause). */

// Taito's boards of 1984 to 1986 with one map of characters, each column of it scrolled by itself, and 32 sprites made of four characters
// each. A character's sixteen colors are in two halves, one of which can be in front of the sprites. Later ones have a second Z80 beside
// the first, with the same RAM and picture, and a gun. A 68705 guards most of them, and the sound is that of tones.h.

#include "flstory.h"
#include "tones.h"
#include "../taitoguard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINES_ALL = 262, TICKS_FRAME = LINES_ALL * 510 * 3,
	TICKS_FRAME_MAME = BASE_HERTZ / 60,  // (its authors' guess for those with a gun)
	WIDTH = 256, TOP = 16, HEIGHT = 224, COLUMNS = 32, SPRITES = 32,
	RAM = 0x2000, VIDEO = 0x1000, OBJECTS = 0x100, SCROLL = 0xA0, COLORS = 0x200, BANK = 0x4000, DOTS = 64,
};
enum Port { SWITCH_A, SWITCH_B, SWITCH_C, SYSTEM, P1, P1_MORE, P2, P2_MORE, GUN_X, GUN_Y, PORTS };
struct Machine {
	const char* name;
	uint32_t hertz;    // its first Z80's
	bool guard;        // it has the 68705
	enum { SPLIT, WHOLE, SPLIT_LOW, SPOTS } look;  // what its characters and sprites can do; those with SPOTS have two Z80s
	double psg, dac;   // MAME's authors' balance
};
static const struct Machine machines[] = {
	{ "flstory", 5366500, true, SPLIT, 0.1, 0.1 },
	{ "onna34ro_mcu", 5366500, true, SPLIT, 0.1, 0.1 },
	{ "onna34ro", 5366500, false, SPLIT, 0.1, 0.1 },
	{ "victnine", 4000000, true, WHOLE, 0.5, 0.1 },
	{ "rumba", 4000000, true, SPLIT_LOW, 0.1, 0.1 },
	{ "nycaptor", 4000000, true, SPOTS, 0.15, 0.25 },
	{ "cyclshtg", 4000000, false, SPOTS, 0.15, 0.25 },
	{ "bronx", 4000000, false, SPOTS, 0.15, 0.25 },
};

static struct {
	struct ArcZ80 first, second;
	struct ArcClock firstClock, secondClock, guardClock;
	struct Tones sound;
	struct TaitoGuard guard;
	uint8_t ram[RAM], video[VIDEO];
	uint8_t objects[OBJECTS];     // the sprites, their order, and how far each column is scrolled
	uint8_t colors[2][COLORS];    // green and red, and blue
	uint32_t random;
	uint8_t control, bank;        // the picture's register, and the program's
	uint8_t turned, tiles, half;  // the picture is upside down; which characters; and which half of the colors the program has before it
	uint8_t halted, stopped;      // the second Z80 is, by one of its lines or the other
	uint8_t late;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint8_t* program;
	const uint8_t* more;          // what the second Z80 reads through its ports
	size_t moreSize;
	uint8_t* dots;                // the characters', a byte each
	unsigned characters, banks;
	bool guess;                   // chance answers where nothing is known to
	bool stops;                   // the program can hold the second Z80 in reset
	bool upright;                 // the monitor stands on its side, and the gun's line comes the other way round
} hw;
static struct ArcZ80Bus firstBus, secondBus;
static struct TaitoGuardWiring wiring;
static struct TonesWiring tones;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint8_t chance(void) {  // (MAME's, so that comparisons with it stay in step)
	board.random = 1664525 * board.random + 1013904223;
	return (uint8_t) (board.random >> 16);
}

static uint64_t firstTicks(void) {
	return arcTicks(&board.firstClock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	if (hw.machine->guard) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

// --- What both Z80s have ---

static void colorsSet(void) {
	for (unsigned i = 0; i < 2; i++) {
		uint8_t* const part = board.colors[i] + board.half * 0x100;
		arcZ80Map(&firstBus, (uint16_t) (0xDD00 + i * 0x100), (uint16_t) (0xDDFF + i * 0x100), part, part);
		arcZ80Map(&secondBus, (uint16_t) (0xDD00 + i * 0x100), (uint16_t) (0xDDFF + i * 0x100), part, part);
	}
}

static void control(uint8_t data) {
	board.control = data;
	switch (hw.machine->look) {
	case SPLIT:
		board.turned = !(data & 1), board.tiles = data >> 4 & 1;
		break;
	case SPOTS:
		board.tiles = data >> 3 & 3;
		break;
	default:
		board.turned = data & 4 ? data & 1 : board.turned;
	}
	board.half = data >> 5 & 1;
	colorsSet();
}

// --- The first Z80 ---

static void bankSet(void) {
	unsigned const n = hw.banks == 2 ? board.bank >> 3 & 1 : board.bank >> 2 & 3;
	arcZ80Map(&firstBus, 0x8000, 0xBFFF, hw.program + 0x10000 + n % hw.banks * BANK, NULL);
}

static uint8_t guardFlags(void) {
	guardTo(firstTicks());
	return (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0));
}

static uint8_t readOther(uint16_t at) {
	const struct Machine* const m = hw.machine;
	bool const two = m->look == SPOTS, more = m->look == WHOLE || m->look == SPLIT_LOW;
	if (at >> 8 == 0xDC) {
		return at < 0xDCC0 || m->look == SPLIT ? board.objects[at & 0xFF] : at == 0xDCE0 && more ? board.control : 0;
	}
	switch (at) {
	case 0xD000:
		guardTo(firstTicks());
		return m->guard ? taitoGuardRead() : two ? 7 : 0;
	case 0xD002: return two ? board.bank : 0;
	case 0xD400:
		tonesTo(firstTicks());
		return tonesRead();
	case 0xD401:
		tonesTo(firstTicks());
		return !two ? (uint8_t) ((board.sound.toFull ? 0 : 1) | (board.sound.fromFull ? 2 : 0)) : hw.guess ? chance() : 0;
	case 0xD800: return input(SWITCH_A);
	case 0xD801: return input(SWITCH_B);
	case 0xD802: return input(SWITCH_C);
	case 0xD803: return input(SYSTEM);
	case 0xD804: return input(P1);
	case 0xD805: return !m->guard ? two ? 0xFF : 0 : two ? guardFlags() & 2 : (uint8_t) (guardFlags() | (m->look == WHOLE ? input(P1_MORE) & 0xFC : 0));
	case 0xD806:
		if (!two) {
			return input(P2);
		}
		tonesTo(firstTicks());
		return (uint8_t) ((board.sound.toFull ? 1 : 0) | (board.sound.fromFull ? 2 : 0));
	case 0xD807: return more ? input(P2_MORE) : !two ? 0 : m->guard ? guardFlags() & 1 : 0xFF;
	case 0xDF03: return two ? board.control : 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	const struct Machine* const m = hw.machine;
	bool const two = m->look == SPOTS, more = m->look == WHOLE || m->look == SPLIT_LOW;
	if (at >> 8 == 0xDC && (at < 0xDCC0 || m->look == SPLIT)) {
		board.objects[at & 0xFF] = data;
		return;
	}
	switch (at) {
	case 0xD000:
		if (m->guard) {
			guardTo(firstTicks());
			taitoGuardWrite(data);
		}
		break;
	case 0xD001: case 0xD002:
		if (!two) {
			break;
		}
		secondTo(firstTicks());
		if (at & 1) {
			board.halted = data != 0;
		} else {
			board.bank = data;
			bankSet();
			bool const stop = hw.stops && !(data & 2);
			if (board.stopped && !stop) {
				arcZ80Reset(&board.second);
			}
			board.stopped = stop;
		}
		board.second.held = board.halted || board.stopped;
		break;
	case 0xD400:
		tonesTo(firstTicks());
		tonesWrite(data);
		break;
	case 0xD403:
		tonesTo(firstTicks());
		tonesHold(data & 1);
		break;
	case 0xDCE0: case 0xDF03:
		if (more == (at == 0xDCE0)) {
			control(data);
		}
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

static void firstAcknowledge(void) {
	board.first.irq = 0;
}

// --- The second ---

static uint8_t secondRead(uint16_t at) {
	switch (at) {
	case 0xD800: case 0xD801: case 0xD802: case 0xD803: case 0xD804: return input(SWITCH_A + (at & 7));
	case 0xD805: return hw.guess ? chance() : 0;
	case 0xD807: return hw.guess ? 0xFF : 0;
	case 0xDF00: return (uint8_t) ((input(GUN_X) + 0x27) | 1);
	case 0xDF01: return (uint8_t) ((hw.upright ? 255 - input(GUN_Y) : input(GUN_Y)) - 8);
	case 0xDF02: return 1;
	case 0xDF03: return board.control;
	default: return at >= 0xDC00 && at < 0xDCC0 ? board.objects[at & 0xFF] : 0;
	}
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at >= 0xDC00 && at < 0xDCC0) {
		board.objects[at & 0xFF] = data;
	} else if (at == 0xDF03 && hw.guess) {
		control(data);
	}
}

static uint8_t secondIn(uint16_t port) {
	return port < hw.moreSize ? hw.more[port] : 0;
}

static void secondAcknowledge(void) {
	board.second.irq = 0;
}

// --- The picture ---

// What is over what: ranks, from the back. A character has two, for the half of its colors that is behind and the one in front; and it is
// in one of up to four groups by its attributes.
enum { BACK = 0, FRONT = 4, SPRITES_OF = 8, KINDS = 16, TAKEN = 0xFF };
static uint16_t picture[HEIGHT][WIDTH];
static uint8_t over[HEIGHT][WIDTH];

static unsigned spot(void) {  // which of a game's scenes it is, as its program keeps it for itself
	return hw.upright || !board.ram[0x299] ? 0 : board.ram[0x298];
}

static void characters(const uint8_t* ranks) {
	static const uint16_t halves[2][4] = { { 0xC000, 0x7FFF, 0, 0 }, { 0x07FF, 0x01FF, 0x0003, 0x000F } };  // (the colors in front)
	enum { SCENES = 4 };
	const struct Machine* const m = hw.machine;
	bool const two = m->look == SPOTS;
	unsigned const scene = two ? spot() : 0;
	for (unsigned column = 0; column < COLUMNS; column++) {
		unsigned const from = board.turned ? COLUMNS - 1 - column : column;
		uint8_t const scroll = board.objects[SCROLL + from];
		for (unsigned y = 0; y < HEIGHT; y++) {
			unsigned const row = ((board.turned ? 255 - (TOP + y) : TOP + y) + scroll) & 255;
			const uint8_t* const map = board.video + ((row >> 3) * COLUMNS + from) * 2;
			unsigned const look = map[1];
			unsigned code = map[0], color = look & 15, kind = 0, half = 0;
			bool flipX = board.turned, flipY = false;
			switch (m->look) {
			case SPLIT:
				flipX ^= look >> 3 & 1, flipY = look >> 4 & 1;
				// fallthrough
			case SPLIT_LOW:
				code |= (look & 0xC0) << 2 | 0x400 | board.tiles * 0x800u;
				kind = half = look >> 5 & 1;
				break;
			case WHOLE:
				code |= (look & 0x38) << 5, color &= 7;
				flipX ^= look >> 6 & 1, flipY = look >> 7;
				break;
			case SPOTS:
				code |= (look & 0xC0) << 2 | board.tiles * 0x400u;
				kind = look >> 4 & 3;
				half = scene == 1 && kind == 2 ? 3 : (scene == 3 && color == 8) || (scene == 1 && color == 12) ? 2 : !scene && color == 6 ? 1 : 0;
			}
			const uint8_t* const dots = hw.dots + (code % hw.characters) * DOTS + (flipY ? 7 - (row & 7) : row & 7) * 8;
			unsigned const front = halves[two][half];
			uint8_t const ranked[2] = { ranks[BACK + kind], ranks[FRONT + kind] };
			for (unsigned x = 0; x < 8; x++) {
				unsigned const dot = dots[flipX ? 7 - x : x];
				picture[y][column * 8 + x] = (uint16_t) (color << 4 | dot);
				over[y][column * 8 + x] = ranked[front >> dot & 1];
			}
		}
	}
}

// Where they are kept is by the list, and the last of it is in front. keeps: a sprite's dot keeps those behind it out even where a character
// covers it (rank: from which on they do); if not, each is drawn at its rank's turn.
static void sprite(const uint8_t* s, unsigned code, int x, int y, uint8_t rank, bool keeps) {
	bool const flipX = (s[1] >> 6 & 1) ^ board.turned, flipY = (s[1] >> 7) ^ board.turned;
	unsigned const color = COLORS / 2 | (s[1] & 15u) << 4;
	const uint8_t* const from = hw.dots + (code * 4 % hw.characters) * DOTS;
	for (int j = y < TOP ? TOP - y : 0; j < 16 && y + j < TOP + HEIGHT; j++) {
		int const line = flipY ? 15 - j : j;
		const uint8_t* const dots = from + ((line >> 3) * 2 * 8 + (line & 7)) * 8;
		uint16_t* const to = picture[y + j - TOP];
		uint8_t* const mark = over[y + j - TOP];
		for (int i = 0; i < 16; i++) {
			int const n = flipX ? 15 - i : i, at = (x + i) & 255;
			unsigned const dot = dots[(n >> 3) * DOTS + (n & 7)];
			if (dot == 15 || mark[at] == TAKEN || (mark[at] > rank && !keeps)) {
				continue;
			}
			to[at] = mark[at] <= rank ? (uint16_t) (color | dot) : to[at];
			mark[at] = keeps ? TAKEN : rank;
		}
	}
}

static void show(void) {
	// From the back to the front, by scene
	if (arcPictureSkipped) {
		return;
	}
	static const uint8_t orders[4][13] = {
		{ BACK + 3, SPRITES_OF + 6, FRONT + 3, BACK + 2, FRONT + 2, BACK + 1, SPRITES_OF + 3, FRONT + 1, SPRITES_OF + 0, SPRITES_OF + 2, BACK + 0, SPRITES_OF + 1, FRONT + 0 },
		{ BACK + 3, FRONT + 3, SPRITES_OF + 3, SPRITES_OF + 2, BACK + 2, BACK + 1, SPRITES_OF + 1, FRONT + 1, FRONT + 2, SPRITES_OF + 0, BACK + 0, FRONT + 0, KINDS },
		{ BACK + 3, FRONT + 3, BACK + 1, SPRITES_OF + 1, FRONT + 1, BACK + 2, FRONT + 2, SPRITES_OF + 0, BACK + 0, FRONT + 0, KINDS, KINDS, KINDS },
		{ BACK + 1, SPRITES_OF + 1, FRONT + 1, SPRITES_OF + 0, BACK + 0, FRONT + 0, KINDS, KINDS, KINDS, KINDS, KINDS, KINDS, KINDS },
	};
	const struct Machine* const m = hw.machine;
	bool const two = m->look == SPOTS;
	uint8_t ranks[KINDS + 1] = { 0 };
	if (two) {
		for (unsigned i = 0; i < 13; i++) {
			ranks[orders[spot() & 3][i]] = (uint8_t) (i + 1);
		}
	} else if (m->look != WHOLE) {
		ranks[FRONT + 0] = m->look == SPLIT, ranks[FRONT + 1] = 2;
	}
	characters(ranks);
	for (unsigned i = 0; i < SPRITES; i++) {
		unsigned const place = two ? i : SPRITES - 1 - i;
		uint8_t const which = board.objects[SCROLL - 1 - place];
		const uint8_t* const s = board.objects + (which & 31) * 4;
		if (two) {
			uint8_t const rank = ranks[SPRITES_OF + (which >> 5)];
			if (rank) {
				sprite(s, s[2] | (s[1] & 0x10u) << 4, s[3], 240 - s[0], rank, false);
			}
		} else {
			int const off = m->look == SPLIT ? -1 : 1;
			unsigned const code = m->look == SPLIT ? s[2] | (s[1] & 0x30u) << 4 : s[2] | (s[1] & 0x20u) << 3;
			int const x = board.turned ? 240 - s[3] + (off > 0) : s[3], y = board.turned ? s[0] + off : 240 - s[0] + off;
			sprite(s, code, x, y, m->look == SPLIT && !(which & 0x80) ? 0 : 1, true);
		}
	}

	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const low = board.colors[0][i], high = board.colors[1][i];
		colors[i] = (low & 15u) * 0x110000 | (low >> 4) * 0x1100u | (high & 15u) * 0x11;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = colors[picture[y][x]];
		}
	}
}

// --- The board ---

static uint32_t ticksFrame(void) {
	return arcMameLike && hw.machine->look == SPOTS ? TICKS_FRAME_MAME : TICKS_FRAME;
}

static void clocksSet(void) {
	arcClockSet(&board.firstClock, hw.machine->hertz, BASE_HERTZ);
	arcClockSet(&board.secondClock, 4000000, BASE_HERTZ);
	arcClockSet(&board.guardClock, hw.machine->look == SPOTS ? 2000000 / 4 : 3072000 / 4, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[3] = { board.firstClock.rest, board.secondClock.rest, board.guardClock.rest };
	clocksSet();
	board.firstClock.rest = rests[0] % BASE_HERTZ, board.secondClock.rest = rests[1] % BASE_HERTZ, board.guardClock.rest = rests[2] % BASE_HERTZ;
	arcZ80Loaded(&board.first);
	arcZ80Loaded(&board.second);
	tonesLoaded();
	if (hw.machine->guard) {
		taitoGuardLoaded();
	}
	board.turned &= 1, board.tiles &= 3, board.half &= 1, board.halted &= 1, board.stopped &= 1, board.late &= 1;
	board.first.held = 0, board.second.held = board.halted || board.stopped;
	if (hw.banks) {
		bankSet();
	}
	colorsSet();
}

static bool characterDots(const struct ArcMemory* tiles) {  // four bits a dot, in two halves with two bits each
	size_t const half = tiles->size / 2;
	hw.characters = (unsigned) (half / 16);
	hw.dots = malloc((size_t) hw.characters * DOTS);
	if (!hw.dots) {
		return false;
	}
	for (size_t i = 0; i < half; i++) {
		uint8_t* const to = hw.dots + (i >> 1) * 8 + (i & 1) * 4;
		unsigned const low = tiles->data[i], high = tiles->data[half + i];
		for (unsigned x = 0; x < 4; x++) {
			to[x] = (uint8_t) ((high >> (4 + x) & 1) << 3 | (high >> x & 1) << 2 | (low >> (4 + x) & 1) << 1 | (low >> x & 1));
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	static const struct TonesWiring one = {
		.places = {
			{ 0xC800, 2, TONES_PSG, 0 }, { 0xCA00, 14, TONES_OKI, 0 }, { 0xCC00, 1, TONES_FIRST, 0 }, { 0xCE00, 1, TONES_SECOND, 0 },
			{ 0xD800, 1, TONES_LATCH, 0 }, { 0xDA00, 1, TONES_NMI_ON, 1 }, { 0xDC00, 1, TONES_NMI_OFF, 0 }, { 0xDE00, 1, TONES_DAC, 0 },
		},
		.programEnd = 0xBFFF, .ram = 0xC000, .psgs = 1, .yamaha = true, .portLoud = true, .every = 32768,
	}, pair = {
		.places = {
			{ 0xC800, 2, TONES_PSG, 0 }, { 0xC802, 2, TONES_PSG, 1 }, { 0xC900, 14, TONES_OKI, 0 },
			{ 0xD000, 1, TONES_LATCH, 0 }, { 0xD200, 1, TONES_NMI_ON, 0 }, { 0xD400, 1, TONES_NMI_OFF, 0 }, { 0xD600, 1, TONES_DAC, 0 },
		},
		.programEnd = 0xBFFF, .ram = 0xC000, .psgs = 2, .every = 32768,
	};
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const two = m && m->look == SPOTS;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const tiles = arcMemory(two ? "gfx" : "tiles");
	const struct ArcMemory *const guard = m && m->guard ? arcMemory("bmcu:mcu") : NULL, *const second = two ? arcMemory("sub") : NULL;
	if (!m || !program || program->size < (two ? 0x10000u + 2 * BANK : 0xC000u) || !sound || sound->size < 0x10000 || !tiles || tiles->size < 0x8000
			|| (m->guard && (!guard || guard->size < 0x800)) || (two && (!second || second->size < 0xC000))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	static const char* const tags[2][PORTS] = {
		{ "SWA", "SWB", "SWC", "SYSTEM", "P1", "EXTRA_P1", "P2", "EXTRA_P2", "", "" },
		{ "DSWA", "DSWB", "DSWC", "IN0", "IN1", "", "", "", "LIGHTX", "LIGHTY" },
	};
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[two][i]);
	}
	hw.program = program->data, hw.banks = two ? (unsigned) ((program->size - 0x10000) / BANK) : 0;
	hw.banks = hw.banks > 4 ? 4 : hw.banks;
	if (!strcmp(set->init, "bronx") || !strcmp(set->init, "colt")) {  // (their makers turned the bits round)
		for (size_t i = 0; i < program->size; i++) {
			uint8_t v = program->data[i];
			v = (uint8_t) (v >> 4 | v << 4), v = (uint8_t) ((v & 0xCC) >> 2 | (v & 0x33) << 2);
			program->data[i] = (uint8_t) ((v & 0xAA) >> 1 | (v & 0x55) << 1);
		}
	}
	hw.guess = two && !strcmp(m->name, "bronx");
	hw.stops = two && !strcmp(set->init, "colt");
	hw.upright = two && !m->guard && !hw.stops;
	if (!characterDots(tiles)) {
		snprintf(problem, size, "Out of memory");
		return false;
	}

	memset(&firstBus, 0, sizeof(firstBus));
	firstBus.readOther = readOther, firstBus.writeOther = writeOther, firstBus.in = nothingIn, firstBus.out = nothingOut, firstBus.acknowledge = firstAcknowledge;
	arcZ80Map(&firstBus, 0x0000, two ? 0x7FFF : 0xBFFF, program->data, NULL);
	arcZ80Map(&firstBus, 0xC000, 0xC7FF, board.video, board.video);
	if (!two) {
		arcZ80Map(&firstBus, 0xC800, 0xCFFF, board.video, board.video);
		for (unsigned at = 0xE000; at < 0x10000; at += 0x800) {
			arcZ80Map(&firstBus, (uint16_t) at, (uint16_t) (at + 0x7FF), board.ram, board.ram);
		}
	} else {
		arcZ80Map(&firstBus, 0xE000, 0xFFFF, board.ram, board.ram);
	}
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = secondRead, secondBus.writeOther = secondWrite, secondBus.in = secondIn, secondBus.out = nothingOut, secondBus.acknowledge = secondAcknowledge;
	if (two) {
		const struct ArcMemory* const more = arcMemory("user1");
		hw.more = more ? more->data : NULL, hw.moreSize = more && !m->guard ? more->size < 0x8000 ? more->size : 0x8000 : 0;
		arcZ80Map(&secondBus, 0x0000, !strcmp(m->name, "cyclshtg") ? 0xBFFF : 0x7FFF, second->data, NULL);
		arcZ80Map(&secondBus, 0xC000, 0xC7FF, board.video, board.video);
		arcZ80Map(&secondBus, 0xE000, 0xFFFF, board.ram, board.ram);
		if (!m->guard) {
			arcZ80Map(&firstBus, 0xC800, 0xCFFF, board.video + 0x800, board.video + 0x800);
			arcZ80Map(&secondBus, 0xC800, 0xCFFF, board.video + 0x800, board.video + 0x800);
		}
	}
	if (m->guard) {
		wiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &wiring);
	}
	tones = two ? pair : one;
	tones.psgLoud = m->psg, tones.dacLoud = m->dac;
	tonesWire(&board.sound, &tones, sound->data, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / ticksFrame();
	arcOutput.soundRate = TONES_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.objects, SCROLL + COLUMNS, 0xDC00 };
	arcWatched[3] = (struct ArcWork) { board.colors[0], sizeof(board.colors), 0xDD00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.dots);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.first);
	arcZ80Power(&board.second);
	board.random = 0x9D14ABD7;
	tonesPower();
	if (hw.machine->guard) {
		taitoGuardPower();
	}
	board.tiles = hw.machine->look != SPOTS;  // (one of them never says which, for its tests)
	if (hw.banks) {
		bankSet();
	}
	colorsSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const all = ticksFrame();
	bool const two = hw.machine->look == SPOTS;
	if (!board.late) {
		board.first.irq = 1;
		board.second.irq |= two && !board.second.held;
	}
	board.late = 0;
	board.first.vector = board.second.vector = 0xFF;
	if (two) {  // (the two share their RAM)
		for (unsigned n = 1; n <= LINES_ALL; n++) {
			uint64_t const end = (uint64_t) all * n / LINES_ALL;
			arcZ80Run(&board.first, &firstBus, arcCycles(&board.firstClock, end));
			secondTo(end);
		}
	} else {
		arcZ80Run(&board.first, &firstBus, arcCycles(&board.firstClock, all));
	}
	guardTo(all);
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, tonesFrame(all, sums));
	show();
	arcZ80Frame(&board.first, arcClockFrame(&board.firstClock, all));
	int64_t const second = arcClockFrame(&board.secondClock, all), guard = arcClockFrame(&board.guardClock, all);
	if (two) {
		arcZ80Frame(&board.second, second);
	}
	if (hw.machine->guard) {
		board.guard.cpu.clock -= guard;
	}
}

static void mode(void) {
}

const struct ArcBoard flstoryBoard = { "Taito's boards of 1984 to 1986 with a map of columns", load, unload, power, frame, mode };
