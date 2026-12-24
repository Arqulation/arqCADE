/* Copyright (c) Mirko Buffoni, Paul Leaman, Couriersud, Nicola Salmoria, Richard Davies
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/vulgus.cpp, capcom/higemaru.cpp, capcom/1942.cpp, capcom/1942_v.cpp, capcom/nl_1942.cpp, capcom/commando.cpp,
 * capcom/exedexes.cpp, capcom/gunsmoke.cpp, capcom/1943.cpp and capcom/1943_v.cpp (BSD-3-Clause). */

// Capcom's boards of 1984 to 1987 with a Z80 and PROMs for their colors: a map of characters in front, objects of 16 dots, and behind
// them one or two maps that scroll, in RAM on the older ones and in ROMs of their own on the later. All but the last two say in a PROM
// at which lines the two Z80s are interrupted. One has an 8751 that the program asks questions.

#include "vulgus.h"
#include "capsound.h"
#include "../cpu8051.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, LINE = 4 * 384, LINES = 262, TICKS_FRAME = LINES * LINE,
	WIDTH = 256, TOP = 16, HEIGHT = 224, END = TOP + HEIGHT,  // the blank starts with line END, and so does a frame
	SOUND_HERTZ = 3000000, CHIP_HERTZ = 1500000, GUARD_HERTZ = 3000000,
	RAM = 0x2000, TEXT = 0x800, MAP = 0x800, OBJECTS = 0x200, SHOWN = 0x1000, COLORS = 0x400, SCROLLS = 6, BANK = 0x4000,
	PORTS = 5,
};
enum Kind { VULGUS, ITISA, C1942, TECFRI, HIGEMARU, COMMANDO, EXEDEXES, GUNSMOKE, C1943 };
enum Layer { FRONT, BACK, FAR, OBJECT, LAYERS };             // the characters, the map that most have, the one behind it, and the objects
// Color numbers are below 0x400. On the way there, a dot of the picture can also be one of the nearer map's, or taken by an object; and an object's one
// that the nearer map covers.
enum { BLACK = 0x3FF, NEAR = 0x400, TAKEN = 0x800, SHADES = 0x1000, UNDER = 0x1000, PENS = 128 };

struct Machine {
	const char* name;
	enum Kind kind;
	bool guarded;
	uint32_t hertz;
	uint8_t flip, hold, shown;                               // the bits of its control register: the picture turned, the sound's Z80 held, the characters shown
	uint8_t codes, shift, colors, turns;                     // a character's look: more bits of its number and where they belong, its color, and from which bit on it is turned
	uint8_t open;                                            // what reads where nothing answers
	const char* regions[LAYERS];
	const char* ports[PORTS];                                // from C000 on
	void (*write)(uint16_t at, uint8_t data);
	void (*picture)(void);
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct CapSound sound;
	struct Arc8051 guard;
	uint8_t ram[RAM], text[TEXT], map[MAP];
	uint8_t objects[OBJECTS];                                // the list that the program writes, where it isn't in the RAM
	uint8_t shown[SHOWN];                                    // and what the last copy of one in the RAM had
	uint8_t colors[COLORS];
	uint8_t scroll[SCROLLS];
	uint8_t control, layers, shades, bank;                   // what is on; which colors the map behind has; the program's bank
	uint8_t toGuard, toIt[2], fromIt[2], fromSound;          // bytes for the 8751 and from it: what its ports hold, and what they held when it last said so
	uint8_t pins, late;
} board;
struct Event {                                                   // what comes with a line's start
	uint32_t at;
	uint8_t vector, sound;                                   // the first Z80's interrupt, or 0; and the second's
};
static struct {
	const struct Machine* machine;
	const uint8_t *program, *maps, *behind;                  // behind: which objects' colors go under the nearer map
	uint8_t* opcodes;
	uint32_t programSize, mapsSize;
	const uint32_t* port[PORTS];
	uint32_t blank;                                          // the bit of the first that is the picture's blank
	struct ArcTiles tiles[LAYERS];
	struct Event events[LINES];
	unsigned count, banks;
	uint16_t pens[LAYERS][PENS][16];
	uint32_t shades[SHADES];
} hw;
static struct ArcZ80Bus bus;
static struct Arc8051Bus guardBus;
static struct CapSoundWiring wiring;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static bool turned(void) {
	return board.control & hw.machine->flip;
}

// --- The 8751 ---

static void guardTo(uint64_t ticks) {
	if (hw.machine->guarded) {
		uint64_t const blank = (LINES - HEIGHT) * LINE;
		if (board.guard.int1 && ticks >= blank) {        // (that pin is the picture's blank)
			arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, blank));
			board.guard.int1 = 0;
		}
		arc8051Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
	}
}

static uint8_t guardIn(unsigned port) {
	switch (port) {
	case 0: return board.toGuard;
	case 1: return (uint8_t) ((arcTicks(&board.guardClock, board.guard.clock) / LINE + END) % LINES);
	case 2: return board.fromSound;
	default: return 0xFF;
	}
}

static void guardOut(unsigned port, uint8_t data) {
	if (port == 0) {
		board.toIt[0] = data;
	} else if (port == 2) {
		board.toIt[1] = data;
	} else if (port == 3) {
		if (board.pins & ~data & 0x40) {
			memcpy(board.fromIt, board.toIt, sizeof(board.fromIt));
		}
		board.pins = data;
	}
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0xD800 && hw.machine->guarded) {
		guardTo(capSoundNow());
		return board.fromIt[1];
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0xD800 && hw.machine->guarded) {
		guardTo(capSoundNow());
		board.fromSound = data;
	}
}

