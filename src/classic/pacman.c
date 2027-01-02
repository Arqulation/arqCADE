/* Copyright (c) Nicola Salmoria, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's pacman/pacman.cpp, pacman_v.cpp, pengo.cpp and jrpacman.cpp (BSD-3-Clause). */

// Namco's maze board of 1980, and what was made of it: a Z80, one map of characters, eight sprites, colors from two PROMs, and three voices. Other
// games came as boards that plug into the processor's socket, with more ROM, a cipher, another processor or another sound, and whole boards were
// copied. Sega's of 1982 has the same parts at other addresses.

#include "blank.h"
#include "pacman.h"
#include "pacmanrom.h"
#include "../cpu2650.h"
#include "../psg.h"
#include "../sn.h"
#include "../tiles.h"
#include "../wsg.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18432000, CPU_HERTZ = BASE_HERTZ / 6, SMALL_HERTZ = CPU_HERTZ / 2,
	LINE = 384 * 3, LINES = 264, TICKS_FRAME = LINE * LINES, BLANK_LINES = 40, SOUND_RATE = 48000, SOUNDS = TICKS_FRAME / (BASE_HERTZ / SOUND_RATE),
	COLUMNS = 36, ROWS = 28, WIDTH = COLUMNS * 8, HEIGHT = ROWS * 8, TALL = 54, SMALL_WIDTH = 256, SMALL_TOP = 16,
	MAP = 0x400, RAM = 0x800, KEPT = 0x7F0, MORE = 0x1000, SPRITES = 8, SETS = 128, COLORS = 32, PATIENCE = 16,
	PSG_STEPS = 4, SN_STEPS = 2, SMALL_SN_STEPS = 4, OTHER_HERTZ = 1789750,
	OPEN_BUS = 0xBF,           // what is read where the maps' addresses go on and nothing answers
	ASKS_AGAIN = BASE_HERTZ / 1200, SMALL_BLANK = BASE_HERTZ / 400,
};

enum Map {                     // how the addresses are given out
	PACMAN, CANNONBP, BIRDIY, CRUSHS, MSPACMAN, EPOS, WOODPEK, CLUBPACM, DREMSHPR, ALIBABA, MSCHAMP, SUPERABC, MSPACTWIN, WIDEL,  // most of the lines are left out
	NUMCRASH, ROCKTRV2, BIGBUCKS, JRPACMAN, PENGOJPM, PENGO, JRPACMBL,                                                   // all of them are there
	SMALL,                     // the 2650's
};
enum Sound { WSG, ONE_PSG, TWO_SN, ONE_SN };
enum Vectors { FIXED, PLAIN, PIRANHA, NMOUSE, MSPACII };  // what a Z80 gets as the interrupt's vector, of what its program writes for it
enum Wire { NOWHERE, ASKS, SOUND_ON, FLIP, LOCK, PALETTE, LOOKUP, TILE_BANK, SPRITE_BANK, BOTH_BANKS, OVER };
enum Outputs { OUT_PACMAN, OUT_MSPACMAN, OUT_BIRDIY, OUT_NUMCRASH, OUT_DREMSHPR, OUT_PENGO, OUT_JRPACMBL, OUT_SMALL, OUT_ALIBABA, OUT_ALIBABA2, OUT_JRPACMAN2 };
enum Ports { AS_PACMAN, AS_CRUSHS, AS_JRPACMAN, AS_PENGO, AS_JRPACMBL };
enum Guard { NO_GUARD, MAKETRAX, MBRUSH };

static const uint8_t outputs[][8] = {  // what the latch of eight bits does
	[OUT_PACMAN] = { ASKS, SOUND_ON, NOWHERE, FLIP },
	[OUT_MSPACMAN] = { ASKS, SOUND_ON, NOWHERE, FLIP, NOWHERE, NOWHERE, LOCK },
	[OUT_BIRDIY] = { NOWHERE, ASKS, NOWHERE, FLIP },
	[OUT_NUMCRASH] = { ASKS, SOUND_ON },
	[OUT_DREMSHPR] = { ASKS, NOWHERE, NOWHERE, FLIP },
	[OUT_PENGO] = { ASKS, SOUND_ON, PALETTE, FLIP, NOWHERE, NOWHERE, LOOKUP, BOTH_BANKS },
	[OUT_JRPACMBL] = { ASKS, SOUND_ON, PALETTE, FLIP, OVER, SPRITE_BANK, LOOKUP, TILE_BANK },
	[OUT_SMALL] = { NOWHERE, NOWHERE, NOWHERE, FLIP },
	[OUT_ALIBABA] = { NOWHERE, NOWHERE, NOWHERE, NOWHERE, NOWHERE, NOWHERE, LOCK },
	[OUT_ALIBABA2] = { SOUND_ON, FLIP, ASKS },
	[OUT_JRPACMAN2] = { PALETTE, LOOKUP, NOWHERE, OVER, TILE_BANK, SPRITE_BANK },
};
static const char* const tags[][4] = {  // the ports, by address bits 6 and 7
	[AS_PACMAN] = { "IN0", "IN1", "DSW1", "DSW2" },
	[AS_CRUSHS] = { "IN0", NULL, "IN1", NULL },
	[AS_JRPACMAN] = { "P1", "P2", "DSW1", NULL },
	[AS_PENGO] = { "DSW2", "DSW1", "IN1", "IN0" },
	[AS_JRPACMBL] = { NULL, "DSW", "P2", "P1" },
};
static const struct Machine {
	const char* name;
	uint8_t map, sound, vectors, latch, ports;
} machines[] = {
	{ "pacman", PACMAN, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "widel", WIDEL, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },  // (not MAME's: a board in the processor's socket with 4 KiB of RAM more)
	{ "crush2", PACMAN, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "crush4", PACMAN, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "korosuke", PACMAN, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "nmouse", PACMAN, WSG, NMOUSE, OUT_PACMAN, AS_PACMAN },
	{ "cannonbp", CANNONBP, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "birdiy", BIRDIY, WSG, FIXED, OUT_BIRDIY, AS_PACMAN },
	{ "crushs", CRUSHS, ONE_PSG, FIXED, OUT_PACMAN, AS_CRUSHS },
	{ "mspacman", MSPACMAN, WSG, PLAIN, OUT_MSPACMAN, AS_PACMAN },
	{ "theglobp", EPOS, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "acitya", EPOS, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "eeekkp", EPOS, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "woodpek", WOODPEK, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "woodpek_rbg", WOODPEK, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "piranha", WOODPEK, WSG, PIRANHA, OUT_PACMAN, AS_PACMAN },
	{ "mspacii", WOODPEK, WSG, MSPACII, OUT_PACMAN, AS_PACMAN },
	{ "clubpacm", CLUBPACM, WSG, PLAIN, OUT_MSPACMAN, AS_PACMAN },
	{ "mspactwin", MSPACTWIN, WSG, PLAIN, OUT_MSPACMAN, AS_PACMAN },
	{ "dremshpr", DREMSHPR, ONE_PSG, FIXED, OUT_DREMSHPR, AS_PACMAN },
	{ "vanvan", DREMSHPR, TWO_SN, FIXED, OUT_DREMSHPR, AS_PACMAN },
	{ "alibaba", ALIBABA, WSG, PLAIN, OUT_ALIBABA, AS_PACMAN },
	{ "mschamp", MSCHAMP, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "superabc", SUPERABC, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "numcrash", NUMCRASH, WSG, PLAIN, OUT_NUMCRASH, AS_PACMAN },
	{ "rocktrv2", ROCKTRV2, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "bigbucks", BIGBUCKS, WSG, FIXED, OUT_PACMAN, AS_PACMAN },
	{ "pengojpm", PENGOJPM, WSG, PLAIN, OUT_PACMAN, AS_PACMAN },
	{ "jrpacman", JRPACMAN, WSG, PLAIN, OUT_PACMAN, AS_JRPACMAN },
	{ "pengo", PENGO, WSG, FIXED, OUT_PENGO, AS_PENGO },
	{ "pengou", PENGO, WSG, FIXED, OUT_PENGO, AS_PENGO },
	{ "pengoe", PENGO, WSG, FIXED, OUT_PENGO, AS_PENGO },
	{ "jrpacmbl", JRPACMBL, WSG, FIXED, OUT_JRPACMBL, AS_JRPACMBL },
	{ "drivfrcp", SMALL, ONE_SN, FIXED, OUT_SMALL, AS_PACMAN },
	{ "_8bpm", SMALL, ONE_SN, FIXED, OUT_SMALL, AS_PACMAN },
	{ "porky", SMALL, ONE_SN, FIXED, OUT_SMALL, AS_PACMAN },
};

