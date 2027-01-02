/* Copyright (c) Nicola Salmoria, Lee Taylor, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m52.cpp, irem/travrusa.cpp, irem/m57.cpp and irem/m58.cpp (BSD-3-Clause). */

// Irem's boards of 1982 to 1984 before the M62: the M52, whose map stands before two of three pictures of mountains, hills and a town; travrusa's; the
// M57, which shifts each line of the picture's lower half; and the M58, with a panel of its own beside the map. All have a Z80 with its ports, and what it
// tells the 6803's sound board (m52sound.h), at the same addresses.

#include "m52.h"
#include "../tiles.h"
#include "m52sound.h"

#include <stdio.h>
#include <string.h>

enum {
	DOTS = 18432000 / 3, LINE = 384, LINES = 282, TICKS_FRAME = LINE * LINES,  // a tick is a dot
	WIDEST = 256, HIGHEST = 256,
	WORK = 0x1000, VIDEO = 0x1000, MORE = 0x400, SPRITES = 0x400, PANEL = 0x1000, CODE = 0x8000,
	FIRST = 0x20,                    // where the sprites begin on the M57 and M58, whose program has other uses for what is before them
	SCENERY = 128,                   // a picture's lines
};
enum { SCENERY_COLORS = 512, BODY_COLORS = 528, COLORS = 560 };  // where they begin; the map's, and the panel's, are the first
enum Kind { MOON, ALPHA, RACE, RIDER, RIDER_COPY, ANGEL, YARD };
enum Port { SYSTEM, PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };
enum { FLIP = 1 };
enum { SHOWS_NONE = 0x20, NO_MOUNTAINS = 0x10, NO_TOWN = 0x04, NO_HILLS = 0x02 };  // the M52's control

static const struct Machine {
	char name[10];
	uint8_t kind, sound;
	uint16_t width, height;
	uint32_t hertz;                  // the Z80's
	uint16_t code, video, work;      // bytes, from 0000, 8000 and E000 on
	uint16_t spritesEnd;             // (from C800 on)
} machines[] = {
	{ "m52", MOON, M52SOUND_SMALL, 240, 252, DOTS / 2, 0x4000, 0x400, 0x800, 0xCBFF },
	{ "alpha1v", ALPHA, M52SOUND_SMALL, 240, 256, DOTS / 2, 0x7000, 0x400, 0x1000, 0xC9FF },
	{ "travrusa", RACE, M52SOUND_SMALL, 240, 256, DOTS / 2, 0x8000, 0x1000, 0x1000, 0xC9FF },
	{ "shtrider", RIDER, M52SOUND_SMALL, 240, 256, 6000000, 0x8000, 0x1000, 0x1000, 0xC9FF },
	{ "shtriderb", RIDER_COPY, M52SOUND_SMALL, 240, 256, DOTS / 2, 0x8000, 0x1000, 0x1000, 0xC9FF },
	{ "m57", ANGEL, M52SOUND_SMALL, 240, 240, DOTS / 2, 0x8000, 0x800, 0x800, 0xC8FF },
	{ "yard", YARD, M52SOUND_LARGE, 256, 224, DOTS / 2, 0x6000, 0x1000, 0x1000, 0xC8FF },
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t work[WORK], video[VIDEO];
	uint8_t more[MORE];              // the M52's colors, or the M57's lines
	uint8_t sprites[SPRITES];
	uint8_t panel[PANEL];
	uint8_t across[2], down[2];      // the M52's pictures (the second is the mountains'); or the map, lower byte first
	uint8_t shift, control;          // the M52's map, and what it shows
	uint8_t bare;                    // the M58's panel is off if this isn't 0
	uint8_t flip;                    // what the program wrote; a switch turns it round
	uint8_t late;
	uint8_t spare[7];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint8_t program[CODE];
	struct ArcTiles tiles, bodies;
	uint8_t scenery[3][SCENERY][256];
	uint32_t colors[COLORS];
	uint16_t pens[128][8], front[8];  // the map's; and those of a map's tile that is a tunnel, before the sprites
	uint16_t bodyPens[64][8];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HIGHEST * WIDEST];
static const uint16_t nobody[8] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };

static bool is(enum Kind k) {
	return hw.machine->kind == k;
}

