/* Copyright (c) Manuel Abadia, Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/skykid.cpp, pacland.cpp and baraduke.cpp (BSD-3-Clause). */

// Namco's boards of 1984 and 1985 with a 6809 and a 63701, which share the memory of the sound chip of eight voices: the 63701 reads the sticks and plays the
// sounds. skykid's shows a map, sprites and characters; pacland's two maps, with sprites that go behind parts of them by their colors; baraduke's three maps.

#include "skykid.h"
#include "cus4x.h"
#include "turns.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../tiles.h"
#include "../wsg8.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, OTHER, CPUS };
enum Kind { SKYKID, PACLAND, BARADUKE };
enum {
	DOTS = 6144000, LINE = 384, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224, SEEN = 16,   // SEEN: the first line on baraduke's and pacland's
	UNITS = 5, FRAME_UNITS = FRAME * UNITS, CYCLE = 4 * UNITS, CYCLES = FRAME / 4,                         // units (turns.h) to a dot
	SAMPLE = DOTS / WSG8_RATE, SAMPLES = FRAME / SAMPLE,             // dots to a sample
	SLICE = DOTS / 6000 * UNITS, MIXED = DOTS / 50 * UNITS,          // MAME: the longest turn, and when it mixes its sound
	PATIENCE = 182,                                                  // the dog's: blanks in three seconds
	RAM = 0x2000, OWN = 0x800, TEXT = 0x800, COLORS = 2048,
};
enum { LATE_CLEAR, LATE_HOLD };                                     // what happens later: an interrupt's line, and a reset