// What the 2650's boards have beside the common parts, in the page of `more` that these are kept in
enum { SCROLLS = 0x00, SPRITE_BANKS = 0x90, TILE_BANKS = 0xA0, SMALL_VECTOR = 3 };

static struct {
	struct ArcZ80 cpu;
	struct Arc2650 small;
	struct ArcClock clock, stepClock;
	struct Wsg wsg;
	struct Psg psg;
	struct Sn sn[2];
	int64_t due;               // bigbucks: when it is interrupted next
	uint32_t random;           // alibaba
	uint8_t maps[2 * MAP], ram[RAM], more[MORE], places[2 * SPRITES];
	uint8_t latch, asks, line, flip, palette, lookup, tileBank, spriteBank, over, scroll;  // line: the NMI that a blank asked for isn't off yet
	uint8_t bank;              // of the ROM, or which of several ciphers
	uint8_t count;             // Epos's counter
	uint8_t kept;              // a byte that the program writes only to read it again
	uint8_t guardOff, guardCount, guardPlace;
	uint8_t bits;              // cannonbp: how many are to come
	uint8_t answers[4], questions, chosen, choice;
	uint8_t dial, dialCount, dialFrames;  // alibaba's clock: whether it runs (bit 0) and is shown (bit 1)
	uint8_t flag, swings;      // the 2650's flag output, and what makes something beside it move
	uint8_t quiet, late;       // blanks since the watchdog was last told that all is well
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* m;
	const uint8_t *rom, *waves;
	uint32_t romSize;
	const struct ArcMemory* questions;
	const uint32_t *port[4], *stick[2], *switches[2];
	struct ArcTiles tiles, sprites, dial;
	uint16_t pens[3][SETS][4];               // as they are, with a sprite's holes, and with the holes of a map that lies over the sprites
	uint32_t colors[COLORS];
	uint8_t decoded[PACMAN_DECODED], nothing[256];
	uint8_t guard, shared, crossed, seconds;  // shared: both sticks are on the same four bits. crossed: green and blue are. seconds: mspacii's
	uint8_t lower;                           // how much lower the last three sprites are
	uint16_t sprites0;                       // where the list of sprites is in the RAM
} hw;
static struct ArcZ80Bus bus;
static struct Arc2650Bus smallBus;
static struct PsgWiring wiring;
static struct ArcStream notes, others;

static inline bool small(void) {
	return hw.m->map == SMALL;
}

static bool running;                       // the processor; or the board does something at the blank that a frame begins with

static uint64_t now(void) {
	return !running ? 0 : arcTicks(&board.clock, small() ? board.small.clock : arcZ80Now());
}

// --- The sound ---

static void soundTo(uint64_t ticks) {
	int64_t const steps = arcCycles(&board.stepClock, ticks);
	switch (hw.m->sound) {
	case WSG: wsgTo(&board.wsg, hw.waves, steps, &notes); break;
	case ONE_PSG: psgTo(&board.psg, &wiring, steps, &notes); break;
	case ONE_SN: snTo(&board.sn[0], SMALL_SN_STEPS, steps, &notes); break;
	default:
		snTo(&board.sn[0], SN_STEPS, steps, &notes);
		snTo(&board.sn[1], SN_STEPS, steps, &others);
		break;
	}
}

static void wsgTell(unsigned which, uint8_t data) {
	if (hw.m->sound == WSG) {
		soundTo(now());
		wsgWrite(&board.wsg, which, data);
	}
}

static void snTell(unsigned n, uint8_t data) {
	soundTo(now());
	snWrite(&board.sn[n], data);
}

static void psgTell(uint8_t data) {
	soundTo(now());
	psgWrite(&board.psg, &wiring, data);
}

static uint8_t switchesIn(unsigned which) {  // crushs: on the PSG's port
	(void) which;
	return (uint8_t) *hw.switches[1];
}

// --- The picture ---

static unsigned penSet(uint8_t color) {
	return (color & 0x1Fu) | (unsigned) board.lookup << 5 | (unsigned) board.palette << 6;
}

static void cellDraw(struct ArcCanvas* c, unsigned tile, const uint16_t* pens, int x, int y) {
	bool const turned = board.flip;
	arcDraw(c, &hw.tiles, tile, pens, turned, turned, turned ? c->width - 8 - x : x, turned ? HEIGHT - 8 - y : y);
}

static void mapDraw(struct ArcCanvas* c) {
	for (unsigned column = 0; column < COLUMNS; column++) {
		unsigned const across = column - 2;  // its two columns at each side are rows of the memory
		for (unsigned row = 0; row < ROWS; row++) {
			unsigned const at = across & 0x20 ? row + 2 + ((across & 0x1F) << 5) : across + ((row + 2) << 5);
			cellDraw(c, board.maps[at] | (unsigned) board.tileBank << 8, hw.pens[0][penSet(board.maps[MAP + at])], (int) column * 8, (int) row * 8);
		}
	}
}

static void tallDraw(struct ArcCanvas* c, unsigned kind) {  // the middle is twice as tall, and rolls; it has a color for each column
	for (unsigned column = 0; column < COLUMNS; column++) {
		unsigned const across = column - 2;
		bool const rolls = !(across & 0x20);
		for (unsigned row = 0; row < (rolls ? TALL : ROWS); row++) {
			unsigned const at = rolls ? across + ((row + 2) << 5) : row + 2 + (((across & 3) | 0x38) << 5);
			int const y = (int) row * 8 - (rolls ? board.scroll : 0);
			cellDraw(c, board.maps[at] | (unsigned) board.tileBank << 8, hw.pens[kind][penSet(board.maps[rolls ? at & 0x1F : at + 0x80])],
				(int) column * 8, y < -7 ? y + TALL * 8 : y);
		}
	}
}