static bool isRace(void) {
	return is(RACE) || is(RIDER) || is(RIDER_COPY);
}

// --- The M52 ---

static struct ArcCell moonCell(unsigned column, unsigned row) {
	enum { OPAQUE = 7 };             // the first rows hide what is behind them
	static uint16_t whole[4];
	unsigned const place = row * 32 + column, color = board.more[place] & 127;
	const uint16_t* pens = hw.pens[color];
	if (row < OPAQUE) {
		whole[0] = (uint16_t) (color * 4), whole[1] = pens[1], whole[2] = pens[2], whole[3] = pens[3];
		pens = whole;
	}
	return (struct ArcCell) { board.video[place] | (board.more[place] & 0x80u) << 1, pens, false, false };
}

// A picture of 256 by 128 dots, with its last color below it
static void drawScenery(struct ArcCanvas* c, bool turned, unsigned which, unsigned scroll) {
	uint16_t const pen = (uint16_t) (SCENERY_COLORS + which * 4);
	for (int y = 0; y < c->height; y++) {
		int const line = (turned ? c->height - 1 - y : y) + (is(MOON) ? 6 : 0) - board.down[scroll];
		uint16_t* const to = c->dots + y * c->width;
		if (line < 0 || line >= (is(MOON) ? 2 * SCENERY : SCENERY)) {
			continue;
		}
		for (int x = 0; x < c->width; x++) {
			unsigned const dot = line < SCENERY ? hw.scenery[which][line][((turned ? c->width - 1 - x : x) + 12 - board.across[scroll]) & 255] : 3;
			to[x] = dot ? (uint16_t) (pen + dot) : to[x];
		}
	}
}

static void drawMoon(struct ArcCanvas* c, bool turned) {
	enum { QUARTER = 64 };
	arcCanvasStart(c, hw.bodyPens[0][0] == ARC_CLEAR ? BODY_COLORS : hw.bodyPens[0][0]);
	if (!(board.control & SHOWS_NONE)) {
		if (!(board.control & NO_MOUNTAINS)) {
			drawScenery(c, turned, 0, 1);
		}
		if (!(board.control & NO_HILLS)) {
			drawScenery(c, turned, 1, 0);
		} else if (!(board.control & NO_TOWN)) {
			drawScenery(c, turned, 2, 0);
		}
	}
	unsigned const top = is(MOON) ? 6 : 0;  // the first line that is seen
	for (unsigned part = 0; part < 5; part++) {  // (the last is the first again: a picture ends two lines below the map)
		bool const moves = is(MOON) ? part == 3 : part % 4 > 0;  // (alpha1v's board has this the other way round)
		int const from = (int) (part * QUARTER) - (int) top, to = from + QUARTER;
		c->top = turned ? c->height - to : from, c->bottom = turned ? c->height - from : to;
		c->top = c->top < 0 ? 0 : c->top, c->bottom = c->bottom > c->height ? c->height : c->bottom;
		arcMap(c, &hw.tiles, 32, 32, (8u - (moves ? board.shift : 0)) & 255, top, turned, turned, moonCell);
	}
	c->top = 0, c->bottom = c->height;

	// In MAME's order, which differs from the plain one only for alpha1v's upper half
	for (unsigned start = 0x3C; start < (is(MOON) ? 0x100 : 0x200); start += 0x40) {
		for (int at = (int) start; at >= (int) (start & 0xC0); at -= 4) {
			const uint8_t* const s = board.sprites + at;
			int const x = turned ? 231 - s[3] : s[3] - 7, y = (turned ? 25 + s[0] : 257 - s[0]) - (is(MOON) ? 22 : 16);
			arcDraw(c, &hw.bodies, s[2], hw.bodyPens[s[1] & 15], !(s[1] & 0x40) == turned, !(s[1] & 0x80) == turned, x, y);
		}
	}
}

// --- travrusa ---

static bool before;                  // the tunnels' dots that are before the sprites are drawn now
static struct ArcCell raceCell(unsigned column, unsigned row) {
	enum { TUNNEL = 15 };
	const uint8_t* const at = board.video + (row * 64 + column) * 2;
	unsigned const color = at[1] & 15;
	return (struct ArcCell) { at[0] | (at[1] & 0xC0u) << 2, !before ? hw.pens[color] : color == TUNNEL ? hw.front : nobody, at[1] & 0x20, at[1] & 0x10 };
}