static struct {
	struct Arc6809 cpu;
	struct Arc6801 other;
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Wsg8 wsg;
	struct Cus4x maps;             // baraduke's
	int64_t mixes;                 // when MAME's sound comes next
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	uint8_t ram[RAM + TEXT];       // from the main one's 2000 on, or 0000 on pacland's; baraduke's sprites from 0000 on, and then its characters
	uint8_t shapes[0x1800], own[OWN];
	uint16_t scroll[2];
	uint8_t asks[CPUS];            // who is called at the blank
	uint8_t bank, palette, flipped, priority, chosen, copies, quiet, kicked, late, spare[5];
} board;
static struct {
	enum Kind kind;
	const uint8_t* rom;
	uint32_t banks;
	const uint32_t* in[7];
	struct ArcTiles tiles[2], sprites;
	struct Cus4xView view;
	uint16_t pens[2][512][4];      // of the characters (0) and of the map behind them (1)
	uint16_t shapes[3][128][16];   // the sprites' colors: all; pacland's first go before everything, and its last again before the high characters
	uint32_t colors[COLORS];
	int64_t hair;
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus bus;
static struct Arc6801Bus otherBus;
static struct ArcStream voices;
static unsigned running;           // which processor

static int64_t units(void) {       // when the instruction began
	return (running == MAIN ? board.cpu.clock : board.other.clock) * CYCLE * 100 / arcCpuPercent;
}

static void late(unsigned what, uint8_t data) {  // the others have to come as far first
	laterAdd(&board.later, units(), what, data);
	if (running == MAIN) {
		arc6809Stop();
	} else {
		arc6801Stop();
	}
}

static void soundNow(void) {
	int64_t const at = units() / UNITS / SAMPLE;
	wsg8To(&board.wsg, &hw.waves, at > SAMPLES ? SAMPLES : at, &voices);
}

static uint8_t voicesRead(uint16_t at) {
	soundNow();
	return wsg8Read(&board.wsg, &hw.waves, at);
}

static void voicesWrite(uint16_t at, uint8_t data) {
	if (wsg8Heard(&hw.waves, at & 0x3FF)) {
		soundNow();
	}
	wsg8Write(&board.wsg, &hw.waves, at, data);
}

static void kick(void) {
	board.quiet = 0, board.kicked = 1;
}

// --- The 6809's bus ---

static void bankSet(void) {
	arc6809Map(&bus, hw.kind == PACLAND ? 0x4000 : 0x0000, hw.kind == PACLAND ? 0x5FFF : 0x1FFF, hw.rom + 0x10000 + board.bank % hw.banks * 0x2000, NULL);
}

static uint8_t mainRead(uint16_t at) {
	if ((at & 0xFC00) == (hw.kind == BARADUKE ? 0x4000 : 0x6800)) {
		return voicesRead(at);
	}
	if (hw.kind != BARADUKE && at >> 11 == 0x7800 >> 11) {
		kick();
	}
	return 0;
}

static void baradukeWrite(uint16_t at, uint8_t data) {
	if (at < 0x2000) {                    // (the last page of the sprites)
		board.ram[at] = data;
		board.copies |= at == 0x1FF2;
	} else if ((at & 0xFC00) == 0x4000) {
		voicesWrite(at, data);
	} else if (at == 0x8000) {
		kick();
	} else if (at == 0x8800) {
		late(LATE_CLEAR, MAIN);
	} else if ((at & 0xFFF8) == 0xB000) {
		cus4xMove(&board.maps, at >> 2 & 1, at & 3, data);
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	bool const upper = at & 0x800;        // (most of what it switches, it does by the address)
	if ((at & 0xFC00) == 0x6800) {
		voicesWrite(at, data);
		return;
	}
	switch (at >> 12) {
	case 7:
		board.asks[MAIN] = !upper;
		if (upper) {
			late(LATE_CLEAR, MAIN);
		}
		break;
	case 8: late(LATE_HOLD, upper); break;
	case 9:
		if (hw.kind == PACLAND) {
			board.flipped = !upper;
		} else {
			board.bank = !upper;
			bankSet();
		}
		break;
	case 0xA:
		if (hw.kind == SKYKID && at < 0xA002) {
			board.flipped = at & 1, board.priority = data;
		}
		break;
	case 3:
		if (hw.kind == PACLAND && (at & 0xFFFE) == 0x3800) {
			board.scroll[0] = (uint16_t) (data | (at & 1) << 8);
		} else if (hw.kind == PACLAND && (at & 0xFFFE) == 0x3A00) {
			board.scroll[1] = (uint16_t) (data | (at & 1) << 8);
		} else if (hw.kind == PACLAND && at == 0x3C00) {
			board.bank = data & 7, board.palette = data >> 3 & 3;
			bankSet();
		}
		break;
	case 6:
		if (hw.kind == SKYKID && at >> 8 == 0x60) {
			board.scroll[1] = at & 0xFF;
		} else if (hw.kind == SKYKID && at >> 9 == 0x62 >> 1) {
			board.scroll[0] = at & 0x1FF;
		}
		break;
	default: break;
	}
}

// --- The 63701's bus ---

static uint8_t port(unsigned which) {
	return (uint8_t) *hw.in[which];
}

static uint8_t otherRead(uint16_t at) {
	if ((at & 0xFC00) == 0x1000) {
		return voicesRead(at);
	}
	if (hw.kind == PACLAND && (at & 0xFFFC) == 0xD000) {   // two switches or sticks at a time, one half of each
		unsigned const shift = at & 1 ? 4 : 0, first = at & 2;
		return (uint8_t) ((port(first) << shift & 0xF0) | (port(first + 1) >> (4 - shift) & 0x0F));
	}
	return at >> 11 == 0xC000 >> 11 ? board.own[at & (OWN - 1)] : 0;
}

static void otherWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFC00) == 0x1000) {
		voicesWrite(at, data);
	} else if (at >> 11 == 0xC000 >> 11) {
		board.own[at & (OWN - 1)] = data;
	} else if (hw.kind != BARADUKE && at >> 13 == 1) {
		kick();
	} else if (hw.kind != BARADUKE && at >> 14 == 1) {
		board.asks[OTHER] = !(at & 0x2000);
		if (at & 0x2000) {
			late(LATE_CLEAR, OTHER);
		}
	}
}

static uint8_t portIn(unsigned which) {
	if (which) {
		return 0xFF;
	}
	if (hw.kind == PACLAND) {
		return port(4);
	}
	uint8_t const a = port(hw.kind == SKYKID), b = port(hw.kind != SKYKID);   // the switches, of which skykid's first are the second ones
	switch (board.chosen) {
	case 0: return a >> 3;
	case 1: return (uint8_t) ((a & 7) << 2 | b >> 6);
	case 2: return b >> 1 & 0x1F;
	case 3: return (uint8_t) ((b & 1) << 4 | (port(2) & 0x0F));
	case 4: case 5: case 6: return port(board.chosen - 1u);
	default: return 0xFF;
	}
}