static void spritesDraw(struct ArcCanvas* c) {  // the last of the list first
	const uint8_t* const list = board.ram + hw.sprites0;
	bool const turned = hw.m->map == BIRDIY;
	int const left = c->left, right = c->right;
	c->left = left > 16 ? left : 16, c->right = right < WIDTH - 16 ? right : WIDTH - 16;
	for (int i = SPRITES - 1; i >= 0; i--) {
		const uint8_t *const sprite = list + 2 * i, *const place = board.places + 2 * i;
		int const x = turned ? place[1] : 272 - place[1], y = (turned ? 240 - place[0] : place[0] - 31) + (i < 3 ? hw.lower : 0);
		uint32_t const tile = sprite[0] >> 2 | (uint32_t) board.spriteBank << 6;
		const uint16_t* const pens = hw.pens[1][penSet(sprite[1])];
		bool const flipX = (sprite[0] & 1) != turned, flipY = (sprite[0] >> 1 & 1) != turned;
		arcDraw(c, &hw.sprites, tile, pens, flipX, flipY, x, y);
		arcDraw(c, &hw.sprites, tile, pens, flipX, flipY, x - 256, y);
	}
	c->left = left, c->right = right;
}

static void dialDraw(struct ArcCanvas* c) {  // alibaba's clock: its face, and the half of it that the hand is in
	const uint16_t* const pens = hw.pens[2][1];
	unsigned const half = board.dialCount & 0x10;
	if (board.dial & 2) {
		if (!board.flip) {
			if (!half) {
				arcDraw(c, &hw.dial, 0x1F, pens, false, false, 120, 112);
			}
			arcDraw(c, &hw.dial, board.dialCount ^ 0x1Fu, pens, false, false, 120, (int) (96 + half));
		} else {
			if (!half) {
				arcDraw(c, &hw.dial, 0x1F, pens, true, true, 264 - 120, 208 - 112);
			}
			arcDraw(c, &hw.dial, board.dialCount ^ 0x1Fu, pens, true, true, 264 - 120, (int) (208 - 96 - half));
		}
	}
}

static void smallDraw(struct ArcCanvas* c) {  // the 2650's: columns that each roll, with a color and a bank of tiles
	for (unsigned column = 0; column < 32; column++) {
		for (unsigned row = 0; row < 32; row++) {
			unsigned const tile = board.maps[row << 5 | column] | (board.more[TILE_BANKS + column] & 3u) << 8;
			int const y = (int) ((row * 8 - board.more[SCROLLS + column] - SMALL_TOP + 7) & 0xFF) - 7;
			cellDraw(c, tile, hw.pens[0][board.maps[MAP + column] & 0x1F], (int) column * 8, y);
		}
	}
	for (int i = SPRITES - 1; i >= 0; i--) {
		const uint8_t *const sprite = board.ram + hw.sprites0 + 2 * i, *const place = board.places + 2 * i;
		arcDraw(c, &hw.sprites, sprite[0] >> 2 | (board.more[SPRITE_BANKS + 2 * i] & 3u) << 6, hw.pens[1][sprite[1] & 0x1F], sprite[0] & 1, sprite[0] & 2,
			255 - place[1], place[0] - 15 - SMALL_TOP + (i < 3));
	}
}

static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { .dots = dots, .height = HEIGHT };
static int drawnX, drawnY;                 // how far this frame's picture is drawn

static void part(int left, int top, int right, int bottom) {
	canvas.left = left, canvas.top = top, canvas.right = right, canvas.bottom = bottom;
	switch (hw.m->map) {
	case SMALL:
		smallDraw(&canvas);
		break;
	case JRPACMAN: case JRPACMBL:
		if (board.over) {
			arcCanvasStart(&canvas, hw.pens[0][0][0]);
		} else {
			tallDraw(&canvas, 0);
		}
		spritesDraw(&canvas);
		if (board.over) {
			tallDraw(&canvas, 2);
		}
		break;
	default:
		mapDraw(&canvas);
		if (hw.m->map != ROCKTRV2 && hw.m->map != BIGBUCKS) {
			spritesDraw(&canvas);
		}
		if (hw.dial.dots) {
			dialDraw(&canvas);
		}
		break;
	}
}

static void drawTo(int x, int y) {  // the picture up to there
	if (drawnX && y > drawnY) {
		part(drawnX, drawnY, WIDTH, drawnY + 1);
		drawnX = 0, drawnY++;
	}
	if (y > drawnY) {
		part(0, drawnY, WIDTH, y);
		drawnX = 0, drawnY = y;
	}
	if (y == drawnY && x > drawnX) {
		part(drawnX, y, x, y + 1);
		drawnX = x;
	}
}

static void drawNow(void) {
	uint64_t const dot = now() / 3;
	int const x = (int) (dot % 384), y = (int) (dot / 384) - BLANK_LINES;
	if (y >= 0 && y < HEIGHT) {
		drawTo(x < WIDTH ? x : WIDTH, y);
	}
}

static void show(void) {
	drawTo(0, HEIGHT);
	drawnX = 0, drawnY = 0;
	arcCanvasShow(&canvas, hw.m->sound == TWO_SN ? 16 : 0, 0, hw.colors);
}

// --- What the processor sees ---

static void put(unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	arcZ80Map(&bus, (uint16_t) start, (uint16_t) end, read, write);
}

static void code(unsigned start, unsigned end, const uint8_t* opcodes) {  // what is read from there as opcodes
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		bus.fetch[page] = opcodes ? opcodes + ((page << 8) - start) : hw.nothing;
	}
}

static void aside(unsigned page) {  // a page that has something in it beside its memory
	bus.read[page] = bus.fetch[page] = NULL;
}

static void smallLay(void) {
	const uint8_t* const rom = hw.rom + board.bank * 0x8000u;
	for (unsigned from = 0; from < 0x8000; from += 0x2000) {
		arc2650Map(&smallBus, (uint16_t) from, (uint16_t) (from + 0xFFF), rom + from, NULL);
		arc2650Map(&smallBus, (uint16_t) (from + 0x1800), (uint16_t) (from + 0x1BFF), board.maps, board.maps);
		arc2650Map(&smallBus, (uint16_t) (from + 0x1C00), (uint16_t) (from + 0x1FFF), board.ram, board.ram);
	}
}