static void allTo(uint64_t ticks) {
	capSoundTo(ticks);
	guardTo(ticks);
}

// --- The first Z80 ---

static void bankSet(void) {
	if (hw.banks) {
		arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + hw.programSize - (hw.banks - board.bank) * BANK, NULL);
	}
}

static void controlWrite(uint8_t data) {
	const struct Machine* const m = hw.machine;
	board.control = data;
	if (m->hold) {
		capSoundTo(nowTicks());
		capSoundHold(data & m->hold);
	}
	if (m->kind == GUNSMOKE || m->kind == C1943) {
		board.bank = data >> 2 & (hw.banks - 1);
		bankSet();
	} else if (m->kind == EXEDEXES) {
		arcCoinLocks(3, data >> 2 & 3);
	}
}

static void objectsCopy(void) {
	if (hw.machine->kind == COMMANDO) {
		memcpy(board.shown, board.ram + 0x1E00, 0x180);
	} else {
		memcpy(board.shown, board.ram + 0x1000, SHOWN);
	}
}

static uint8_t readOther(uint16_t at) {
	const struct Machine* const m = hw.machine;
	if (at >= 0xC000 && at < 0xC000 + PORTS) {
		bool const blank = at == 0xC000 && nowTicks() < (LINES - HEIGHT) * LINE;
		return m->kind == TECFRI ? 0 : (uint8_t) (*hw.port[at & 7] | (blank ? hw.blank : 0));
	}
	switch (m->kind) {
	case TECFRI:
		return at >= 0xF700 && at < 0xF700 + PORTS ? (uint8_t) *hw.port[at & 7] : 0;
	case VULGUS: case ITISA:
		return (at & 0xFEFE) == 0xC802 ? board.scroll[(at >> 7 & 2) | (at & 1)] : m->open;
	case GUNSMOKE:
		return at >= 0xD800 && at < 0xD803 ? board.scroll[at & 7] : at == 0xC4C9 ? 0xFF : 0;  // (the last: nothing is there, and the program jumps to it if it is 0)
	case C1943:
		if (at == 0xC007 && m->guarded) {
			allTo(nowTicks());
			return board.fromIt[0];
		}
		return at >= 0xD800 && at < 0xD805 ? board.scroll[at & 7] : 0;
	default:
		return m->open;
	}
}

static void soundLatch(unsigned n, uint8_t data) {
	capSoundTo(nowTicks());
	capSoundWrite(n, data);
}

static void olderWrite(uint16_t at, uint8_t data) {
	bool const later = hw.machine->kind == C1942;
	switch (at) {
	case 0xC800: case 0xC801:
		soundLatch(at & 1, data);
		break;
	case 0xC802: case 0xC803:
		board.scroll[at & 1] = data;
		break;
	case 0xC804:
		controlWrite(data);
		break;
	case 0xC805:
		board.shades = data & 3;
		break;
	case 0xC806:
		if (hw.banks) {
			board.bank = data & 3;
			bankSet();
		}
		break;
	case 0xC902: case 0xC903:
		board.scroll[2 | (at & 1)] = later ? board.scroll[2 | (at & 1)] : data;
		break;
	default:
		if (at >= 0xCC00 && at < 0xCC80) {
			board.objects[at & 0x7F] = data;
		}
	}
}

static void tecfriWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xC804:
		controlWrite(data);
		break;
	case 0xC805:
		board.shades = data & 3;
		break;
	case 0xDC02: case 0xDC03:
		board.scroll[at & 1] = data;
		break;
	case 0xF400:
		board.bank = data & 3;
		bankSet();
		break;
	case 0xF500:
		soundLatch(0, data);
		break;
	default:
		break;
	}
}

static void higemaruWrite(uint16_t at, uint8_t data) {
	if (at == 0xC800) {
		controlWrite(data);
	} else if (at > 0xC800 && at < 0xC805) {
		capSoundChip(nowTicks(), at > 0xC802, ~at & 1, data);
	} else if (at >= 0xD880 && at < 0xDA00) {
		board.objects[at - 0xD880] = data;
	}
}