static void portOut(unsigned which, uint8_t data, uint8_t driven) {
	(void) driven;
	if (which == 0 && hw.kind == PACLAND) {
		arcCoinLocks(3, data & 1 ? 3 : 0);
	} else if (which == 0 && (data & 0xE0) == 0x60) {
		board.chosen = data & 7;
	} else if (which == 0 && (data & 0xE0) == 0xC0) {
		arcCoinLocks(3, data & 1 ? 0 : 3);
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT], fronts[WIDTH * HEIGHT], others[WIDTH * HEIGHT], tops[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 }, front = { fronts, WIDTH, HEIGHT, 0, 0, 0, 0 }, other = { others, WIDTH, HEIGHT, 0, 0, 0, 0 };
static struct ArcCanvas top = { tops, WIDTH, HEIGHT, 0, 0, 0, 0 };

enum { ALL = -1 };
static void charsShow(int only, int without) {        // 36 by 28 characters, of which the outer columns are the memory's first and last lines
	const uint8_t* const from = &board.ram[RAM];
	for (int column = 0; column < 36; column++) {
		int const inner = column - 2;
		for (int row = 0; row < 28; row++) {
			unsigned const at = (unsigned) (inner & 0x20 ? row + 2 + ((inner & 31) << 5) : inner + ((row + 2) << 5));
			unsigned const tile = from[at];
			if (hw.kind == SKYKID && ((only != ALL && (int) (tile >> 4) != only) || (int) (tile >> 4) == without)) {
				continue;
			}
			bool const turned = board.flipped && hw.kind == BARADUKE;                      // (skykid has more characters that are upside down)
			const uint16_t* const pens = hw.pens[0][hw.kind == SKYKID ? from[at + 0x400] & 63 : from[at + 0x400] << 2 & 0x1FF];
			arcDraw(&canvas, &hw.tiles[0], tile | (board.flipped && hw.kind == SKYKID ? 0x100 : 0), pens, turned, turned,
				8 * (board.flipped ? 35 - column : column), 8 * (board.flipped ? 27 - row : row));
		}
	}
}

// Up to four of 16 by 16 dots each: skykid's and pacland's
static void shapesShow(struct ArcCanvas* to, unsigned colors) {
	const uint8_t *const a = &board.shapes[0x780], *const b = a + 0x800, *const d = b + 0x800;
	for (unsigned i = 0; i < 0x80; i += 2) {
		int const wide = d[i] >> 2 & 1, high = d[i] >> 3 & 1;
		bool const flipX = d[i] & 1, flipY = d[i] >> 1 & 1;
		unsigned const tile = (a[i] | (d[i] & 0x80u) << 1) & ~(unsigned) (wide | high << 1);
		int const left = b[i + 1] + 0x100 * (d[i + 1] & 1) - 71;
		int const top = ((256 - b[i] - 7 - 16 * high) & 0xFF) - 32;
		for (int y = 0; y <= high; y++) {
			for (int x = 0; x <= wide; x++) {
				bool const turnX = flipX ^ board.flipped, turnY = flipY ^ board.flipped;
				unsigned const part = (unsigned) ((turnX ? wide - x : x) | (turnY ? high - y : y) << 1);
				arcDraw(to, &hw.sprites, tile + part, hw.shapes[colors][a[i + 1] & 63], turnX, turnY, left + 16 * x, top + 16 * y);
			}
		}
	}
}

static struct ArcCell cellOf(unsigned column, unsigned row) {   // skykid's map
	const uint8_t* const at = &board.ram[row << 6 | column];
	uint8_t const how = at[0x800];
	return (struct ArcCell) { at[0] | (how & 1u) << 8, hw.pens[1][(how >> 1 & 63) | (how & 1) << 6], false, false };
}

static struct ArcCell backOf(unsigned column, unsigned row) {   // pacland's map behind
	const uint8_t* const at = &board.ram[0x1000 | row << 7 | column << 1];
	uint32_t const tile = at[0] | (at[1] & 1u) << 8;
	return (struct ArcCell) { tile, hw.pens[1][(at[1] >> 1 & 31) + (tile >> 1 & 0xE0)], at[1] >> 6 & 1, at[1] >> 7 };
}

static unsigned wanted;
static struct ArcCell frontOf(unsigned column, unsigned row) {  // and the one before it, of which a part is before the sprites
	static const uint16_t clear[4] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	const uint8_t* const at = &board.ram[row << 7 | column << 1];
	uint32_t const tile = at[0] | (at[1] & 1u) << 8;
	return (struct ArcCell) { tile, (at[1] >> 5 & 1u) == wanted ? hw.pens[0][(at[1] >> 1 & 15) + (tile >> 1 & 0xF0)] : clear, at[1] >> 6 & 1, at[1] >> 7 };
}

static void skykidShow(void) {
	bool const turned = board.flipped;
	unsigned const x = turned ? 189u - (board.scroll[0] ^ 1u) : board.scroll[0] + 35u, y = turned ? 7u - board.scroll[1] : board.scroll[1] + 25u;
	arcMap(&canvas, &hw.tiles[1], 64, 32, x & 511, y & 255, turned, turned, cellOf);
	if (board.priority & 4) {              // some of the characters are behind the sprites
		charsShow(board.priority >> 4, ALL);
		shapesShow(&canvas, 0);
		charsShow(ALL, board.priority >> 4);
	} else {
		shapesShow(&canvas, 0);
		charsShow(ALL, ALL);
	}
}

static void landShow(unsigned which) {     // one half of the map in front, where no sprite is before everything
	bool const turned = board.flipped;
	arcCanvasStart(&other, ARC_CLEAR);
	wanted = which;
	for (unsigned band = 0; band < 3; band++) {      // the upper lines, with the score, stay where they are, and so does the lowest
		static const uint8_t ends[2][4] = { { 0, 24, 216, HEIGHT }, { 0, 8, 200, HEIGHT } };
		other.top = ends[turned][band], other.bottom = ends[turned][band + 1];
		unsigned const scroll = band == 1 ? board.scroll[0] - (turned ? 7u : 0u) : 0;
		unsigned const x = turned ? scroll + 24 - 336 : scroll + 24;
		arcMap(&other, &hw.tiles[0], 64, 32, x & 511, SEEN, turned, turned, frontOf);
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		dots[i] = others[i] != ARC_CLEAR && fronts[i] == ARC_CLEAR ? others[i] : dots[i];
	}
}

static void paclandShow(void) {
	bool const turned = board.flipped;
	arcCanvasStart(&front, ARC_CLEAR);
	shapesShow(&front, 1);
	unsigned const x = turned ? board.scroll[1] + 24u - 340 : board.scroll[1] + 24u - 3;
	arcMap(&canvas, &hw.tiles[1], 64, 32, x & 511, SEEN, turned, turned, backOf);
	landShow(0);
	shapesShow(&canvas, 0);
	arcCanvasStart(&top, ARC_CLEAR);
	shapesShow(&top, 2);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {   // (only those that no other sprite's dot hides)
		tops[i] = tops[i] == dots[i] ? tops[i] : ARC_CLEAR;
	}
	landShow(1);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		dots[i] = tops[i] == ARC_CLEAR ? dots[i] : tops[i];
	}
}