static void firstLay(void) {  // where most of the address lines aren't looked at
	enum Map const map = hw.m->map;
	const uint8_t *low = hw.rom, *high = hw.rom;
	for (unsigned i = 0; i < 4; i++) {
		unsigned const m = (i & 1) << 13 | (i & 2) << 14;
		put(m | 0x4000, m | 0x47FF, board.maps, board.maps);
		put(m | 0x4C00, m | 0x4FFF, board.ram + 0x400, board.ram + 0x400);
		if (map == DREMSHPR || map == SUPERABC || (map == CANNONBP && !m)) {
			put(m | 0x4800, m | 0x4BFF, board.ram, board.ram);
		}
	}
	switch (map) {
	case MSPACMAN:
		low = board.bank ? hw.decoded : hw.rom, high = low + 0x8000;
		break;
	case EPOS:
		low = high = hw.decoded + board.bank * 0x4000u;
		break;
	case WOODPEK: case CLUBPACM: case DREMSHPR: case ALIBABA: case MSPACTWIN:
		high = hw.rom + 0x8000;
		break;
	case MSCHAMP:
		low = hw.rom + board.bank * 0x8000u, high = low + 0x4000;
		break;
	case SUPERABC:
		low = hw.rom + board.bank * 0x10000u, high = low + 0x4000;
		break;
	default:
		break;
	}
	put(0, 0x3FFF, low, NULL);
	put(0x8000, 0xBFFF, high, NULL);
	switch (map) {
	case MSPACMAN:
		aside(0x00), aside(0x03), aside(0x16), aside(0x21), aside(0x3F), aside(0x80), aside(0x97);
		break;
	case CANNONBP:
		put(0x3000, 0x3FFF, NULL, NULL);
		break;
	case WIDEL:
		put(0xF000, 0xFFFF, board.more, board.more);
		break;
	case SUPERABC:
		put(0xA000, 0xBFFF, low + 0xA000, NULL);
		break;
	case ALIBABA:
		for (unsigned at = 0; at < 0x1000; at += 0x400) {
			put(0x9000 | at, 0x93FF | at, board.more, board.more);
		}
		for (unsigned at = 0xA000; at < 0xC000; at += 0x800) {
			put(at, at + 0x7FF, hw.rom + 0xA000, NULL);
		}
		break;
	case MSPACTWIN:
		put(0x4000, 0x43FF, board.maps, NULL);  // (the beam is waited for before a write)
		put(0x6000, 0x67FF, hw.rom + 0x2000, NULL);
		put(0xC000, 0xC3FF, board.maps, NULL);
		put(0xE000, 0xE7FF, NULL, NULL);
		code(0, 0xFFFF, NULL);
		code(0, 0x3FFF, hw.decoded);
		code(0x6000, 0x7FFF, hw.decoded + 0x2000);
		code(0x8000, 0xBFFF, hw.decoded + 0x8000);
		break;
	default:
		break;
	}
}

static void lay(void) {
	enum Map const map = hw.m->map;
	put(0, 0xFFFF, NULL, NULL);
	memset(bus.fetch, 0, sizeof(bus.fetch));
	switch (map) {
	case SMALL:
		smallLay();
		break;
	case NUMCRASH:
		put(0, 0x27FF, hw.rom, NULL);
		put(0x3000, 0x37FF, hw.rom + 0x3000, NULL);
		put(0x4000, 0x47FF, board.maps, board.maps);
		put(0x4C00, 0x4FFF, board.ram + 0x400, board.ram + 0x400);
		put(0x8000, 0x9FFF, hw.rom + 0x8000, NULL);
		break;
	case ROCKTRV2:
		put(0, 0x3FFF, hw.rom, NULL);
		put(0x4000, 0x47FF, board.maps, board.maps);
		put(0x4C00, 0x4FFF, board.ram + 0x400, board.ram + 0x400);
		put(0x6000, 0x7FFF, hw.rom + 0x6000, NULL);
		if ((board.questions + 1u) * 0x8000 <= hw.questions->size) {
			put(0x8000, 0xFFFF, hw.questions->data + board.questions * 0x8000u, NULL);
		}
		break;
	case BIGBUCKS:
		put(0, 0x3FFF, hw.rom, NULL);
		put(0x4000, 0x47FF, board.maps, board.maps);
		put(0x4C00, 0x4FFF, board.ram + 0x400, board.ram + 0x400);
		put(0x8000, 0x9FFF, hw.rom + 0x8000, NULL);
		break;
	case JRPACMAN:
		put(0, 0x3FFF, hw.rom, NULL);
		put(0x4000, 0x47FF, board.maps, board.maps);
		put(0x4800, 0x4FFF, board.ram, board.ram);
		put(0x8000, 0xDFFF, hw.rom + 0x8000, NULL);
		break;
	case PENGOJPM:
		put(0, 0x0FFF, hw.rom, NULL);
		put(0x4000, 0x7FFF, hw.rom + 0x4000, NULL);
		put(0x8000, 0x87FF, board.maps, board.maps);
		put(0x8800, 0x8FFF, board.ram, board.ram);
		put(0xF000, 0xFFFF, board.more, board.more);
		break;
	case PENGO: case JRPACMBL:
		put(0, 0x7FFF, hw.rom, NULL);
		put(0x8000, 0x87FF, board.maps, board.maps);
		put(0x8800, 0x8FFF, board.ram, board.ram);
		if (map == PENGO && strcmp(hw.m->name, "pengou")) {
			code(0, 0x7FFF, hw.decoded);
		}
		break;
	default:
		firstLay();
		break;
	}
}

static void bankTo(uint8_t bank) {
	if (board.bank != bank) {
		board.bank = bank;
		lay();
	}
}

// --- The registers ---

static uint8_t port(unsigned n) {
	return hw.port[n] ? (uint8_t) *hw.port[n] : 0;
}

static void wire(enum Wire which, uint8_t on) {  // a latch's output
	switch (which) {
	case ASKS:
		board.asks = on;
		if (!on) {
			board.cpu.irq = 0, board.line = 0;
		}
		break;
	case SOUND_ON:
		soundTo(now());
		wsgOn(&board.wsg, on);
		break;
	case FLIP: board.flip = on; break;
	case LOCK: arcCoinLocks(~0u, on ? 0 : ~0u); break;
	case PALETTE: board.palette = on; break;
	case LOOKUP: board.lookup = on; break;
	case TILE_BANK: board.tileBank = on; break;
	case SPRITE_BANK: board.spriteBank = on; break;
	case BOTH_BANKS: board.tileBank = board.spriteBank = on; break;
	case OVER: board.over = on; break;
	default: break;
	}
}

static void latchWrite(enum Outputs latch, unsigned which, uint8_t data) {
	wire(outputs[latch][which & 7], data & 1);
	if (latch == hw.m->latch) {
		board.latch = (uint8_t) ((board.latch & ~(1u << (which & 7))) | (data & 1u) << (which & 7));
	}
}

// Two of maketrax's reads give a number that depends on how often it has asked. MAME's tables of them are from watching the board.
static void guardWrite(uint8_t data) {
	board.guardOff = !(data & 1);
	if (data & 1) {
		if (++board.guardCount >= 0x3C) {
			board.guardCount = 0;
			board.guardPlace = (uint8_t) ((board.guardPlace + 1) % 0x1E);
		}
	} else {
		board.guardCount = board.guardPlace = 0;
	}
}