static void laterWrite(uint16_t at, uint8_t data) {
	enum Kind const kind = hw.machine->kind;
	switch (at) {
	case 0xC800:
		soundLatch(0, data);
		break;
	case 0xC804:
		controlWrite(data);
		break;
	case 0xC806:
		objectsCopy();
		break;
	case 0xC807:
		if (hw.machine->guarded) {
			allTo(nowTicks());
			board.toGuard = data;
		}
		break;
	case 0xC808: case 0xC809: case 0xC80A: case 0xC80B:
		if (kind == COMMANDO) {
			board.scroll[at & 3] = data;
		}
		break;
	case 0xD800: case 0xD801: case 0xD802: case 0xD803: case 0xD804: case 0xD805:
		board.scroll[at & 7] = data;
		break;
	case 0xD806: case 0xD807:
		if ((at & 1) == (kind == EXEDEXES)) {
			board.layers = data;
		}
		break;
	default:
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return hw.machine->open;
}

static void nothingOut(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// The colors of the board that has RAM for them
static void colorWrite(unsigned n) {
	uint8_t const data = board.colors[n];
	uint32_t const color = (data & 7u) << 21 | (data >> 3 & 7u) << 13 | (data >> 6) << 6;
	for (unsigned i = n; i < SHADES; i += COLORS) {
		hw.shades[i] = color;
	}
}

// --- The picture ---

static const uint16_t* pensOf(enum Layer layer, unsigned color) {
	return hw.pens[layer][color % PENS];
}

static struct ArcCell character(unsigned column, unsigned row) {
	const struct Machine* const m = hw.machine;
	unsigned const at = row * 32 + column, look = board.text[TEXT / 2 + at];
	unsigned const turns = m->turns < 8 ? look >> m->turns : 0;
	return (struct ArcCell) { board.text[at] + ((look & m->codes) << m->shift), pensOf(FRONT, look & m->colors), turns & 1, turns & 2 };
}

static struct ArcCell ground(unsigned column, unsigned row) {    // of the maps in RAM
	enum Kind const kind = hw.machine->kind;
	unsigned const at = column * 32 + row, look = board.map[(kind == C1942 || kind == TECFRI ? 0x10 : MAP / 2) + at];
	if (kind == COMMANDO) {
		return (struct ArcCell) { board.map[at] | (look & 0xC0) << 2, pensOf(BACK, look & 15), look & 0x10, look & 0x20 };
	}
	return (struct ArcCell) { board.map[at] | (look & 0x80) << 1, pensOf(BACK, (look & 31) + 32u * board.shades), look & 0x20, look & 0x40 };
}

static struct ArcCell romTile(enum Layer layer, unsigned at, unsigned more) {  // of those in ROMs, two bytes to a tile
	const uint8_t* const tile = hw.maps + (at & (hw.mapsSize - 1));
	return (struct ArcCell) { tile[0] | (tile[1] & more) << 8, pensOf(layer, tile[1] >> 2 & 15), tile[1] & 0x40, tile[1] & 0x80 };
}

static struct ArcCell nearer(unsigned column, unsigned row) {
	return romTile(BACK, (column * 8 + row) * 2, 1);
}

static struct ArcCell farther(unsigned column, unsigned row) {
	return romTile(FAR, 0x8000 + (column * 8 + row) * 2, 0);
}

static struct ArcCell exedNearer(unsigned column, unsigned row) {
	return (struct ArcCell) { hw.maps[(column & 15) | (row & 15) << 4 | (column >> 4 & 7) << 8 | (row >> 4 & 7) << 11], pensOf(BACK, 0), false, false };
}

static struct ArcCell exedFarther(unsigned column, unsigned row) {
	const uint8_t* const tile = hw.maps + 0x4000 + ((column & 7) | (row & 7) << 3 | (column >> 3) << 7);
	return (struct ArcCell) { tile[0] & 63, pensOf(FAR, tile[64] & 63), tile[0] & 0x40, tile[0] & 0x80 };
}

static void map(enum Layer layer, unsigned columns, unsigned rows, unsigned x, unsigned y, struct ArcCell (*cell)(unsigned, unsigned)) {
	arcMap(&canvas, &hw.tiles[layer], columns, rows, x, y + TOP, turned(), turned(), cell);
}

static void characters(void) {
	map(FRONT, 32, 32, 0, 0, character);
}

static void object(unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y) {
	bool const turn = turned();
	arcDraw(&canvas, &hw.tiles[OBJECT], tile, pensOf(OBJECT, color), flipX != turn, flipY != turn, turn ? 240 - x : x, (turn ? 240 - y : y) - TOP);
}

// One that keeps out those behind it in the list, even where the nearer map covers it itself
static void objectFirst(unsigned tile, unsigned color, bool flipX, bool flipY, int x, int y, unsigned under) {
	const struct ArcTiles* const t = &hw.tiles[OBJECT];
	const uint16_t* const pens = pensOf(OBJECT, color);
	bool const turn = turned();
	x = turn ? 240 - x : x, y = (turn ? 240 - y : y) - TOP, flipX = flipX != turn, flipY = flipY != turn;
	for (int j = y < 0 ? -y : 0; j < 16 && y + j < HEIGHT; j++) {
		const uint8_t* const line = t->dots + ((tile % t->count) * 16 + (unsigned) (flipY ? 15 - j : j)) * 16;
		for (int i = x < 0 ? -x : 0; i < 16 && x + i < WIDTH; i++) {
			uint16_t* const to = &dots[(y + j) * WIDTH + x + i];
			unsigned const pen = pens[line[flipX ? 15 - i : i]];
			if (pen != ARC_CLEAR && !(*to & TAKEN)) {
				bool const covered = *to & NEAR && (pen | under) & UNDER;
				*to = (uint16_t) ((covered ? *to : pen & BLACK) | TAKEN);
			}
		}
	}
}

static void olderObjects(void) {
	bool const halves = hw.machine->kind == C1942;                   // its last sixteen take turns: eight in the upper half, eight in the lower
	for (int i = (halves ? 32 : OBJECTS / 16) - 1; i >= 0; i--) {
		const uint8_t* const o = board.objects + i * 4;
		unsigned const look = o[1], tall = look >> 6 == 3 ? 16 : 1u << (look >> 6);
		unsigned const tile = ((o[0] & 0x7F) | (look & 0x20) << 2 | (o[0] & 0x80) << 1) & ~(tall - 1);
		if (halves && i >= 16) {
			bool const lower = (i >= 24) != turned();
			canvas.top = lower ? 129 - TOP : 0, canvas.bottom = lower ? HEIGHT : 129 - TOP;
		}
		for (unsigned j = 0; j < tall; j++) {
			object(tile + j, look & 15, false, false, o[3] - (look << 4 & 0x100), o[2] + (int) j * 16);
		}
		canvas.top = 0, canvas.bottom = HEIGHT;
	}
}

static void olderPicture(void) {
	const uint8_t* const s = board.scroll;
	enum Kind const kind = hw.machine->kind;
	unsigned const x = kind == VULGUS ? s[1] | s[3] << 8 : kind == ITISA ? s[1] | s[0] << 8 : s[0] | s[1] << 8;
	unsigned const y = kind == VULGUS ? s[0] | s[2] << 8 : kind == ITISA ? s[3] | s[2] << 8 : 0;
	map(BACK, 32, kind == C1942 ? 16 : 32, x, y, ground);
	olderObjects();
	characters();
}

static void tecfriPicture(void) {
	map(BACK, 32, 16, board.scroll[0] | board.scroll[1] << 8, 0, ground);
	for (int i = OBJECTS - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.objects + i;
		object((o[0] & 0x7F) | (o[3] & 0x20) << 2 | (o[0] & 0x80) << 1, o[3] & 15, false, false, o[2] - (o[3] << 4 & 0x100), 240 - o[1]);
	}
	characters();
}

static void higemaruPicture(void) {
	characters();
	for (int i = 0x180 - 16; i >= 0; i -= 16) {
		const uint8_t* const o = board.objects + i;
		object(o[0] & 0x7F, o[4] & 15, o[4] & 0x10, o[4] & 0x20, o[12], o[8]);
		object(o[0] & 0x7F, o[4] & 15, o[4] & 0x10, o[4] & 0x20, turned() ? o[12] + 256 : o[12] - 256, o[8]);
	}
}

static void commandoPicture(void) {
	map(BACK, 32, 32, board.scroll[0] | board.scroll[1] << 8, board.scroll[2] | board.scroll[3] << 8, ground);
	for (int i = 0x180 - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.shown + i;
		if (o[1] < 0xC0) {
			object(o[0] | (o[1] & 0xC0) << 2, o[1] >> 4 & 3, o[1] & 4, o[1] & 8, o[3] - (o[1] << 8 & 0x100), o[2]);
		}
	}
	characters();
}

static void exedexesPicture(void) {
	const uint8_t* const s = board.scroll;
	if (board.layers & 0x10) {
		map(FAR, 64, 64, s[4] | s[5] << 8, 0, exedFarther);
	} else {
		arcCanvasStart(&canvas, hw.pens[FRONT][0][0] == ARC_CLEAR ? 0xCF : hw.pens[FRONT][0][0]);
	}
	if (board.layers & 0x20) {
		map(BACK, 128, 128, s[0] | s[1] << 8, s[2] | s[3] << 8, exedNearer);
	}
	for (int i = 0; i < SHOWN && board.layers & 0x40; i += 32) {
		const uint8_t* const o = board.shown + i;
		objectFirst(o[0], o[1] & 15, o[1] & 0x10, o[1] & 0x20, o[3] - (o[1] << 1 & 0x100), o[2], o[1] & 0x40 ? UNDER : 0);
	}
	if (board.control & hw.machine->shown) {
		characters();
	}
}

static void gunsmokePicture(void) {
	const uint8_t* const s = board.scroll;
	if (board.layers & 0x10) {
		map(BACK, 2048, 8, s[0] | s[1] << 8, s[2], nearer);
	}
	for (int i = SHOWN - 32; i >= 0 && board.layers & 0x20; i -= 32) {
		const uint8_t* const o = board.shown + i;
		unsigned const bank = o[1] >> 6;
		object(o[0] | (bank + (bank == 3 ? board.layers & 7u : 0)) << 8, o[1] & 15, false, o[1] & 0x10, o[3] - (o[1] << 3 & 0x100), o[2]);
	}
	if (board.control & hw.machine->shown) {
		characters();
	}
}

static void c1943Picture(void) {
	const uint8_t* const s = board.scroll;
	if (board.layers & 0x20) {
		map(FAR, 2048, 8, s[3] | s[4] << 8, 0, farther);
	}
	if (board.layers & 0x10) {
		map(BACK, 2048, 8, s[0] | s[1] << 8, s[2], nearer);
	}
	for (int i = 0; i < SHOWN && board.layers & 0x40; i += 32) {
		const uint8_t* const o = board.shown + i;
		objectFirst(o[0] | (o[1] & 0xE0) << 3, o[1] & 15, false, false, o[3] - (o[1] << 4 & 0x100), o[2], 0);
	}
	if (board.control & hw.machine->shown) {
		characters();
	}
}

// --- Colors ---

// n pens to a color, whose numbers are a PROM's: `low` its four bits, more of them from another or the same everywhere
static void pensLoad(enum Layer layer, unsigned colors, unsigned each, const uint8_t* low, const uint8_t* high, unsigned mask, unsigned more) {
	for (unsigned c = 0; c < colors; c++) {
		for (unsigned i = 0; i < each; i++) {
			unsigned const at = c * each + i;
			hw.pens[layer][c][i] = (uint16_t) ((low[at] & 15) | (high ? (high[at] & mask) << 4 : 0) | more);
		}
	}
}

static void pensClear(enum Layer layer, unsigned dot) {
	for (unsigned c = 0; c < PENS; c++) {
		hw.pens[layer][c][dot] = ARC_CLEAR;
	}
}

static void colorClear(enum Layer layer, unsigned color) {
	for (unsigned i = 0; i < PENS * 16; i++) {
		uint16_t* const pen = &hw.pens[layer][i / 16][i % 16];
		*pen = (*pen & BLACK) == color ? ARC_CLEAR : *pen;
	}
}

static void pensSet(const uint8_t* p) {
	switch (hw.machine->kind) {
	case VULGUS: case ITISA: case C1942:
		for (unsigned shade = 0; shade < 4; shade++) {
			for (unsigned i = 0; i < 32 * 8; i++) {
				hw.pens[BACK][shade * 32 + i / 8][i % 8] = (uint16_t) (p[0x500 + i] + shade * (hw.machine->kind == C1942 ? 16 : 64));
			}
		}
		if (hw.machine->kind == C1942) {
			pensLoad(FRONT, 64, 4, p + 0x300, NULL, 0, 0x80);
			pensClear(FRONT, 0);
			pensLoad(OBJECT, 16, 16, p + 0x400, NULL, 0, 0x40);
		} else {
			pensLoad(FRONT, 64, 4, p + 0x300, NULL, 0, 0x20);
			colorClear(FRONT, 47);
			pensLoad(OBJECT, 16, 16, p + 0x400, NULL, 0, 0x10);
		}
		pensClear(OBJECT, 15);
		break;
	case TECFRI:
		for (unsigned i = 0; i < 256; i++) {
			hw.pens[FRONT][i / 4][i % 4] = (uint16_t) i;
			hw.pens[BACK][i / 8][i % 8] = hw.pens[BACK][32 + i / 8][i % 8] = hw.pens[BACK][64 + i / 8][i % 8] = hw.pens[BACK][96 + i / 8][i % 8] = (uint16_t) (0x300 + i);
			hw.pens[OBJECT][i / 16][i % 16] = (uint16_t) (p[i] | 0x240);
		}
		pensClear(FRONT, 3);
		pensClear(OBJECT, 15);
		break;
	case HIGEMARU:
		pensLoad(FRONT, 32, 4, p + 0x20, NULL, 0, 0);
		pensLoad(OBJECT, 16, 16, p + 0x120, NULL, 0, 0x10);
		pensClear(OBJECT, 15);
		break;
	case COMMANDO:
		for (unsigned i = 0; i < 128; i++) {
			hw.pens[BACK][i / 8][i % 8] = (uint16_t) i;
			hw.pens[OBJECT][i / 16][i % 16] = (uint16_t) (128 + i % 64);
			hw.pens[FRONT][i / 4][i % 4] = (uint16_t) (192 + i % 64);
		}
		pensClear(FRONT, 3);
		pensClear(OBJECT, 15);
		break;
	case EXEDEXES:
		pensLoad(FRONT, 64, 4, p + 0x300, NULL, 0, 0xC0);
		colorClear(FRONT, 0xCF);
		pensLoad(FAR, 64, 4, p + 0x400, NULL, 0, 0);
		pensLoad(BACK, 16, 16, p + 0x500, NULL, 0, 0x40 | NEAR);
		pensClear(BACK, 0);
		pensLoad(OBJECT, 16, 16, p + 0x600, p + 0x700, 15, 0x80);
		pensClear(OBJECT, 0);
		break;
	case GUNSMOKE:
		pensLoad(FRONT, 32, 4, p + 0x300, NULL, 0, 0x40);
		colorClear(FRONT, 0x4F);
		pensLoad(BACK, 16, 16, p + 0x400, p + 0x500, 3, 0);
		pensLoad(OBJECT, 16, 16, p + 0x600, p + 0x700, 7, 0x80);
		pensClear(OBJECT, 0);
		break;
	case C1943:
		pensLoad(FRONT, 32, 4, p + 0x300, NULL, 0, 0x40);
		pensClear(FRONT, 0);
		pensLoad(BACK, 16, 16, p + 0x400, p + 0x500, 3, NEAR);
		colorClear(BACK, 0x0F);
		pensLoad(FAR, 16, 16, p + 0x600, p + 0x700, 3, 0);
		pensLoad(OBJECT, 16, 16, p + 0x800, p + 0x900, 7, 0x80);
		for (unsigned i = 0; i < 256; i++) {             // (its fourth bit: the nearer map covers it)
			hw.pens[OBJECT][i / 16][i % 16] |= p[0x900 + i] & 8 ? UNDER : 0;
		}
		pensClear(OBJECT, 0);
		break;
	}
}

// The three colors' PROMs of four bits, which go through resistors of 220 and 470 ohms, 1 and 2.2 kilohms; or the one of the first board,
// with three bits of red and green, two of blue, through 220 and 470 ohms and 1 kilohm. (MAME has some boards' as if each bit were twice the one below.)
static void colorsLoad(const uint8_t* p) {
	static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F }, three[3] = { 0x21, 0x47, 0x97 };
	enum Kind const kind = hw.machine->kind;
	bool const even = arcMameLike && (kind == EXEDEXES || kind == GUNSMOKE);
	for (unsigned i = 0; i < 256; i++) {
		uint32_t color = 0;
		if (kind == HIGEMARU) {
			unsigned const data = p[i & 31];
			for (unsigned bit = 0; bit < 3; bit++) {
				color += (data >> bit & 1u) * three[bit] << 16 | (data >> (3 + bit) & 1u) * three[bit] << 8 | (bit ? data >> (5 + bit) & 1u : 0) * three[bit];
			}
		} else {
			for (unsigned gun = 0; gun < 3; gun++) {
				unsigned const data = p[gun * 256 + i] & 15;
				unsigned level = even ? data * 0x11 : 0;
				for (unsigned bit = 0; bit < 4 && !even; bit++) {
					level += (data >> bit & 1u) * weights[bit];
				}
				color = color << 8 | level;
			}
		}
		for (unsigned n = i; n < SHADES; n += COLORS) {
			hw.shades[n] = color;
		}
	}
	for (unsigned n = BLACK; n < SHADES; n += COLORS) {
		hw.shades[n] = 0;
	}
}

// --- The board ---

static const struct Machine machines[] = {
	{ "vulgus", VULGUS, false, 3000000, 0x80, 0, 0, 0x80, 1, 0x3F, 8, 0xFF, { "chars", "tiles", NULL, "sprites" }, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" }, olderWrite, olderPicture },
	{ "_1942", C1942, false, 3000000, 0x80, 0x10, 0, 0x80, 1, 0x3F, 8, 0xFF, { "gfx1", "gfx2", NULL, "gfx3" }, { "SYSTEM", "P1", "P2", "DSWA", "DSWB" }, olderWrite, olderPicture },
	{ "_1942p", TECFRI, false, 4000000, 0x80, 0x10, 0, 0x80, 1, 0x3F, 8, 0, { "gfx1", "gfx2", NULL, "gfx3" }, { "DSWA", "SYSTEM", "DSWB", "P1", "P2" }, tecfriWrite, tecfriPicture },
	{ "higemaru", HIGEMARU, false, 3000000, 0x80, 0, 0, 0x80, 1, 0x1F, 5, 0, { "chars", NULL, NULL, "sprites" }, { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, higemaruWrite, higemaruPicture },
	{ "commando", COMMANDO, false, 3000000, 0x80, 0x10, 0, 0xC0, 2, 0x0F, 4, 0, { "chars", "tiles", NULL, "sprites" }, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" }, laterWrite, commandoPicture },
	{ "exedexes", EXEDEXES, false, 3000000, 0, 0, 0x80, 0x80, 1, 0x3F, 8, 0, { "chars", "16x16tiles", "32x32tiles", "sprites" }, { "SYSTEM", "P1", "P2", "DSW0", "DSW1" }, laterWrite, exedexesPicture },
	{ "gunsmoke", GUNSMOKE, false, 3000000, 0x40, 0, 0x80, 0xE0, 2, 0x1F, 8, 0, { "chars", "tiles", NULL, "sprites" }, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" }, laterWrite, gunsmokePicture },
	{ "_1943", C1943, true, 6000000, 0x40, 0x20, 0x80, 0xE0, 3, 0x1F, 8, 0, { "gfx1", "gfx2", "gfx3", "gfx4" }, { "SYSTEM", "P1", "P2", "DSWA", "DSWB" }, laterWrite, c1943Picture },
	{ "_1943b", C1943, false, 6000000, 0x40, 0x20, 0x80, 0xE0, 3, 0x1F, 8, 0, { "gfx1", "gfx2", "gfx3", "gfx4" }, { "SYSTEM", "P1", "P2", "DSWA", "DSWB" }, laterWrite, c1943Picture },
};
static struct Machine itisa;                                     // (the first with banks, in the same list as it)

static void clocksSet(void) {
	arcClockSet(&board.clock, hw.machine->hertz, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ / ARC_8051_DIVIDER, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[2] = { board.clock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.guardClock.rest = rests[1] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	arc8051Loaded(&board.guard);
	capSoundLoaded();
	board.bank = hw.banks ? board.bank & (hw.banks - 1) : 0, board.shades &= 3, board.late &= 1;
	bankSet();
	for (unsigned i = 0; i < COLORS && hw.machine->kind == TECFRI; i++) {
		colorWrite(i);
	}
}

static void event(unsigned i, unsigned vector, bool sound) {     // i lines after the blank's start
	hw.events[hw.count++] = (struct Event) { i * LINE, (uint8_t) vector, sound };
}

static bool eventsLoad(void) {
	const struct ArcMemory* const prom = arcMemory("irqprom");
	enum Kind const kind = hw.machine->kind;
	if (kind == TECFRI || kind == GUNSMOKE) {
		event(0, 0xFF, false);
		return true;
	}
	for (unsigned i = 0; i < LINES; i++) {
		unsigned const line = (END + i) % LINES;
		if (kind == C1943) {
			if (line == 144 || line == 240 || line % 64 == 32) {
				event(i, line % 64 == 32 ? 0 : 0xFF, line % 64 == 32);
			}
		} else if (prom && prom->size >= 256) {
			unsigned const what = prom->data[line & 255];
			if (what & 12) {
				event(i, what & 8 ? 0xC7 | (what << 3 & 0x18) : 0, what & 4);
			}
		}
	}
	return hw.count;
}

// The layouts of a character, of tiles and objects of 16 and 32 dots with their planes in two halves of the ROMs, and of tiles with three planes
static const uint32_t pairs[32] = { 0, 1, 2, 3, 8, 9, 10, 11 };
static bool tilesLoad(enum Layer layer, unsigned width, unsigned planes) {
	const struct ArcMemory* const from = hw.machine->regions[layer] ? arcMemory(hw.machine->regions[layer]) : NULL;
	enum Kind const kind = hw.machine->kind;
	if (!from) {
		return false;
	}
	uint32_t const bits = (uint32_t) from->size * 8;
	struct ArcLayout l = { .width = (uint8_t) width, .height = (uint8_t) width, .planes = (uint8_t) planes };
	if (planes == 3) {                                       // (one plane after the other)
		l.step = width * width;
		uint32_t const part = bits / 3;
		for (unsigned i = 0; i < 3; i++) {
			l.plane[i] = (kind == TECFRI ? (i + 1) % 3 : i) * part;
		}
	} else {
		uint32_t const half = planes == 4 ? bits / 2 : 0;
		l.step = width * width * 2;
		if (planes == 4) {
			l.plane[0] = half + 4, l.plane[1] = half, l.plane[2] = 4, l.plane[3] = 0;
		} else {
			l.plane[0] = kind == TECFRI ? 0 : 4, l.plane[1] = kind == TECFRI ? 4 : 0;
		}
	}
	for (unsigned i = 0; i < width; i++) {
		if (planes == 3) {
			l.x[i] = i / 8 * width * 8 + i % 8, l.y[i] = i * 8;
		} else {
			l.x[i] = i / 8 * width * 16 + pairs[i % 8], l.y[i] = i * 16;
		}
	}
	l.count = bits / (planes == 4 ? 2 : planes == 3 ? 3 : 1) / l.step;
	if (kind == TECFRI && layer == BACK) {                   // (its halves and quarters are in ROMs of their own)
		l.step = 64;
		for (unsigned i = 0; i < 16; i++) {
			l.x[i] = i / 8 * 0x2000 * 8 + i % 8, l.y[i] = i / 8 * 0x1000 * 8 + i % 8 * 8;
		}
	} else if (kind == TECFRI && layer == OBJECT) {
		l.step = 256, l.count = bits / 4 / 256;
		for (unsigned i = 0; i < 16; i++) {
			l.plane[i & 3] = (i & 3) * (bits / 4), l.x[i] = i / 8 * 128 + i % 8, l.y[i] = i * 8;
		}
	} else if (kind == GUNSMOKE && layer == FRONT) {         // (upside down and the other way round)
		for (unsigned i = 0; i < 8; i++) {
			l.x[i] = pairs[7 - i], l.y[i] = (7 - i) * 16;
		}
	}
	return arcTilesLoad(&hw.tiles[layer], from, &l);
}

static bool allTiles(void) {
	enum Kind const kind = hw.machine->kind;
	bool good = tilesLoad(FRONT, 8, 2) && tilesLoad(OBJECT, 16, 4);
	switch (kind) {
	case VULGUS: case ITISA: case C1942: case TECFRI: case COMMANDO: return good && tilesLoad(BACK, 16, 3);
	case EXEDEXES: return good && tilesLoad(BACK, 16, 4) && tilesLoad(FAR, 32, 2);
	case GUNSMOKE: return good && tilesLoad(BACK, 32, 4);
	case C1943: return good && tilesLoad(BACK, 32, 4) && tilesLoad(FAR, 32, 4);
	default: return good;
	}
}

// The program's opcodes have some of their bits in other places; the first byte of all has not, on the maker's own.
static bool opcodesLoad(const struct ArcMemory* program) {
	hw.opcodes = malloc(0xC000);
	if (!hw.opcodes) {
		return false;
	}
	for (unsigned i = 0; i < 0xC000; i++) {
		unsigned const data = program->data[i];
		hw.opcodes[i] = (uint8_t) ((data & 0x11) | (data & 0xE0) >> 4 | (data & 0x0E) << 4);
	}
	if (!strcmp(arcGame.set->init, "commando")) {
		hw.opcodes[0] = program->data[0];
	}
	for (unsigned page = 0; page < 0xC0; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	return true;
}

// The proms of the board that has each in a region of its own, as the others have them in one
static const uint8_t* promsJoin(uint8_t to[0x600]) {
	static const struct { const char* name; unsigned at, size; } parts[] = { { "palproms", 0, 0x300 }, { "charprom", 0x300, 0x100 }, { "sprprom", 0x400, 0x100 }, { "tileprom", 0x500, 0x100 } };
	for (unsigned i = 0; i < 4; i++) {
		const struct ArcMemory* const from = arcMemory(parts[i].name);
		if (!from || from->size < parts[i].size) {
			return NULL;
		}
		memcpy(to + parts[i].at, from->data, parts[i].size);
	}
	return to;
}

static void wire(void) {
	enum Kind const kind = hw.machine->kind;
	bool const old = kind <= EXEDEXES;
	wiring = (struct CapSoundWiring) {
		.chips = CAPSOUND_OPN, .hertz = SOUND_HERTZ, .chipHertz = CHIP_HERTZ, .programEnd = old ? 0x3FFF : 0x7FFF, .ram = old ? 0x4000 : 0xC000,
		.latches = 1, .latch = { old ? 0x6000 : 0xC800, 0x6001 }, .chip = { old ? 0x8000 : 0xE000, old ? 0x8002 : 0xE002 }, .read = soundRead, .write = soundWrite,
	};
	switch (kind) {
	case VULGUS: case ITISA: case HIGEMARU:
		wiring.chips = CAPSOUND_PSG, wiring.latches = 2, wiring.chip[1] = 0xC000, wiring.psg = 0.125;
		wiring.hertz = kind == HIGEMARU ? 0 : SOUND_HERTZ;
		break;
	case C1942:                                              // six outputs with 10 kilohms to ground each go through 220 kilohms to a trimmer of 2 (here in its middle)
		wiring.chips = CAPSOUND_PSG, wiring.latches = 2, wiring.chip[1] = 0xC000, wiring.psg = 0.0965, wiring.ohms = 10000;
		break;
	case TECFRI:
		wiring.chips = CAPSOUND_PSG, wiring.latch[0] = 0xC000, wiring.ports = wiring.nmi = true, wiring.chip[0] = 0x114, wiring.chip[1] = 0x118;
		wiring.hertz = 4000000, wiring.chipHertz = 1250000, wiring.psg = 0.125;
		wiring.every = arcMameLike ? 4000000 : 4000000ull * TICKS_FRAME, wiring.of = arcMameLike ? 240 : 4ull * BASE_HERTZ;
		break;
	case EXEDEXES:
		wiring.chips = CAPSOUND_PSG_SN, wiring.psg = 0.05, wiring.sn = 0.36;
		break;
	case COMMANDO:
		wiring.fm = wiring.psg = 0.15;
		break;
	case GUNSMOKE:
		wiring.fm = 0.14, wiring.psg = 0.22, wiring.every = (uint64_t) SOUND_HERTZ * TICKS_FRAME, wiring.of = 4ull * BASE_HERTZ;
		break;
	case C1943:
		wiring.fm = 0.10, wiring.psg = 0.15;
		break;
	}
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static uint8_t joined[0x600];
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* m = hw.machine;
	bool good = m && program && program->size >= 0x10000 - (m->kind == COMMANDO ? 0x4000 : 0) && (m->kind == HIGEMARU || (sound && sound->size >= 0x8000))
		&& proms && (!m->guarded || (guard && guard->size >= 0x1000));
	if (good && m->kind == VULGUS && program->size >= 0x20000) {
		itisa = *m, itisa.kind = ITISA;
		hw.machine = m = &itisa;
	}
	if (good) {
		static const uint16_t least[] = { 0x600, 0x600, 0, 0x100, 0x220, 0x300, 0x800, 0x800, 0xA00 };
		const struct ArcMemory* const maps = arcMemory(m->kind == GUNSMOKE ? "bgtiles" : "tilerom");
		const uint8_t* const p = m->kind == C1942 ? promsJoin(joined) : proms->size >= least[m->kind] ? proms->data : NULL;
		hw.program = program->data, hw.programSize = (uint32_t) program->size;
		hw.banks = m->kind == ITISA || m->kind == C1942 || m->kind == TECFRI || m->kind == GUNSMOKE ? 4 : m->kind == C1943 ? 8 : 0;
		hw.maps = maps ? maps->data : NULL, hw.mapsSize = maps ? (uint32_t) maps->size : 0;
		good = p && allTiles() && eventsLoad() && (m->kind < EXEDEXES || (maps && maps->size >= (m->kind == EXEDEXES ? 0x6000 : 0x8000)));
		if (good) {
			pensSet(p);
			if (m->kind != TECFRI) {
				colorsLoad(p);
			}
		}
	}
	memset(&bus, 0, sizeof(bus));
	if (!good || (m->kind == COMMANDO && !opcodesLoad(program))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	struct ArcPortLine line;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i]);
	}
	hw.blank = m->kind == C1943 && arcPortLines(m->ports[0], &line, 1) ? line.mask : 0;

	bus.readOther = readOther, bus.writeOther = m->write, bus.in = nothingIn, bus.out = nothingOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, m->kind == COMMANDO || m->kind == EXEDEXES ? 0xBFFF : m->kind == VULGUS ? 0x9FFF : 0x7FFF, hw.program, NULL);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.text, board.text);
	if (m->kind == VULGUS || m->kind == ITISA || m->kind == COMMANDO) {
		arcZ80Map(&bus, 0xD800, 0xDFFF, board.map, board.map);
	} else if (m->kind == C1942 || m->kind == TECFRI) {
		arcZ80Map(&bus, 0xD800, 0xDBFF, board.map, board.map);
	}
	arcZ80Map(&bus, 0xE000, m->kind < COMMANDO ? 0xEFFF : 0xFFFF, board.ram, board.ram);
	if (m->kind == TECFRI) {
		arcZ80Map(&bus, 0xCE00, 0xCFFF, board.objects, board.objects);
		arcZ80Map(&bus, 0xF000, 0xF3FF, board.colors, board.colors);
	}
	guardBus = (struct Arc8051Bus) { .rom = m->guarded ? guard->data : NULL, .mask = 0xFFF, .in = guardIn, .out = guardOut };
	wire();
	capSoundWire(&board.sound, &wiring, sound ? sound->data : NULL, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.map, sizeof(board.map), 0xD800 };
	arcWatched[3] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xCC00 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF;
	board.toIt[0] = board.toIt[1] = board.pins = 0xFF;
	arc8051Reset(&board.guard);
	capSoundPower();
	bankSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of, and its counters of lines at line 0)
}

static void show(void) {
	arcCanvasStart(&canvas, BLACK);
	hw.machine->picture();
	if (hw.machine->kind == TECFRI) {
		for (unsigned i = 0; i < COLORS; i++) {
			colorWrite(i);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.shades);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.guard.int1 = hw.machine->guarded && !board.late;
	for (unsigned i = 0; i < hw.count; i++) {
		const struct Event* const e = &hw.events[i];
		if (board.late && e->at < (LINES - END) * LINE) {
			continue;
		}
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, e->at));
		capSoundTo(e->at);
		if (e->vector) {
			board.cpu.vector = e->vector, board.cpu.irq = 1;
		}
		if (e->sound) {
			capSoundIrq();
		}
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	allTo(TICKS_FRAME);
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.guard.clock -= hw.machine->guarded ? arcClockFrame(&board.guardClock, TICKS_FRAME) : 0;
}

static void mode(void) {
}

const struct ArcBoard vulgusBoard = { "Capcom's boards of 1984 to 1987 with colors in PROMs", load, unload, power, frame, mode };