static void raceMap(struct ArcCanvas* c, bool turned) {
	enum { STANDS = 192 };           // the lines from here on don't scroll
	c->top = turned ? c->height - STANDS : 0, c->bottom = turned ? c->height : STANDS;
	arcMap(c, &hw.tiles, 64, 32, (board.across[0] + board.across[1] * 256u + 8) & 511, 0, turned, turned, raceCell);
	c->top = turned ? 0 : STANDS, c->bottom = turned ? c->height - STANDS : c->height;
	arcMap(c, &hw.tiles, 64, 32, 8, 0, turned, turned, raceCell);
	c->top = 0, c->bottom = c->height;
}

static void drawRace(struct ArcCanvas* c, bool turned) {
	before = false, raceMap(c, turned);
	c->top = turned ? 64 : 0, c->bottom = turned ? c->height : 192;
	for (int at = 0x200 - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.sprites + at;
		int const x = ((s[3] + 8) & 255) - 8, y = 240 - s[0];
		arcDraw(c, &hw.bodies, s[2], hw.bodyPens[s[1] & 15], !(s[1] & 0x40) == turned, !(s[1] & 0x80) == turned, (turned ? 240 - x : x) - 8, turned ? 240 - y : y);
	}
	c->top = 0, c->bottom = c->height;
	before = true, raceMap(c, turned);
}

// --- The M57 ---

static struct ArcCell angelCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.video + (row * 32 + column) * 2;
	return (struct ArcCell) { at[1] | (at[0] & 0xC0u) << 2, hw.pens[at[0] & 15], at[0] & 0x20, at[0] & 0x10 };
}

static void drawAngel(struct ArcCanvas* c, bool turned) {
	enum { TOP = 8 };                // the first line that is seen
	int const middle = turned ? c->height - (64 - TOP) : 64 - TOP;
	c->top = turned ? middle : 0, c->bottom = turned ? c->height : middle;
	arcMap(c, &hw.tiles, 32, 32, 8, TOP, turned, turned, angelCell);
	c->top = turned ? 128 - TOP : middle, c->bottom = turned ? middle : 128 - TOP;
	arcMap(c, &hw.tiles, 32, 32, (8u + board.more[0x40]) & 255, TOP, turned, turned, angelCell);
	c->top = turned ? 0 : 128 - TOP, c->bottom = turned ? 128 - TOP : c->height;
	arcMap(c, &hw.tiles, 32, 32, 8, TOP, turned, turned, angelCell);
	c->top = 0, c->bottom = c->height;
	// Each line of the lower half is shifted by itself. It doesn't come round again: its last dot goes on.
	for (int line = 128; line < c->height + TOP; line++) {
		uint16_t copy[WIDEST];
		uint16_t* const to = c->dots + (turned ? c->height - 1 - (line - TOP) : line - TOP) * c->width;
		int const by = (int16_t) (board.more[line] | board.more[line + 0x100] << 8);
		memcpy(copy, to, (size_t) c->width * sizeof(copy[0]));
		for (int x = 0; x < c->width; x++) {
			int const from = x + by < 0 ? 0 : x + by >= c->width ? c->width - 1 : x + by;
			to[turned ? c->width - 1 - x : x] = copy[turned ? c->width - 1 - from : from];
		}
	}
	for (int at = 0x100 - 4; at >= FIRST; at -= 4) {
		const uint8_t* const s = board.sprites + at;
		int const y = ((192 - s[0]) & 255) + 32;
		unsigned const code = (s[2] & 0x3Fu) | (s[2] & 0x80u) >> 1 | (s[1] & 0x20u) << 2;
		arcDraw(c, &hw.bodies, code, hw.bodyPens[s[1] & 31], !(s[1] & 0x40) == turned, !(s[1] & 0x80) == turned,
			(turned ? 240 - s[3] : s[3]) - 8, (turned ? 226 - y : y) - TOP);  // (two lines lower than the maps, for which the program makes up)
	}
}

// --- The M58 ---

static struct ArcCell yardCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.video + ((column & 32) * 32 + row * 32 + (column & 31)) * 2;  // (two pages of 32 by 32, side by side)
	return (struct ArcCell) { at[0] | (at[1] & 0xC0u) << 2, hw.pens[at[1] & 31], at[1] & 0x20, false };
}