static uint8_t guardRead(unsigned low) {
	static const uint8_t first[0x1E] = {
		0x00, 0xC0, 0x00, 0x40, 0xC0, 0x40, 0x00, 0xC0, 0x00, 0x40, 0x00, 0xC0, 0x00, 0x40, 0xC0,
		0x40, 0x00, 0xC0, 0x00, 0x40, 0x00, 0xC0, 0x00, 0x40, 0xC0, 0x40, 0x00, 0xC0, 0x00, 0x40,
	};
	static const uint8_t second[0x1E] = {
		0x1F, 0x3F, 0x2F, 0x2F, 0x0F, 0x0F, 0x0F, 0x3F, 0x0F, 0x0F, 0x1C, 0x3C, 0x2C, 0x2C, 0x0C,
		0x0C, 0x0C, 0x3C, 0x0C, 0x0C, 0x11, 0x31, 0x21, 0x21, 0x01, 0x01, 0x01, 0x31, 0x01, 0x01,
	};
	uint8_t const switches = port(2) & 0x3F;
	unsigned const at = low & 0x3F;
	if (hw.guard == MBRUSH) {
		switch (low - 0x80) {
		case 0x00: case 0x04: case 0x07: case 0x0E: case 0x0F: return 0xC0 | switches;
		case 0x40: case 0x41: case 0x47: case 0x49: case 0x4D: case 0x5D: return 0x00;
		case 0x42: case 0x43: case 0x46: case 0x4C: case 0x50: return 0x02;
		case 0x7F: return 0x10;
		default: return switches;
		}
	}
	if (low < 0xC0) {
		return switches | (!board.guardOff ? first[board.guardPlace] : at == 0x01 || at == 0x04 ? 0x40 : at == 0x05 || at == 0x0E || at == 0x10 ? 0xC0 : 0);
	}
	return !board.guardOff ? second[board.guardPlace] : at == 0x00 ? 0x1F : at == 0x09 ? 0x30 : at == 0x0C ? 0x00 : 0x20;
}

static uint8_t chance(void) {  // (MAME's, so that comparisons with it stay in step)
	board.random = 1664525 * board.random + 1013904223;
	return (uint8_t) (board.random >> 16);
}

static uint8_t commonRead(unsigned low) {
	unsigned const n = low >> 6;
	switch (hw.m->map) {
	case ALIBABA:
		if (n == 3) {
			return low == 0xC0 ? chance() & 0x0F : low == 0xC1 ? board.dialCount >= 24 : OPEN_BUS;
		}
		break;
	case CLUBPACM: case MSPACTWIN:
		if (n == 3) {
			return board.kept;
		}
		if (hw.shared && n < 2) {
			unsigned const first = board.latch & 0x20 ? 0x0F : *hw.stick[0], second = board.latch & 0x10 ? 0x0F : *hw.stick[1];
			return (uint8_t) ((port(n) & 0xF0) | (first & second & 0x0F));
		}
		break;
	case MSCHAMP:
		if (n == 3) {
			return 0;
		}
		break;
	default:
		break;
	}
	if (hw.guard && n >= 2) {
		return guardRead(low);
	}
	return hw.seconds && low - 0x4D < 0x23 ? (uint8_t) ((port(1) & 0xEF) | ((low - 0x4D) & 1) << 4) : port(n);
}

static void commonWrite(unsigned low, uint8_t data) {
	if (low < 0x40) {
		if (hw.guard == MAKETRAX && (low & 7) == 4) {
			guardWrite(data);
		}
		latchWrite(hw.m->latch, low, data);
	} else if (low < 0x60) {
		wsgTell(low - 0x40, data);
	} else if (low < 0x70) {
		if (hw.m->map != ROCKTRV2 && hw.m->map != BIGBUCKS) {  // (these two have no sprites)
			board.places[low - 0x60] = data;
		}
	} else if (low >= 0x80 && low < 0xC0) {
		board.kept = data;
	} else if (low >= 0xC0) {
		board.quiet = 0;
	}
}

static void birdiyWrite(unsigned low, uint8_t data) {
	if (low < 0x40) {
		latchWrite(hw.m->latch, low, data);
	} else if (low >= 0x80 && low < 0xA0) {
		wsgTell(low - 0x80, data);
	} else if (low >= 0xA0 && low < 0xB0) {
		board.places[low - 0xA0] = data;
	} else if (low >= 0xC0) {
		board.quiet = 0;
	}
}

static void alibabaWrite(unsigned low, uint8_t data) {
	if (low < 0x40) {
		if (low & 7) {
			latchWrite(hw.m->latch, low, data);
		} else {
			board.quiet = 0;
		}
	} else if (low < 0x50) {
		wsgTell(low - 0x40, data);
	} else if (low < 0x60) {
		board.places[low - 0x50] = data;
	} else if (low < 0x70) {
		wsgTell(low - 0x50, data);
	} else if (low >= 0x80 && low < 0xC0) {
		if ((board.dial ^ data) & 1) {
			board.dialCount = board.dialFrames = 0;
		}
		board.dial = data;
	} else if (low >= 0xC0 && low < 0xC8) {
		latchWrite(OUT_ALIBABA2, low, data);
	}
}

static void jrpacmanWrite(unsigned low, uint8_t data) {
	if (low >= 0x70 && low < 0x78) {
		latchWrite(OUT_JRPACMAN2, low, data);
	} else if (low == 0x80) {
		board.scroll = data;
	} else if (low < 0x08 || (low >= 0x40 && low < 0x70) || low == 0xC0) {
		commonWrite(low, data);
	}
}

static void pengoWrite(unsigned low, uint8_t data) {
	if (low < 0x20) {
		wsgTell(low, data);
	} else if (low < 0x30) {
		board.places[low - 0x20] = data;
	} else if (low == 0x30 && hw.m->map == JRPACMBL) {
		board.scroll = data;
	} else if (low >= 0x40 && low < 0x48) {
		latchWrite(hw.m->latch, low, data);
	} else if (low == 0x70) {
		board.quiet = 0;
	}
}

// An address in any of these eight bytes, read or written, has mspacman's added board step aside or come back.
static void trap(uint16_t at) {
	static const uint16_t aways[] = { 0x0038, 0x03B0, 0x1600, 0x2120, 0x3FF0, 0x8000, 0x97F0 };
	unsigned const eight = at & ~7u;
	if (eight == 0x3FF8) {
		bankTo(1);
	}
	for (unsigned i = 0; i < sizeof(aways) / sizeof(aways[0]); i++) {
		if (aways[i] == eight) {
			bankTo(0);
		}
	}
}

// cannonbp's block of resin with a chip in it, of which only this much is known
static uint8_t blockRead(unsigned at) {
	switch (at) {
	case 1:
		if (board.bits) {
			return (uint8_t) (0x46 >> --board.bits << 7);
		}
		return 0xFF;
	case 4:
		board.bits = 8;
		return 0;
	case 0x107:
		return 0x40;
	default:
		return 0;
	}
}