// 16 by 16 dots of a sprite of baraduke's: behind the map in front and behind the sprites before it, unless it goes before everything
enum { TAKEN = 0x8000 };           // no color of the front map's: a sprite was here
static void shapeDraw(unsigned tile, unsigned color, bool flipX, bool flipY, int left, int up, bool first) {
	const uint8_t* const from = &hw.sprites.dots[(size_t) (tile % hw.sprites.count) << 8];
	for (int y = up < 0 ? -up : 0; y < 16 && up + y < HEIGHT; y++) {
		for (int x = left < 0 ? -left : 0; x < 16 && left + x < WIDTH; x++) {
			uint8_t const dot = from[(flipY ? 15 - y : y) << 4 | (flipX ? 15 - x : x)];
			unsigned const at = (unsigned) ((up + y) * WIDTH + left + x);
			if (dot != 15 && fronts[at] != TAKEN) {        // (the sprite before stays, even one that is hidden itself)
				dots[at] = first || fronts[at] == ARC_CLEAR ? (uint16_t) (color << 4 | dot) : dots[at];
				fronts[at] = TAKEN;
			}
		}
	}
}

static void baradukeShow(void) {
	const uint8_t* const r = board.ram;
	bool const turned = r[0x1FF6] & 1;
	unsigned const back = (board.maps.x[0] >> 9 & 7) == 6;
	board.flipped = turned;
	arcCanvasStart(&front, ARC_CLEAR);
	cus4xDraw(&canvas, &board.maps, &hw.view, back, true, turned);
	cus4xDraw(&front, &board.maps, &hw.view, back ^ 1, false, turned);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		dots[i] = fronts[i] == ARC_CLEAR ? dots[i] : fronts[i];
	}
	int const moveX = r[0x1FF5] - 256 * (r[0x1FF4] & 1), moveY = r[0x1FF7];
	for (int at = 0x1FE0; at >= 0x1800; at -= 16) {
		const uint8_t* const s = &r[at + 10];
		int const wide = s[0] >> 7, high = s[4] >> 2 & 1;
		bool const flipX = (s[0] >> 5 & 1) != turned, flipY = (s[4] & 1) != turned;
		unsigned const tile = s[1] * 4u + (s[0] >> 4 & 1 && !wide ? 1 : 0) + (s[4] >> 4 & 1 && !high ? 2 : 0);
		int x = s[3] + (s[2] & 1) * 256 + moveX, y = 240 - s[5] - moveY - 16 * high;
		x = turned ? 496 + 3 - 16 * wide - x : x, y = turned ? 240 - 16 * high - y : y;
		for (int v = 0; v <= high; v++) {
			for (int u = 0; u <= wide; u++) {
				unsigned const part = (unsigned) ((flipX ? wide - u : u) | (flipY ? high - v : v) << 1);
				shapeDraw(tile + part, s[2] >> 1, flipX, flipY, ((x + 16 * u) & 0x1FF) - 71, ((y + 16 * v) & 0xFF) + 1 - SEEN, s[0] & 1);
			}
		}
	}
	charsShow(ALL, ALL);
}