static void drawYard(struct ArcCanvas* c, bool turned) {
	arcMap(c, &hw.tiles, 64, 32, (board.across[0] + board.across[1] * 256u) & 511, (board.down[0] + 16u) & 255, turned, turned, yardCell);
	for (int at = 0x80 - 4; at >= FIRST; at -= 4) {
		const uint8_t* const s = board.sprites + at;
		unsigned const code = (s[2] & 0xBFu) | (s[1] & 0x20u) << 3;
		bool const over = s[1] & 0x80;
		for (int half = 0; half < 2; half++) {  // (32 lines high)
			int const x = turned ? 240 - s[3] : s[3], y = turned ? s[0] - half * 16 : 210 - s[0] + half * 16;  // (two lines lower than the map, as above)
			arcDraw(c, &hw.bodies, code | (half != over ? 0x40u : 0), hw.bodyPens[s[1] & 31], !(s[1] & 0x40) == turned, over != turned, x, y);
		}
	}
	if (!board.bare) {
		enum { FROM = 208, COLUMN = 200, TOP = 16 };
		for (int y = 0; y < c->height; y++) {
			for (int x = FROM; x < c->width; x++) {
				int const line = y + TOP, dot = x - COLUMN - (turned ? 8 : 0);  // (the program writes it eight dots further on when it's turned)
				unsigned const data = board.panel[line * 16 + 1 + dot / 4], pair = data >> (dot & 3) & 0x11;
				c->dots[turned ? (c->height - 1 - y) * c->width + c->width - 1 - x : y * c->width + x] =
					(uint16_t) (256 + (line & 0xFC) + ((pair >> 3 | pair) & 3));
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static void (*const how[])(struct ArcCanvas*, bool) = { drawMoon, drawMoon, drawRace, drawRace, drawRace, drawAngel, drawYard };
	bool const turned = (is(ALPHA) ? board.flip : board.flip ^ ~*hw.port[SWITCHES2]) & FLIP;
	struct ArcCanvas c = { .dots = dots, .width = arcOutput.width, .height = arcOutput.height };
	arcCanvasStart(&c, 0);
	how[hw.machine->kind](&c, turned);
	arcCanvasShow(&c, 0, 0, hw.colors);
	if ((is(RIDER) || is(RIDER_COPY)) && !arcMameLike) {  // (its screen is seen in a mirror, which MAME leaves to what shows its picture)
		size_t const width = (size_t) c.width;
		for (int y = 0; y < c.height / 2; y++) {
			uint32_t line[WIDEST], *const upper = arcPicture + (size_t) y * width, *const lower = arcPicture + (size_t) (c.height - 1 - y) * width;
			memcpy(line, upper, width * 4), memcpy(upper, lower, width * 4), memcpy(lower, line, width * 4);
		}
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t address) {
	if (is(MOON) || is(ALPHA)) {
		if (address >> 11 == 0x8800 >> 11) {  // a chip on the scrolling board: how many bits of the hills' position are set
			unsigned bits = 0;
			for (unsigned i = 0; i < 7; i++) {
				bits += board.across[0] >> i & 1;
			}
			return (uint8_t) (bits ^ board.across[0] >> 7);
		}
		address &= is(MOON) && address >> 11 == 0xD000 >> 11 ? 0xD007 : 0xFFFF;
	}
	if (is(YARD) && address >> 12 == 0xA) {
		return address == 0xA000 ? board.across[0] : address == 0xA200 ? board.across[1] : address == 0xA400 ? board.down[0] : address == 0xA800 ? board.bare : 0;
	}
	return address >= 0xD000 && address < 0xD000 + PORTS ? (uint8_t) *hw.port[address - 0xD000] : 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	address &= is(MOON) && address >> 11 == 0xD000 >> 11 ? 0xD003 : 0xFFFF;
	if (address == 0xD000) {
		m52SoundSend(arcTicks(&board.clock, arcZ80Now()), data);
	} else if (address == 0xD001) {
		board.flip = data & FLIP;
	} else if (isRace() && (address == 0x9000 || address == 0xA000)) {
		board.across[address == 0xA000] = data;
	} else if (is(YARD)) {
		switch (address) {
		case 0xA000: board.across[0] = data; break;
		case 0xA200: board.across[1] = data; break;
		case 0xA400: board.down[0] = data; break;
		case 0xA800: board.bare = data; break;
		}
	}
}

static uint8_t portIn(uint16_t port) {
	return is(RIDER_COPY) && (port & 0xFF) == 0x11 ? 0x88 : 0;  // (what its program wants to see there)
}

static void portOut(uint16_t port, uint8_t data) {
	if (is(MOON) || is(ALPHA)) {
		switch (port >> 5 & 7) {
		case 0: board.shift = data; break;
		case 2: board.across[0] = data; break;
		case 3: board.down[0] = data; break;
		case 4: board.across[1] = data; break;
		case 5: board.down[1] = data; break;
		case 6: board.control = data; break;
		}
	}
}

static void taken(void) {
	board.cpu.irq &= isRace();       // (there the line stays low for all of the blank)
}

// --- Loading ---

// A color of eight bits, red highest: the red's two and the others' three each go through resistors to a wire
static uint32_t color(uint8_t levels[][256], unsigned first, unsigned c) {
	return (uint32_t) levels[first + 1][c >> 6] << 16 | (uint32_t) levels[first][c >> 3 & 7] << 8 | levels[first][c & 7];
}

// The same with MAME's round numbers for boards whose resistors nobody has read. shtrider's and the M57's red has them of the green's size.
static uint32_t roundColor(unsigned c, bool even) {
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x52, 0xAD, 0xFF };
	return (uint32_t) (even ? three[c >> 6 << 1] : two[c >> 6]) << 16 | (uint32_t) three[c >> 3 & 7] << 8 | three[c & 7];
}

static bool colorsLoad(void) {
	uint8_t levels[4][256];
	const struct ArcWire wires[4] = {
		{ .count = 3, .ohms = { 1000, 470, 220 } }, { .count = 2, .ohms = { 470, 220 } },
		{ .count = 3, .ohms = { 1000, 470, 220 }, .down = 470 }, { .count = 2, .ohms = { 470, 220 }, .down = 470 },
	};
	arcWires(wires, 4, levels);
	unsigned const deep = is(MOON) || is(ALPHA) ? 4 : 8;
	for (unsigned i = 0; i < 128; i++) {
		for (unsigned dot = 0; dot < 8; dot++) {
			hw.pens[i][dot] = !dot && deep == 4 ? ARC_CLEAR : (uint16_t) ((i * deep + dot) & 511);
		}
	}
	for (unsigned dot = 0; dot < 8; dot++) {
		hw.front[dot] = dot >= 6 ? hw.pens[15][dot] : ARC_CLEAR;
	}
	if (is(MOON) || is(ALPHA)) {
		static const uint8_t scenery[12] = { 0, 4, 8, 12, 0, 1, 2, 3, 0, 17, 18, 19 };
		const struct ArcMemory *const map = arcMemory("tx_pal"), *const back = arcMemory("bg_pal"), *const bodies = arcMemory("spr_pal"), *const table = arcMemory("spr_clut");
		if (!map || map->size < 512 || !back || back->size < 32 || !bodies || bodies->size < 32 || !table || table->size < 256) {
			return false;
		}
		for (unsigned i = 0; i < 512 + 12; i++) {  // (these have the blue in the two highest bits)
			unsigned const c = i < 512 ? map->data[i] : back->data[scenery[i - 512]];
			hw.colors[i] = (uint32_t) levels[0][c & 7] << 16 | (uint32_t) levels[0][c >> 3 & 7] << 8 | levels[1][c >> 6];
		}
		for (unsigned i = 0; i < 32; i++) {
			hw.colors[BODY_COLORS + i] = color(levels, 2, bodies->data[i]);
		}
		for (unsigned i = 0; i < 256; i++) {
			unsigned const c = table->data[i] & 31;
			hw.bodyPens[i >> 3][i & 7] = c ? (uint16_t) (BODY_COLORS + c) : ARC_CLEAR;
		}
		return true;
	}
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < (is(YARD) ? 0x520u : 0x320u)) {
		return false;
	}
	const uint8_t* const p = proms->data;
	unsigned const count = isRace() ? 128 : 256;
	for (unsigned i = 0; i < count; i++) {
		unsigned const c = is(RIDER) ? (p[i] & 15u) << 4 | (p[0x100 + i] & 15) : isRace() ? p[i] : (p[0x100 + i] & 15u) << 4 | (p[i] & 15);
		hw.colors[i] = is(YARD) ? color(levels, 0, c) : roundColor(c, is(RIDER) || is(ANGEL));
	}
	for (unsigned i = 0; is(YARD) && i < 256; i++) {
		hw.colors[256 + i] = color(levels, 0, (p[0x420 + i] & 15u) << 4 | (p[0x320 + i] & 15));
	}
	for (unsigned i = 0; i < 16; i++) {
		unsigned const c = p[0x200 + i];
		hw.colors[BODY_COLORS + i] = is(YARD) ? color(levels, 2, c) : roundColor(c, is(RIDER) || is(ANGEL));
	}
	for (unsigned i = 0; i < (isRace() ? 128 : 256); i++) {
		unsigned const c = (is(ANGEL) ? ~p[0x220 + i] : p[0x220 + i]) & 15;
		bool const none = isRace() ? !(i & 7) : c == (is(ANGEL) ? 15 : 0);
		hw.bodyPens[i >> 3][i & 7] = none ? ARC_CLEAR : (uint16_t) (BODY_COLORS + c);
	}
	return true;
}

static bool tilesLoad(void) {
	bool const moon = is(MOON) || is(ALPHA);
	const struct ArcMemory *const tiles = arcMemory(moon ? "tx" : "tiles"), *const bodies = arcMemory(moon ? "sp" : "sprites");
	if (!tiles || !bodies) {
		return false;
	}
	uint32_t const part = tiles->size / (moon ? 2 : 3) * 8, third = bodies->size / 3 * 8;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = moon ? 2 : 3, .count = part / 64, .step = 64, .plane = { moon ? part : 2 * part, moon ? 0 : part, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 3, .count = third / 256, .step = 256, .plane = { 2 * third, moon ? 0 : third, moon ? third : 0 } };
	bool const quarters = is(RIDER) || is(RIDER_COPY);  // (a body is four tiles, or two halves of 16 lines)
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i & 7, tile.y[i] = (i & 7) * 8;
		body.x[i] = i / 8 * (quarters ? 64 : 128) + i % 8, body.y[i] = quarters ? i / 8 * 128 + i % 8 * 8 : i * 8;
	}
	if (!is(ANGEL)) {
		return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
	}
	// The M57's are 32 lines high. Of the 14 bits of an address the highest two and those from bit 5 to 10 are a body's number, bit 11 is its lower half.
	enum { THIRD = 0x4000 };
	static uint8_t gathered[3 * THIRD];
	if (bodies->size < sizeof(gathered)) {
		return false;
	}
	for (unsigned i = 0; i < 3 * THIRD; i++) {
		gathered[(i & ~0xFE0u) | (i & 0x7E0) << 1 | (i & 0x800) >> 6] = bodies->data[i];
	}
	struct ArcMemory const all = { .data = gathered, .size = sizeof(gathered) };
	body.height = 32, body.count = 256, body.step = 512, body.plane[0] = 0, body.plane[2] = 2 * THIRD * 8;
	for (unsigned i = 0; i < 16; i++) {
		body.y[16 + i] = 256 + i * 8;
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, &all, &body);
}

// Four dots to a byte, the lower bits of each first
static bool sceneryLoad(void) {
	static const char* const tags[] = { "bg0", "bg1", "bg2" };
	for (unsigned n = 0; n < 3 && (is(MOON) || is(ALPHA)); n++) {
		const struct ArcMemory* const from = arcMemory(tags[n]);
		if (!from || from->size < SCENERY * 64) {
			return false;
		}
		for (unsigned i = 0; i < SCENERY * 256; i++) {
			unsigned const data = from->data[i / 4] >> (3 - i % 4) & 0x11;
			hw.scenery[n][i / 256][i % 256] = (uint8_t) ((data & 1) << 1 | data >> 4);
		}
	}
	return true;
}

static bool programLoad(void) {
	const struct ArcMemory* const program = arcMemory("maincpu");
	if (!program || program->size < CODE) {
		return false;
	}
	memcpy(hw.program, program->data, CODE);
	for (unsigned i = 0; i < 0x2000; i++) {
		uint8_t const d = program->data[i];
		if (!strcmp(arcGame.wiredAs->name, "motorace")) {  // (address and data lines of the first ROM are swapped about)
			static const uint8_t address[13] = { 11, 0, 2, 4, 6, 8, 10, 12, 1, 3, 5, 7, 9 }, data[8] = { 5, 0, 3, 6, 1, 4, 7, 2 };
			unsigned at = 0, to = 0;
			for (unsigned b = 0; b < 13; b++) {
				at |= (i >> address[b] & 1) << b;
			}
			for (unsigned b = 0; b < 8; b++) {
				to |= (d >> data[b] & 1u) << b;
			}
			hw.program[at] = (uint8_t) to;
		} else if (!strcmp(arcGame.wiredAs->name, "shtridera")) {  // (only two pairs of data lines)
			hw.program[i] = (uint8_t) ((d & 0x87) | (d & 0x20) << 1 | (d & 0x40) >> 1 | (d & 0x08) << 1 | (d & 0x10) >> 1);
		}
	}
	return true;
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = DOTS;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= DOTS, board.late &= 1;
	arcZ80Loaded(&board.cpu);
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static void watch(unsigned at, void* data, size_t size, uint32_t address) {
	arcWatched[at] = (struct ArcWork) { data, size, address };
}

// (What sets of one of MAME's files watch has the same size for all of them.)
static void watchAll(void) {
	bool const small = is(ANGEL), moon = is(MOON) || is(ALPHA);
	watch(0, board.work, small ? 0x800 : 0x1000, 0xE000);
	watch(1, board.video, moon ? 0x400 : small ? 0x800 : 0x1000, 0x8000);
	if (moon) {
		watch(2, board.more, 0x400, 0x8400), watch(3, board.sprites, 0x400, 0xC800);
		watch(4, board.across, 2, 0), watch(5, board.down, 2, 0);
	} else if (isRace()) {
		watch(2, board.sprites, 0x200, 0xC800), watch(3, board.across, 2, 0);
	} else {
		watch(2, board.sprites + FIRST, small ? 0xE0 : 0x60, 0xC800 + FIRST);
		watch(3, board.more, small ? 0x200 : 0, 0x9000);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = { { "IN0", "IN1", "IN2", "DSW1", "DSW2" }, { "SYSTEM", "P1", "P2", "DSW1", "DSW2" } };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !programLoad() || !colorsLoad() || !tilesLoad() || !sceneryLoad()
			|| !m52SoundLoad((enum M52Sound) hw.machine->sound, arcMemory("irem_audio:iremsound"), DOTS)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[isRace()][i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, m->code - 1, hw.program, NULL);
	arcZ80Map(&bus, 0x8000, (uint16_t) (0x7FFF + m->video), board.video, board.video);
	arcZ80Map(&bus, 0xE000, (uint16_t) (0xDFFF + m->work), board.work, board.work);
	if (is(MOON) || is(ALPHA)) {
		arcZ80Map(&bus, 0x8400, 0x87FF, board.more, board.more);
		arcZ80Map(&bus, 0xC800, m->spritesEnd, NULL, board.sprites);
		if (is(MOON)) {
			arcZ80Map(&bus, 0xCC00, 0xCFFF, NULL, board.sprites);
		}
	} else {
		arcZ80Map(&bus, 0xC800, m->spritesEnd, is(YARD) ? board.sprites : NULL, board.sprites);
	}
	if (is(ANGEL)) {
		arcZ80Map(&bus, 0x9000, 0x91FF, board.more, board.more);
	} else if (is(YARD)) {
		arcZ80Map(&bus, 0x9000, 0x9FFF, NULL, board.panel);
	}

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = (double) DOTS / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { board.work, m->work, 0xE000 };
	watchAll();
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	board.cpu.vector = 0xFF, board.cpu.event = INT64_MAX;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
	m52SoundPower();
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	if (isRace()) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (LINES - 256) * LINE));
		board.cpu.irq = 0;
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	m52SoundFrame(TICKS_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard m52Board = { "Irem's M52, M57 and M58", load, unload, power, frame, mode };