static uint8_t readOther(uint16_t at) {
	unsigned const page = at >> 8, low = at & 0xFF;
	switch (hw.m->map) {
	case NUMCRASH: case BIGBUCKS: case JRPACMAN:
		return page == 0x50 ? commonRead(low) : 0;
	case ROCKTRV2:
		if (page == 0x5F) {
			return low == 0xFF ? port(3) : (low & 0xF3) == 0xE0 ? board.answers[low >> 2 & 3] >> 4 : 0;
		}
		return page == 0x50 ? commonRead(low) : 0;
	case PENGOJPM: case PENGO: case JRPACMBL:
		return page == 0x90 ? commonRead(low) : 0;
	case CANNONBP:
		if (at >= 0x3000 && at < 0x4000) {
			return blockRead(at & 0xFFF);
		}
		break;
	case MSPACMAN:
		if (!(at & 0x4000)) {
			trap(at);
			return (board.bank ? hw.decoded : hw.rom)[at];
		}
		break;
	default:
		break;
	}
	if ((at & 0x5000) == 0x5000) {
		return commonRead(low);
	}
	return (at & 0x5C00) == 0x4800 && hw.m->map != BIRDIY ? OPEN_BUS : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const page = at >> 8, low = at & 0xFF;
	bool const registers = (at & 0x5000) == 0x5000;
	switch (hw.m->map) {
	case NUMCRASH:
		if (page == 0x50) {
			commonWrite(low, data);
		}
		return;
	case BIGBUCKS:
		if (at == 0x6000) {
			board.questions = data;
		} else if (page == 0x50) {
			commonWrite(low, data);
		}
		return;
	case ROCKTRV2:
		if (page == 0x5F) {
			if (low >= 0xE0 && low < 0xE4) {
				board.answers[low - 0xE0] = data;
			} else if (low == 0xF0) {
				board.questions = data;
				lay();
			}
		} else if (page == 0x50) {
			commonWrite(low, data);
		}
		return;
	case JRPACMAN:
		if (page == 0x50) {
			jrpacmanWrite(low, data);
		}
		return;
	case PENGOJPM:
		if (page == 0x90) {
			commonWrite(low, data);
		}
		return;
	case PENGO: case JRPACMBL:
		if (page == 0x90) {
			pengoWrite(low, data);
		}
		return;
	case MSPACMAN:
		if (!(at & 0x4000)) {
			trap(at);
		}
		break;
	case WIDEL:
		if (at == 0x5103) {          // (one of its games tells the watchdog so, and writes to no other place that does)
			board.quiet = 0;
			return;
		}
		break;
	case MSPACTWIN:
		if ((at & 0x7C00) == 0x4000) {
			drawNow();
			board.maps[at & 0x3FF] = data;
			return;
		}
		if (registers && low < 0x40 && page != 0x50) {
			return;
		}
		break;
	case SUPERABC:
		if (registers && (low & 0xC3) == 0x02) {
			board.tileBank = board.spriteBank = data >> 4 & 7;
			bankTo(board.tileBank);
			return;
		}
		break;
	default:
		break;
	}
	if (registers) {
		switch (hw.m->map) {
		case ALIBABA: alibabaWrite(low, data); break;
		case BIRDIY: birdiyWrite(low, data); break;
		default: commonWrite(low, data); break;
		}
	}
}

static uint8_t in(uint16_t at) {
	unsigned const low = at & 0xFF;
	switch (hw.m->map) {
	case CRUSHS:
		return low == 1 ? psgRead(&board.psg, &wiring) : low == 2 ? (uint8_t) *hw.switches[0] : 0;
	case EPOS:                 // any read of a port turns its counter, which way by the address
		board.count = (board.count + (at & 1 ? 0x0F : 1)) & 0x0F;
		if (board.count >= 8 && board.count < 12) {
			bankTo(board.count & 3);
		}
		return 0;
	case MSCHAMP:
		return low ? 0 : board.chosen ? board.choice : port(3) & 7;
	case BIGBUCKS: {
		uint32_t const from = (uint32_t) board.questions << 16 | (at ^ 0xFFFFu);
		return from < hw.questions->size ? hw.questions->data[from] : 0;
	}
	default:
		return 0;
	}
}

static uint8_t vectorOf(uint8_t data) {  // (copies with another address for the interrupt's routine: their boards turn the number round)
	switch (hw.m->vectors) {
	case PIRANHA: return data == 0xFA ? 0x78 : data;
	case NMOUSE: return data == 0xBF ? 0x3C : data == 0xC6 ? 0x40 : data;
	case MSPACII: return data == 0xFB ? 0xFE : data;
	default: return data;
	}
}

static void out(uint16_t at, uint8_t data) {
	unsigned const low = at & 0xFF;
	switch (hw.m->sound) {
	case ONE_PSG: {
		unsigned const first = hw.m->map == CRUSHS ? 0 : 6;
		if (low == first) {
			psgTell(data);
		} else if (low == first + 1) {
			psgAddress(&board.psg, data);
		}
		return;
	}
	case TWO_SN:
		if (low == 1 || low == 2) {
			snTell(low - 1, data);
		}
		return;
	default:
		break;
	}
	if (hw.m->map == MSCHAMP && low >> 1 == 8) {
		board.chosen = low & 1, board.choice = data;
	} else if (hw.m->vectors != FIXED && (!low || hw.m->vectors == MSPACII)) {
		board.cpu.vector = vectorOf(data);
	}
}

static void again(int64_t at) {            // bigbucks: an interrupt every so often
	(void) at;
	board.cpu.irq |= board.asks;
	board.due += ASKS_AGAIN;
	board.cpu.event = arcCycles(&board.clock, (uint64_t) board.due);
}

// --- The 2650's side ---

static uint8_t smallRead(uint16_t at) {
	unsigned const place = at & 0x1FFF;
	return place >> 8 == 0x15 && place < 0x15C0 ? port(place >> 6 & 3) : 0;
}

static void smallWrite(uint16_t at, uint8_t data) {
	unsigned const place = at & 0x1FFF, low = at & 0xFF;
	switch (place >> 8) {
	case 0x10: case 0x11: case 0x12: case 0x13:
		board.maps[MAP + (place & 0x1F)] = data;
		break;
	case 0x14:
		board.more[low] = data;
		break;
	case 0x15:
		if (low < 0x08) {
			latchWrite(hw.m->latch, low, data);
		} else if (low >= 0x60 && low < 0x70) {
			board.places[low - 0x60] = data;
		} else if (low == 0xC0) {
			board.quiet = 0;
		} else if (low == 0xC7 && hw.romSize >= 0x10000) {
			bankTo(data & 1);
		}
		break;
	default:
		break;
	}
}

// Something on the added board moves while the processor's flag output is on: its programs look at port 1 twice and go on only if it has changed,
// and if it hasn't while the flag was off. What it is isn't known.
static uint8_t smallIn(uint8_t which) {
	if (which != 1) {              // (their sound routines read port 0 to let time pass)
		return 0;
	}
	board.swings = board.flag && !board.swings;
	return board.swings;
}

static void smallOut(unsigned which, uint8_t data) {
	if (which == ARC_2650_DATA) {
		snTell(0, data);
	}
}

static void smallTaken(void) {
	board.small.irq = 0;
}