static void show(void) {
	arcCanvasStart(&canvas, 0);
	if (hw.kind == SKYKID) {
		skykidShow();
	} else if (hw.kind == PACLAND) {
		paclandShow();
	} else {
		baradukeShow();
	}
	arcCanvasShow(&canvas, 0, 0, hw.kind == PACLAND ? &hw.colors[board.palette << 8] : hw.colors);
}

// --- Turns ---

static const uint8_t scenes[3][3] = { [SKYKID] = { 0 }, [PACLAND] = { 24, 40, 0 }, [BARADUKE] = { 24, 40, 0 } };  // MAME: its screen's line 0, and the blank's end
static unsigned scene;

static int64_t sceneAt(void) {
	return scenes[hw.kind][scene] ? scenes[hw.kind][scene] * (int64_t) LINE * UNITS - hw.hair : INT64_MAX;
}

static int64_t next(void) {
	int64_t const first = laterNext(&board.later), second = sceneAt() < board.mixes ? sceneAt() : board.mixes;
	return first < second ? first : second;
}

static void hold(bool held) {
	if (board.other.held && !held) {
		running = OTHER;
		arc6801Reset(&board.other, &otherBus);
	}
	board.other.held = held;
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		if (laterTake(&board.later, at, &one)) {
			if (one.what == LATE_HOLD) {
				hold(one.data & 1);
			} else if (one.data == MAIN) {
				board.cpu.irq = 0;
			} else {
				arc6801Line(&board.other, false);
			}
		} else if (sceneAt() <= at) {
			scene++;
		} else {
			board.mixes += turnsMixed(DOTS * (int64_t) UNITS, &board.mixedPart);
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arc6809Run(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	board.at[MAIN] = arcCpuPercent == 100 ? board.cpu.clock : (board.cpu.clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static void runOther(int64_t until) {       // (it plays the music by its own clock)
	running = OTHER;
	arc6801Run(&board.other, &otherBus, until);
	board.at[OTHER] = board.other.clock;
}

// --- The board ---

static void loadedState(void) {
	arc6809Loaded(&board.cpu);
	arc6801Loaded(&board.other);
	board.at[MAIN] = board.cpu.clock, board.at[OTHER] = board.other.clock;
	laterLoaded(&board.later);
	wsg8Loaded(&board.wsg);
	arcStreamLoaded(&voices);
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.palette &= 3, board.flipped &= 1, board.chosen &= 7, board.copies &= 1, board.kicked &= 1, board.late &= 1;
	board.asks[MAIN] &= 1, board.asks[OTHER] &= 1;
	if (hw.banks) {
		bankSet();
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.view.tiles[0]);
	arcTilesFree(&hw.view.tiles[1]);
}

// Some of the ROMs have only one half of each byte wired
static void halvesPart(uint8_t* tiles, uint8_t* sprites) {
	if (hw.kind == SKYKID) {
		uint8_t* const rom = sprites + 0x4000;
		for (unsigned i = 0; i < 0x2000; i++) {
			rom[i + 0x4000] = rom[i], rom[i + 0x6000] = rom[i] >> 4, rom[i] = rom[i + 0x2000];
		}
	} else if (hw.kind == BARADUKE) {
		uint8_t* const rom = tiles + 0x8000;
		for (unsigned i = 0x2000; i < 0x4000; i++) {
			rom[i + 0x2000] = rom[i], rom[i + 0x4000] = (uint8_t) (rom[i] << 4);
		}
		for (unsigned i = 0; i < 0x2000; i++) {
			rom[i + 0x2000] = (uint8_t) (rom[i] << 4);
		}
	}
}

static bool tilesLoad(void) {
	struct ArcMemory *const chars = arcMemory(hw.kind == PACLAND ? "fg_chars" : "chars"), *const tiles = arcMemory(hw.kind == PACLAND ? "bg_chars" : "tiles");
	struct ArcMemory* const sprites = arcMemory("sprites");
	if (!chars || !tiles || !sprites || (hw.kind != BARADUKE && sprites->size < 0x10000) || (hw.kind == BARADUKE && tiles->size < 0x10000)) {
		return false;
	}
	halvesPart(tiles->data, sprites->data);
	uint32_t const half = sprites->size * 4;
	struct ArcLayout c = { .width = 8, .height = 8, .planes = 2, .count = chars->size / 16, .step = 128, .plane = { 0, 4 } }, t = c;
	struct ArcLayout s = { .width = 16, .height = 16, .planes = 3, .count = sprites->size / 128, .step = 512, .plane = { half + 4, 0, 4 } };
	if (hw.kind == PACLAND) {
		s.planes = 4;
		s.plane[0] = 0, s.plane[1] = 4, s.plane[2] = half, s.plane[3] = half + 4;
	} else if (hw.kind == BARADUKE) {
		s.planes = 4, s.step = 1024;
		s.plane[0] = 0, s.plane[1] = 1, s.plane[2] = 2, s.plane[3] = 3;
	}
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			c.x[i] = i < 4 ? 64 + i : i - 4, c.y[i] = 8 * i;
			t.x[i] = hw.kind == PACLAND ? c.x[i] : (i & 3) + (i >> 2) * 8, t.y[i] = hw.kind == PACLAND ? c.y[i] : 16 * i;
		}
		s.x[i] = hw.kind == BARADUKE ? 4 * i : (i & 3) + (i >> 2) * 64;
		s.y[i] = hw.kind == BARADUKE ? 64 * i : 8 * (i & 7) + (i >> 3) * 256;
	}
	if (hw.kind != BARADUKE) {
		return arcTilesLoad(&hw.tiles[0], chars, &c) && arcTilesLoad(&hw.tiles[1], tiles, &t) && arcTilesLoad(&hw.sprites, sprites, &s);
	}
	t.planes = 3, t.count = 1024;
	for (unsigned i = 0; i < 2; i++) {
		uint32_t const from = i * 0x4000 * 8;
		t.plane[0] = from + 0x8000 * 8, t.plane[1] = from, t.plane[2] = from + 4;
		if (!arcTilesLoad(&hw.view.tiles[i], tiles, &t)) {
			return false;
		}
	}
	return arcTilesLoad(&hw.tiles[0], chars, &c) && arcTilesLoad(&hw.sprites, sprites, &s);
}

static uint32_t wired(unsigned red, unsigned green, unsigned blue) {      // four resistors each
	static const uint8_t parts[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	unsigned const all[3] = { red, green, blue };
	uint32_t color = 0;
	for (unsigned c = 0; c < 3; c++) {
		unsigned level = 0;
		for (unsigned bit = 0; bit < 4; bit++) {
			level += all[c] >> bit & 1 ? parts[bit] : 0;
		}
		color = color << 8 | level;
	}
	return color;
}

static void colorsLoad(const uint8_t* p) {
	if (hw.kind == BARADUKE) {
		static const uint8_t levels[16] = { 0, 14, 31, 46, 67, 81, 98, 112, 143, 157, 174, 188, 209, 224, 241, 255 };  // (2200, 1000, 470 and 220 ohms)
		for (unsigned i = 0; i < COLORS; i++) {
			hw.colors[i] = (uint32_t) levels[p[i | 0x800] & 15] << 16 | (uint32_t) levels[p[i] & 15] << 8 | levels[p[i] >> 4];
			hw.pens[0][i >> 2][i & 3] = (i & 3) == 3 ? ARC_CLEAR : (uint16_t) i;
		}
		return;
	}
	if (hw.kind == SKYKID) {
		for (unsigned i = 0; i < 0x100; i++) {
			hw.colors[i] = (uint32_t) (p[i] & 15) * 0x110000 | (uint32_t) (p[i | 0x100] & 15) * 0x1100 | (uint32_t) (p[i | 0x200] & 15) * 0x11;
			hw.pens[0][i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
		}
		for (unsigned i = 0; i < 0x200; i++) {
			uint8_t const shape = p[0x500 + i];
			hw.pens[1][i >> 2][i & 3] = p[0x300 + i];
			hw.shapes[0][i >> 3][i & 7] = shape == 0xFF ? ARC_CLEAR : shape;
		}
		return;
	}
	for (unsigned i = 0; i < 0x400; i++) {
		uint8_t const before = p[0x800 + i], shape = p[0x1000 + i];
		hw.colors[i] = wired(p[i] & 15, p[i] >> 4, p[0x400 + i] & 15);
		hw.pens[0][i >> 2][i & 3] = (before & 0x7F) == 0x7F ? ARC_CLEAR : before;
		hw.pens[1][i >> 2][i & 3] = p[0xC00 + i];
		hw.shapes[0][i >> 4][i & 15] = (shape & 0x7F) == 0x7F ? ARC_CLEAR : shape;
		hw.shapes[1][i >> 4][i & 15] = shape >= 0x80 ? ARC_CLEAR : shape;
		hw.shapes[2][i >> 4][i & 15] = shape < 0xF0 || shape == 0xFF ? ARC_CLEAR : shape;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const ports[3][7] = {
		[SKYKID] = { "DSWA", "DSWB", "BUTTON2", "SYSTEM", "P2", "P1", NULL }, [PACLAND] = { "DSWA", "DSWB", "IN0", "IN1", "IN2", NULL, NULL },
		[BARADUKE] = { "DSWA", "DSWB", "EDGE", "IN0", "IN2", "IN1", NULL },
	};
	static const uint16_t proms[3] = { [SKYKID] = 0x700, [PACLAND] = 0x1400, [BARADUKE] = 0x1000 };
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	memset(&bus, 0, sizeof(bus));
	memset(&otherBus, 0, sizeof(otherBus));
	hw.kind = !strcmp(set->machine, "pacland") ? PACLAND : !strcmp(set->machine, "baraduke") ? BARADUKE : SKYKID;
	const struct ArcMemory *const main = arcMemory("maincpu"), *const inside = arcMemory("mcu"), *const outside = arcMemory("mcusub"), *const p = arcMemory("proms");
	uint32_t const more = hw.kind == BARADUKE ? 0x4000 : 0x2000;
	bool const fine = main && main->size >= (hw.kind == BARADUKE ? 0x10000 : 0x12000) && inside && outside && outside->size >= more && p && p->size >= proms[hw.kind];
	if (!fine || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	colorsLoad(p->data);
	hw.rom = main->data, hw.banks = (main->size - 0x10000) / 0x2000;
	for (unsigned i = 0; i < 7; i++) {
		hw.in[i] = ports[hw.kind][i] ? arcPort(ports[hw.kind][i]) : NULL;
	}
	bus.readOther = mainRead, bus.writeOther = hw.kind == BARADUKE ? baradukeWrite : mainWrite;
	if (hw.kind == SKYKID) {
		arc6809Map(&bus, 0x2000, 0x2FFF, board.ram, board.ram);
		arc6809Map(&bus, 0x4000, 0x47FF, board.ram + RAM, board.ram + RAM);
		arc6809Map(&bus, 0x4800, 0x5FFF, board.shapes, board.shapes);
	} else if (hw.kind == PACLAND) {
		arc6809Map(&bus, 0x0000, 0x1FFF, board.ram, board.ram);
		arc6809Map(&bus, 0x2000, 0x37FF, board.shapes, board.shapes);
	} else {
		arc6809Map(&bus, 0x0000, 0x1EFF, board.ram, board.ram);
		arc6809Map(&bus, 0x1F00, 0x1FFF, board.ram + 0x1F00, NULL);
		arc6809Map(&bus, 0x2000, 0x3FFF, board.maps.ram, board.maps.ram);
		arc6809Map(&bus, 0x4800, 0x4FFF, board.ram + RAM, board.ram + RAM);
		arc6809Map(&bus, 0x6000, 0x7FFF, hw.rom + 0x6000, NULL);
	}
	arc6809Map(&bus, 0x8000, 0xFFFF, hw.rom + 0x8000, NULL);
	otherBus.kind = ARC_63701, otherBus.program = inside->data, otherBus.size = inside->size;
	otherBus.read = otherRead, otherBus.write = otherWrite, otherBus.in = portIn, otherBus.out = portOut;
	for (unsigned i = 0; i < more >> 8; i++) {
		otherBus.pages[0x80 + i] = outside->data + (i << 8);
	}
	hw.view.left = -26, hw.view.turnedLeft = -227, hw.view.top = -9, hw.view.turnedTop = 9, hw.view.line = SEEN;
	hw.hair = arcMameLike && hw.kind != SKYKID;      // (skykid's screen is given by its rate, and its frames are a hair longer)
	hw.turns.cpus[0] = (struct TurnsCpu) { runMain, &board.at[MAIN], CYCLE, NULL, 0 };
	hw.turns.cpus[1] = (struct TurnsCpu) { runOther, &board.at[OTHER], CYCLE, &board.other.held, 0 };
	hw.turns.count = CPUS, hw.turns.longest = SLICE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	uint16_t const at = hw.kind == SKYKID ? 0x2000 : 0x0000;
	arcWork = (struct ArcWork) { board.ram, hw.kind == SKYKID ? 0x1000 : RAM, at };
	arcWatched[0] = (struct ArcWork) { board.ram, 0x1000, at };
	arcWatched[1] = hw.kind == PACLAND ? (struct ArcWork) { board.ram + 0x1000, TEXT, 0x1000 }
		: (struct ArcWork) { board.ram + RAM, TEXT, hw.kind == SKYKID ? 0x4000 : 0x4800 };
	arcWatched[2] = (struct ArcWork) { hw.kind == BARADUKE ? board.maps.ram : board.shapes, sizeof(board.shapes), hw.kind == SKYKID ? 0x4800 : 0x2000 };
	arcWatched[3] = (struct ArcWork) { board.wsg.ram, WSG8_RAM, hw.kind == BARADUKE ? 0x4000 : 0x6800 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	if (hw.banks) {
		bankSet();
	}
	running = MAIN;
	arc6809Power(&board.cpu, &bus);
	running = OTHER;
	arc6801Power(&board.other, &otherBus);
	wsg8Power(&board.wsg);
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 1.0);
	board.mixes = MIXED;
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {
	if (board.kicked && ++board.quiet >= PATIENCE) {
		running = MAIN;
		arc6809Reset(&board.cpu, &bus);
		running = OTHER;
		arc6801Reset(&board.other, &otherBus);
		board.quiet = board.kicked = 0;
		return;
	}
	if (hw.kind != BARADUKE) {
		board.cpu.irq |= board.asks[MAIN];
		if (board.asks[OTHER]) {
			arc6801Line(&board.other, true);
		}
		return;
	}
	for (unsigned i = 0x1800; board.copies && i < 0x2000; i += 16) {
		memmove(&board.ram[i + 10], &board.ram[i + 4], 6);
	}
	board.copies = 0;
	board.cpu.irq = 1;
	arc6801Once(&board.other);
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	int64_t const from = board.late ? 0 : -hw.hair;
	board.late = 0, scene = 0;
	turnsRun(&hw.turns, from, FRAME_UNITS - hw.hair);
	wsg8To(&board.wsg, &hw.waves, SAMPLES, &voices);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	board.cpu.clock -= (int64_t) CYCLES * arcCpuPercent / 100;
	arc6801Frame(&board.other, CYCLES);
	board.at[MAIN] -= CYCLES, board.at[OTHER] -= CYCLES;
	laterFrame(&board.later, FRAME_UNITS);
	board.mixes -= FRAME_UNITS;
}

static void mode(void) {
}

const struct ArcBoard skykidBoard = { "Namco's boards of a 6809 and a 63701, of 1984 and 1985", load, unload, power, frame, mode };