static bool smallSense(void) {             // off in the blank
	return now() >= SMALL_BLANK;
}

static void smallFlag(bool on) {
	board.flag = on, board.swings = 0;
}

// --- Starting ---

static void clocksSet(void) {
	static const uint32_t steps[][2] = {   // the steps of the sound a second, and what they are multiplied by to be whole
		[WSG] = { WSG_HERTZ, 1 }, [ONE_PSG] = { OTHER_HERTZ, PSG_CLOCKS }, [TWO_SN] = { OTHER_HERTZ, SN_CLOCKS }, [ONE_SN] = { CPU_HERTZ, SN_CLOCKS },
	};
	board.clock.hertz = (uint64_t) (small() ? SMALL_HERTZ : CPU_HERTZ) * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.stepClock.hertz = steps[hw.m->sound][0], board.stepClock.base = (uint64_t) BASE_HERTZ * steps[hw.m->sound][1];
}

static unsigned banks(void) {              // that board.bank picks one of
	switch (hw.m->map) {
	case EPOS: return 4;
	case MSPACMAN: case MSCHAMP: return 2;
	case SUPERABC: return hw.romSize / 0x10000;
	case SMALL: return hw.romSize / 0x8000;
	default: return 1;
	}
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arc2650Loaded(&board.small);
	clocksSet();
	board.clock.rest %= board.clock.base, board.stepClock.rest %= board.stepClock.base;
	wsgLoaded(&board.wsg);
	psgLoaded(&board.psg);
	snLoaded(&board.sn[0]);
	snLoaded(&board.sn[1]);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&others);
	board.due = board.due < 0 || board.due > ASKS_AGAIN ? ASKS_AGAIN : board.due;
	board.asks &= 1, board.line &= 1, board.flip &= 1, board.palette &= 1, board.lookup &= 1, board.tileBank &= 7, board.spriteBank &= 7, board.over &= 1;
	board.bank = (uint8_t) (board.bank % banks());
	board.count &= 0x0F, board.guardOff &= 1, board.guardPlace %= 0x1E, board.bits &= 0x0F, board.chosen &= 1;
	board.dialCount &= 0x1F, board.dialFrames &= 0x3F, board.flag &= 1, board.swings &= 1, board.late &= 1;
	drawnX = 0, drawnY = 0;
	lay();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.dial);
}

static bool tilesLoad(const struct ArcMemory* from) {
	enum Map const map = hw.m->map;
	uint32_t const half = from->size / 2;
	uint32_t const start = map == SMALL ? 0x4000 : map == SUPERABC ? 0x8000 : map == PENGO || map == JRPACMAN || map == JRPACMBL ? 0x2000 : 0x1000;  // the sprites'
	if (start > half) {
		return false;
	}
	struct ArcLayout cells = { 8, 8, 2, half / 16, 128, { 0, 4 }, { 64, 65, 66, 67, 0, 1, 2, 3 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout objects = { 16, 16, 2, half / 64, 512, { start * 8, start * 8 + 4 },
		{ 64, 65, 66, 67, 128, 129, 130, 131, 192, 193, 194, 195, 0, 1, 2, 3 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 256, 264, 272, 280, 288, 296, 304, 312 } };
	if (!strcmp(hw.m->name, "crush4")) {  // the two halves of a dot's number in ROMs of their own
		cells.count = half / 32, objects.count = half / 128;
		cells.plane[0] = half * 8, cells.plane[1] = 4;
		objects.plane[0] = (half + start) * 8, objects.plane[1] = start * 8 + 4;
	}
	const struct ArcMemory* const face = hw.m->map == ALIBABA ? arcMemory("gfx2") : NULL;
	if (face) {
		struct ArcLayout dial = { 24, 16, 2, face->size / 128, 512, { face->size * 4, 0 }, { 0 }, { 0 } };
		for (unsigned i = 0; i < 24; i++) {
			dial.x[i] = (2 - i / 8) * 64 + 7 - i % 8;
		}
		for (unsigned i = 0; i < 16; i++) {
			dial.y[i] = (i < 8 ? 256 : 0) + i % 8 * 8;
		}
		if (!arcTilesLoad(&hw.dial, face, &dial)) {
			return false;
		}
	}
	return arcTilesLoad(&hw.tiles, from, &cells) && arcTilesLoad(&hw.sprites, from, &objects);
}

static void colorsLoad(const uint8_t* proms) {
	struct ArcWire const wires[2] = { { 3, { 1000, 470, 220 }, 0, 0 }, { 2, { 470, 220 }, 0, 0 } };
	uint8_t levels[2][256];
	arcWires(wires, 2, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = proms[i];
		unsigned const green = hw.crossed ? levels[1][c >> 6] : levels[0][c >> 3 & 7], blue = hw.crossed ? levels[0][c >> 3 & 7] : levels[1][c >> 6];
		hw.colors[i] = (uint32_t) levels[0][c & 7] << 16 | green << 8 | blue;
	}
	for (unsigned set = 0; set < SETS; set++) {
		for (unsigned dot = 0; dot < 4; dot++) {
			unsigned const color = proms[COLORS + ((set * 4 + dot) & 0xFF)] & 0x0F;
			uint16_t const pen = (uint16_t) (color | (set & 0x40) >> 2);
			hw.pens[0][set][dot] = pen, hw.pens[1][set][dot] = color ? pen : ARC_CLEAR, hw.pens[2][set][dot] = dot ? pen : ARC_CLEAR;
		}
	}
}

static bool load(char* problem, size_t size) {
	const char *const machine = arcGame.set->machine, *const init = arcGame.set->init;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx1"), *const proms = arcMemory("proms"), *const waves = arcMemory("namco");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.m = strcmp(machine, machines[i].name) ? hw.m : &machines[i];
	}
	hw.questions = arcMemory("user1");
	hw.crossed = !strcmp(machine, "woodpek_rbg");
	bool const asks = hw.m && (hw.m->map == ROCKTRV2 || hw.m->map == BIGBUCKS);
	if (!hw.m || !program || program->size < (small() ? 0x8000 : hw.m->map == SUPERABC ? 0x80000 : 0x10000) || !tiles || !proms || proms->size < 0x120
		|| (hw.m->sound == WSG && (!waves || waves->size < 0x100)) || (asks && !hw.questions)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	pacmanRoms(machine, init, hw.decoded);
	if (!tilesLoad(tiles)) {
		unload();
		snprintf(problem, size, "There is no memory for this set's tiles");
		return false;
	}
	colorsLoad(proms->data);
	hw.rom = program->data, hw.romSize = program->size, hw.waves = waves ? waves->data : NULL;
	for (unsigned i = 0; i < 4; i++) {
		hw.port[i] = tags[hw.m->ports][i] ? arcPort(tags[hw.m->ports][i]) : NULL;
	}
	hw.stick[0] = arcPort("P1"), hw.stick[1] = arcPort("P2"), hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	hw.guard = !strcmp(init, "maketrax") ? MAKETRAX : !strcmp(init, "mbrush") ? MBRUSH : NO_GUARD;
	hw.seconds = !strcmp(init, "mspacii"), hw.shared = hw.m->map == CLUBPACM && !*init;
	hw.lower = hw.m->map != PENGO && hw.m->map != BIRDIY;
	hw.sprites0 = small() ? 0x3F0 : hw.m->map == ALIBABA ? 0x6F0 : 0x7F0;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.event = again;
	memset(&smallBus, 0, sizeof(smallBus));
	smallBus.readOther = smallRead, smallBus.writeOther = smallWrite, smallBus.in = smallIn, smallBus.outOwn = smallOut;
	smallBus.acknowledge = smallTaken, smallBus.sense = smallSense, smallBus.flag = smallFlag;
	wiring = (struct PsgWiring) { .steps = PSG_STEPS, .in = hw.m->map == CRUSHS ? switchesIn : NULL };

	canvas.width = small() ? SMALL_WIDTH : WIDTH;
	arcOutput.width = small() || hw.m->sound == TWO_SN ? SMALL_WIDTH : WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	if (hw.m->map == SUPERABC) {
		arcKept = (struct ArcKept) { board.ram, KEPT };
	}
	uint32_t const maps = hw.m->map == PENGO || hw.m->map == JRPACMBL || hw.m->map == PENGOJPM ? 0x8000 : small() ? 0x1800 : 0x4000;
	uint8_t* const ram = board.ram + (small() ? 0 : MAP);
	arcWork = (struct ArcWork) { ram, MAP, small() ? 0x1C00 : maps + 0xC00 };
	arcWatched[0] = (struct ArcWork) { ram, MAP - 0x10, arcWork.address };
	arcWatched[1] = (struct ArcWork) { ram + MAP - 0x10, 0x10, arcWork.address + MAP - 0x10 };
	arcWatched[2] = (struct ArcWork) { board.maps, MAP, maps };
	arcWatched[3] = (struct ArcWork) { board.maps + MAP, MAP, small() ? 0x1000 : maps + MAP };
	arcWatched[4] = (struct ArcWork) { board.places, sizeof(board.places), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&others);
	return true;
}

// --- Running ---

static void reset(void) {                  // its RAM stays as it is
	if (small()) {
		arc2650Reset(&board.small);
	} else {
		arcZ80Reset(&board.cpu);
	}
	board.quiet = 0;
	for (unsigned i = 0; i < 8; i++) {
		latchWrite(hw.m->latch, i, 0);
		if (hw.m->map == ALIBABA) {
			latchWrite(OUT_ALIBABA2, i, 0);
		} else if (hw.m->map == JRPACMAN) {
			latchWrite(OUT_JRPACMAN2, i, 0);
		}
	}
	board.guardCount = board.guardPlace = board.guardOff = 0;
	switch (hw.m->map) {
	case EPOS:
		board.count = *hw.m->name == 't' ? 0x0A : *hw.m->name == 'a' ? 0x0B : 0x09;
		bankTo(board.count & 3);
		break;
	case MSCHAMP:
		bankTo(port(3) >> 3 & 1);
		break;
	case SUPERABC:
		board.tileBank = board.spriteBank = 0;
		bankTo(0);
		break;
	default:
		break;
	}
}

static void power(void) {
	static uint8_t kept[KEPT];
	memcpy(kept, board.ram, sizeof(kept));
	memset(&board, 0, sizeof(board));
	if (hw.m->map == SUPERABC) {
		memcpy(board.ram, kept, sizeof(kept));
	}
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = hw.m->vectors == FIXED ? 0xFF : 0;
	arc2650Power(&board.small);
	board.small.vector = SMALL_VECTOR;
	wsgPower(&board.wsg);
	psgPower(&board.psg);
	snPower(&board.sn[0]);
	snPower(&board.sn[1]);
	arcStreamSet(&notes, SOUND_RATE, SOUND_RATE, 1.0);
	arcStreamSet(&others, SOUND_RATE, SOUND_RATE, 1.0);
	switch (hw.m->sound) {
	case ONE_PSG:
		arcStreamSet(&notes, (double) OTHER_HERTZ / PSG_CLOCKS / PSG_STEPS, SOUND_RATE, hw.m->map == CRUSHS ? 0.375 : 0.25);
		break;
	case TWO_SN:
		arcStreamSet(&notes, (double) OTHER_HERTZ / SN_CLOCKS / SN_STEPS, SOUND_RATE, 0.75);
		arcStreamSet(&others, (double) OTHER_HERTZ / SN_CLOCKS / SN_STEPS, SOUND_RATE, 0.75);
		break;
	case ONE_SN:
		arcStreamSet(&notes, (double) CPU_HERTZ / SN_CLOCKS / SMALL_SN_STEPS, SOUND_RATE, 0.75);
		break;
	default:
		break;
	}
	board.random = 0x9D14ABD7;
	board.due = ASKS_AGAIN;
	board.bank = hw.m->map == MSPACMAN;
	lay();
	reset();
	drawnX = 0, drawnY = 0;
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (++board.quiet >= PATIENCE) {
		reset();
	}
	if (small()) {
		board.small.irq = 1;
	} else if (hw.m->map == DREMSHPR) {
		board.cpu.nmi |= board.asks && !board.line;
		board.line |= board.asks;
	} else {
		board.cpu.irq |= board.asks;
	}
	if (hw.m->map == ALIBABA) {
		board.dialFrames = (board.dialFrames + 1) & 0x3F;
		board.dialCount = (board.dialCount + (!board.dialFrames && board.dial & 1)) & 0x1F;
	}
}

static void frame(void) {
	clocksSet();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	int64_t const cycles = arcCycles(&board.clock, TICKS_FRAME), until = blankCycles(&board.clock, TICKS_FRAME, BASE_HERTZ / 3);
	running = true;
	if (small()) {
		arc2650Run(&board.small, &smallBus, until);
	} else {
		if (hw.m->map == BIGBUCKS) {
			board.cpu.event = arcCycles(&board.clock, (uint64_t) board.due);
		}
		arcZ80Run(&board.cpu, &bus, until);
	}
	running = false;
	soundTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * SOUNDS];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, SOUNDS);
	if (hw.m->sound == TWO_SN) {
		arcStreamMix(&others, sums, SOUNDS);
	}
	arcSoundFinish(sums, SOUNDS);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	arcClockFrame(&board.clock, TICKS_FRAME);
	arcZ80Frame(&board.cpu, small() ? 0 : cycles);
	arc2650Frame(&board.small, small() ? cycles : 0);
	board.due -= hw.m->map == BIGBUCKS ? TICKS_FRAME : 0;
	wsgFrame(&board.wsg, hw.m->sound == WSG ? steps : 0);
	psgFrame(&board.psg, hw.m->sound == ONE_PSG ? steps : 0);
	snFrame(&board.sn[0], hw.m->sound >= TWO_SN ? steps : 0);
	snFrame(&board.sn[1], hw.m->sound == TWO_SN ? steps : 0);
}

static void mode(void) {
}

const struct ArcBoard pacmanBoard = { "Namco's maze board of 1980 and what was made of it", load, unload, power, frame, mode };
