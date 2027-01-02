/* Copyright (c) smf, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m62.cpp and irem/m62_v.cpp (BSD-3-Clause). */

// Irem's M62 of 1984 to 1987: a Z80, sprites from the boards A and B, which every one of these games has, a map from a board of its own (G, C, T, R),
// some with a text layer beside it, and a 6803's sound (m52sound.h). A PROM says how many tiles high a sprite is. Jumpers say from which color on the
// map's dots are before the sprites, whether a sprite's color has a bit that puts it before both, and whether the picture is 256 or 384 dots across.

#include "m62.h"
#include "../tiles.h"
#include "m52sound.h"
#include "m62blit.h"

#include <stdio.h>
#include <string.h>

enum { LINES = 284, BLANK = 256, HEIGHT = 256, WIDEST = 384 };
enum { WORK = 0x1000, MAP = 0x2000, TEXT = 0x1000, SPRITES = 0x200 };
enum { SPRITE_COLORS = 512, TEXT_COLORS = 768, COLORS = 1024 };  // where they begin; the map's are the first
enum Kind { KUNGFUM, BATTROAD, LDRUN, LDRUN2, LDRUN3, LDRUN4, LOTLOT, KIDNIKI, SPELUNKR, SPELUNK2, YOUJYUDN, HORIZON, BKUNGFU };
enum Port { SYSTEM, PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };
enum { FLIP = 1 };

static const struct Machine {
	char name[9];
	uint8_t kind;
	bool narrow;                     // 256 dots across and a crystal of 18.432 MHz, or 384 and 24 MHz
	uint8_t front;                   // the first color of the map, halved, whose dots are before the sprites
	bool above;                      // bit 4 of a sprite's color puts it before the map
	uint16_t map, text;              // where they are; 0 for no text
	uint16_t bank, bankSize;         // where the Z80 sees one of the banks from 10000 on
} machines[] = {
	{ "kungfum", KUNGFUM, true, 13, false, 0xD000, 0, 0, 0 },
	{ "battroad", BATTROAD, true, 4, true, 0xD000, 0xC800, 0xA000, 0x2000 },
	{ "ldrun", LDRUN, false, 12, true, 0xD000, 0, 0, 0 },
	{ "ldrun2", LDRUN2, false, 4, true, 0xD000, 0, 0x8000, 0x2000 },
	{ "ldrun3", LDRUN3, false, 4, true, 0xD000, 0, 0, 0 },
	{ "ldrun4", LDRUN4, false, 16, false, 0xD000, 0, 0x8000, 0x4000 },
	{ "lotlot", LOTLOT, false, 16, false, 0xD000, 0xA000, 0, 0 },
	{ "kidniki", KIDNIKI, false, 16, false, 0xA000, 0xD000, 0x8000, 0x2000 },
	{ "spelunkr", SPELUNKR, false, 16, false, 0xA000, 0xC800, 0x8000, 0x2000 },
	{ "spelunk2", SPELUNK2, false, 16, false, 0xA000, 0xC800, 0x9000, 0x1000 },
	{ "youjyudn", YOUJYUDN, true, 8, false, 0xD000, 0xC800, 0x8000, 0x4000 },
	{ "horizon", HORIZON, true, 8, false, 0xD000, 0, 0, 0 },
	{ "bkungfu", BKUNGFU, true, 13, false, 0xC800, 0, 0, 0 },  // (the map is a microcontroller's, and this the RAM by which it is told)
};

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t work[WORK], map[MAP], text[TEXT], sprites[SPRITES];
	uint32_t across, down, textDown; // how far the layers are scrolled
	uint8_t bank[2];                 // of the program: the second only on spelunk2
	uint8_t tileBank, colorBank;     // of the map
	uint8_t hidden;                  // the first and the last eight lines are black
	uint8_t flip;                    // what the program wrote; a switch turns it round
	uint8_t level[2], reads;         // ldrun2's banks: what was written to its two ports, and the reads to come until bank 1
	uint8_t late;
	uint8_t spare[2];
} board;
static struct Blit blit;             // bkungfu's map, and who writes it
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *program, *heights, *texts;
	uint32_t programSize;
	struct ArcTiles tiles, bodies, letters;
	uint32_t dots;                   // a second: a tick is one
	uint32_t line, left;             // dots in a line, and the first that is seen
	uint32_t colors[COLORS];
	uint16_t all[64][8], first[64][8], others[64][8];  // pens for a map's tile of each color: all, only dot 0, all but dot 0
	uint16_t textPens[64][8], spritePens[32][8];
} hw;
static struct ArcZ80Bus bus;
static uint16_t dots[HEIGHT * WIDEST];

static bool is(enum Kind k) {
	return hw.machine->kind == k;
}

// --- Drawing ---

static struct { bool before, letters; } layer;  // of the tiles that are drawn now: those before the sprites
static const uint16_t nobody[8] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };

static struct ArcCell letterCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.text + ((row * 32 + column) * 2 & (TEXT - 1));
	unsigned const other = at[1];
	unsigned color = other & 31, more = (other & 0xC0) << 2;
	switch (hw.machine->kind) {
	case BATTROAD:
		color = other & 7, more = (other & 0x40) << 3 | (other & 0x10) << 4;
		break;
	case SPELUNKR:
	case SPELUNK2:
		color = (other & 15) | board.colorBank << 4, more = (other & 0x10) << 4;
		break;
	case YOUJYUDN:
		color = other & 15;
		break;
	}
	return (struct ArcCell) { at[0] | more, hw.textPens[color], false, false };
}

static struct ArcCell mapCell(unsigned column, unsigned row) {
	unsigned const place = row * 64 + column;
	if (is(KUNGFUM)) {
		unsigned const other = board.map[0x800 + place];
		bool const before = row < 6 || (other & 31) >> 1 >= hw.machine->front;  // (whole tiles, with their dot 0)
		return (struct ArcCell) { board.map[place] | (other & 0xC0) << 2, layer.before && !before ? nobody : hw.all[other & 31], other & 0x20, false };
	}
	if (is(BKUNGFU)) {
		const uint8_t* const at = blit.map + (row * 256 + column) * 2;
		bool const before = row < 6 || (at[1] & 31) >> 1 >= hw.machine->front;
		return (struct ArcCell) { at[0] | (at[1] & 0xE0u) << 3 | (unsigned) board.tileBank << 11, layer.before && !before ? nobody : hw.all[at[1] & 31], false, false };
	}
	const uint8_t* const at = board.map + (place * 2 & (MAP - 1));
	unsigned const other = at[1];
	unsigned color = other & 31, more = (other & 0xC0) << 2;
	bool turned = false, before = (other & 31) >> 1 >= hw.machine->front;
	switch (hw.machine->kind) {
	case BATTROAD:
		color = other & 15, more = (other & 0x40) << 3 | (other & 0x10) << 4, turned = other & 0x20;
		break;
	case LDRUN:
	case LDRUN2:
	case LDRUN3:
		turned = other & 0x20;
		break;
	case LDRUN4:
	case HORIZON:
		more |= (other & 0x20) << 5;
		break;
	case KIDNIKI:
		more = (other & 0xE0) << 3 | board.tileBank << 11, before = (other & 0xE0) == 0xE0;
		break;
	case SPELUNKR:
		color = (other & 15) | board.colorBank << 4, more = (other & 0x10) << 4 | (other & 0x20) << 6 | (other & 0xC0) << 3;
		break;
	case SPELUNK2:
		color = (other & 15) | board.colorBank << 4, more = (other & 0xF0) << 4;
		break;
	case YOUJYUDN:
		more = (other & 0x60) << 3;
		break;
	}
	const uint16_t* const pens = layer.before ? before ? hw.others[color] : nobody : before ? hw.first[color] : hw.all[color];
	return (struct ArcCell) { at[0] | more, pens, turned, false };
}

// lotlot's map has the letters' size and shape.
static struct ArcCell lotlotCell(unsigned column, unsigned row) {
	const uint8_t* const at = board.map + (row * 32 + column) * 2;
	return (struct ArcCell) { at[0] | (at[1] & 0xC0u) << 2, hw.all[at[1] & 31], at[1] & 0x20, false };
}

static void drawMap(struct ArcCanvas* c, bool turned, bool before) {
	layer.before = before;
	unsigned const rows = is(SPELUNKR) || is(SPELUNK2) ? 64 : is(YOUJYUDN) ? 16 : 32;
	if (is(HORIZON) || is(KUNGFUM) || is(BKUNGFU)) {  // (rows that scroll each by itself; or all but the first six)
		unsigned const columns = is(BKUNGFU) ? 256 : 64;
		for (unsigned row = 0; row < 32; row++) {
			unsigned const across = !is(HORIZON) ? row < 6 ? 0 : board.across : board.text[row * 2] | (unsigned) board.text[row * 2 + 1] << 8;
			c->top = turned ? HEIGHT - 8 - (int) row * 8 : (int) row * 8, c->bottom = c->top + 8;
			arcMap(c, &hw.tiles, columns, 32, (across + hw.left) & (columns * 8 - 1), 0, turned, turned, mapCell);
		}
		c->top = 0, c->bottom = HEIGHT;
		return;
	}
	// The map comes two dots late on these boards, and as much too early when the picture is turned: the three programs write two dots more and
	// two dots less. (MAME has that for ldrun4 alone, and the same for both ways round.)
	bool const late = is(LDRUN4) || ((is(KIDNIKI) || is(YOUJYUDN)) && !arcMameLike);
	unsigned const more = late ? turned && !arcMameLike ? 2 : 510 : is(SPELUNK2) ? 511 : 0;
	unsigned const down = is(SPELUNKR) || is(SPELUNK2) ? board.down + 128 : is(LDRUN4) || is(KIDNIKI) || is(YOUJYUDN) ? 0 : board.down;
	arcMap(c, &hw.tiles, 64, rows, (board.across + more + hw.left) & 511, down % (rows * hw.tiles.height), turned, turned, mapCell);
}

static void drawText(struct ArcCanvas* c, bool turned) {
	switch (hw.machine->kind) {
	case BATTROAD:
	case SPELUNKR:
		arcMap(c, &hw.letters, 32, 32, 0, 0, turned, turned, letterCell);
		break;
	case SPELUNK2:
		arcMap(c, &hw.letters, 32, 32, 383, 0, turned, turned, letterCell);
		break;
	case YOUJYUDN:
		arcMap(c, &hw.letters, 32, 32, 64, 0, turned, turned, letterCell);
		break;
	case KIDNIKI:
		arcMap(c, &hw.letters, 32, 64, 0, (board.textDown + 128) & 511, turned, turned, letterCell);
		break;
	case LOTLOT:
		arcMap(c, &hw.letters, 32, 64, 0, 32, turned, turned, letterCell);
		break;
	default:
		break;
	}
}

static void drawSprites(struct ArcCanvas* c, bool turned, bool above) {
	unsigned const count = is(HORIZON) ? SPRITES : 0x100;
	for (unsigned at = 0; at < count; at += 8) {
		const uint8_t* const s = board.sprites + at;
		if (hw.machine->above && !(s[0] & 16) == above) {
			continue;
		}
		unsigned code = s[4] | (s[5] & 7u) << 8;
		unsigned const color = s[0] & (hw.machine->above ? 15 : 31), height = hw.heights[code >> 5 & 31], more = height == 2 ? 3 : height & 3;
		bool const flipX = !(s[5] & 0x40) == turned, flipY = !(s[5] & 0x80) == turned;
		int x = s[6] | (s[7] & 1) << 8, y = 369 - (s[2] | (s[3] & 1) << 8);
		if (height == 1 || height == 2) {
			code &= ~more, y -= (int) more * 16;
		}
		if (turned) {
			x = 496 - x, y = 242 - (int) more * 16 - y;  // (two lines lower than it should be, as on the board)
		}
		for (unsigned i = 0; i <= more; i++) {
			arcDraw(c, &hw.bodies, code + (flipY ? more - i : i), hw.spritePens[color], flipX, flipY, x - (int) hw.left, y + (int) i * 16);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	bool const turned = (board.flip ^ ~*hw.port[SWITCHES2]) & FLIP;
	struct ArcCanvas c = { .dots = dots, .width = arcOutput.width, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	if (is(LOTLOT)) {
		arcMap(&c, &hw.tiles, 32, 64, 0, 32, turned, turned, lotlotCell);
		drawText(&c, turned);
		drawSprites(&c, turned, false);
	} else {
		drawMap(&c, turned, false);
		drawSprites(&c, turned, false);
		if (hw.machine->front < 16 || is(KIDNIKI)) {
			drawMap(&c, turned, true);
		}
		if (hw.machine->above) {
			drawSprites(&c, turned, true);
		}
		drawText(&c, turned);
	}
	arcCanvasShow(&c, 0, 0, hw.colors);
	if (board.hidden) {
		size_t const lines = 8 * (size_t) arcOutput.width;
		memset(arcPicture, 0, lines * 4), memset(arcPicture + 31 * lines, 0, lines * 4);
	}
}

// --- The Z80's bus ---

static void bankMap(uint32_t from, uint16_t at, uint16_t size, unsigned bank) {
	uint32_t const start = from + bank * (uint32_t) size;
	arcZ80Map(&bus, at, (uint16_t) (at + size - 1), start + size <= hw.programSize ? hw.program + start : NULL, NULL);
}

static void bankSet(void) {
	if (hw.machine->bankSize) {
		bankMap(0x10000, hw.machine->bank, hw.machine->bankSize, board.bank[0]);
	}
	if (is(SPELUNK2)) {
		bankMap(0x20000, 0x8000, 0x1000, board.bank[1]);
	}
}

static void bankTo(unsigned bank) {
	board.bank[0] = (uint8_t) bank;
	bankSet();
}

static uint8_t readOther(uint16_t address) {
	if (is(BKUNGFU)) {
		return address >= 0xC800 && address <= 0xCFFF ? blitRead(&blit, address, (int64_t) arcTicks(&board.clock, arcZ80Now()), hw.dots) : 0;
	}
	return is(LDRUN3) ? address == 0xC800 ? 5 : address == 0xCC00 || address == 0xCFFF ? 7 : 0 : 0;  // (a PAL that the program asks now and then)
}

static void low(uint32_t* to, uint8_t data) {
	*to = (*to & 0xFF00) | data;
}

static void high(uint32_t* to, uint8_t data) {
	*to = (*to & 0x00FF) | (uint32_t) data << 8;
}

static void writeOther(uint16_t address, uint8_t data) {
	switch (hw.machine->kind) {
	case KUNGFUM:
		if (address == 0xA000) {
			low(&board.across, data);
		} else if (address == 0xB000) {
			high(&board.across, data);
		}
		break;
	case BKUNGFU:
		if (address >= 0xC800 && address <= 0xCFFF) {
			blitWrite(&blit, hw.texts, address, data, (int64_t) arcTicks(&board.clock, arcZ80Now()), hw.dots);
		}
		break;
	case LDRUN4:
		if (address == 0xC800) {
			bankTo(data & 1);
		}
		break;
	case SPELUNKR:
		switch (address) {
		case 0xD000: low(&board.down, data); break;
		case 0xD001: high(&board.down, data); break;
		case 0xD002: low(&board.across, data); break;
		case 0xD003: high(&board.across, data); break;
		case 0xD004: bankTo(data & 3); break;
		case 0xD005: board.colorBank = data & 1; break;
		}
		break;
	case SPELUNK2:
		switch (address) {
		case 0xD000: low(&board.down, data); break;
		case 0xD001: low(&board.across, data); break;
		case 0xD002:
			high(&board.across, data >> 1 & 1), high(&board.down, data & 1);
			board.colorBank = data >> 2 & 3;
			break;
		case 0xD003:
			board.bank[1] = data >> 6;
			bankTo(data >> 2 & 15);
			break;
		}
		break;
	}
}

// ldrun2's two banks: which one it is depends on the number of the level, which the program writes. How the board gets from one to the other isn't
// known; the program's own test of its ROMs has bank 1 follow bank 0 while it reads.
static uint8_t levelRead(void) {
	if (board.reads && !--board.reads) {
		bankTo(1);
	}
	return 0;
}

static void levelWrite(unsigned port, uint8_t data) {
	enum { ONES = 0x3FD0F8A0 };      // levels 1 to 30, a bit each: those in bank 1
	board.level[port] = data;
	if (port) {
		board.reads = board.level[0] == 0x01 && data == 0x0D ? 2 : 0;
	} else if (data >= 1 && data <= 30) {
		bankTo((uint32_t) ONES >> (data - 1) & 1);
	}
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	return port < PORTS ? (uint8_t) *hw.port[port] : port == 0x80 && is(LDRUN2) ? levelRead() : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (!port) {
		m52SoundSend(arcTicks(&board.clock, arcZ80Now()), data);
		return;
	} else if (port == 1) {
		board.flip = data & FLIP;
		return;
	}
	switch (hw.machine->kind) {
	case BATTROAD:
		switch (port) {
		case 0x80: low(&board.down, data); break;
		case 0x81: high(&board.across, data); break;
		case 0x82: low(&board.across, data); break;
		case 0x83: bankTo(data & 15); break;
		}
		break;
	case LDRUN2:
		if (port == 0x80 || port == 0x81) {
			levelWrite(port & 1, data);
		}
		break;
	case LDRUN3:
		if (port == 0x80) {
			low(&board.down, data);
		} else if (port == 0x81) {
			board.hidden = data & 1;
		}
		break;
	case LDRUN4:
		if (port == 0x82) {
			high(&board.across, data);
		} else if (port == 0x83) {
			low(&board.across, data);
		}
		break;
	case KIDNIKI:
		switch (port) {
		case 0x80: low(&board.across, data); break;
		case 0x81: high(&board.across, data); break;
		case 0x82: low(&board.textDown, data); break;
		case 0x83: high(&board.textDown, data); break;
		case 0x84: board.tileBank = data & 1; break;
		case 0x85: bankTo(data & 15); break;
		}
		break;
	case BKUNGFU:
		switch (port) {
		case 0x80: low(&board.across, data); break;
		case 0x81: high(&board.across, data); break;
		case 0x83: board.tileBank = data & 1; break;
		}
		break;
	case YOUJYUDN:
		switch (port) {
		case 0x80: high(&board.across, data); break;
		case 0x81: low(&board.across, data); break;
		case 0x83: bankTo(data & 1); break;
		}
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Colors ---

// A red, green or blue: TTL outputs, each through a resistor, to a wire with 470 ohms to ground, or none. What is on it at 5 V would be 255.
static unsigned wire(unsigned bits, unsigned count, const double ohms[], bool ground) {
	double const lowest = 0.05, highest = 4.0, inside = 50.0;  // (V; and what a high output has of its own)
	double total = 0.0, sum = 0.0;
	for (unsigned i = 0; i < count; i++) {
		bool const up = bits >> i & 1;
		double const by = 1.0 / (ohms[i] + (up ? inside : 0.0));
		total += by, sum += (up ? highest : lowest) * by;
	}
	return (unsigned) (sum / (total + (ground ? 1.0 / 470.0 : 0.0)) * 255.0 / 5.0 + 0.4);
}

static uint32_t color(unsigned r, unsigned g, unsigned b) {
	static const double ohms[] = { 2200.0, 1000.0, 470.0, 220.0 };
	return wire(r & 15, 4, ohms, true) << 16 | wire(g & 15, 4, ohms, true) << 8 | wire(b & 15, 4, ohms, true);
}

static uint32_t brightest(const uint32_t* from, unsigned count, uint32_t most) {
	for (unsigned i = 0; i < count; i++) {
		uint32_t const light = 299 * (from[i] >> 16) + 587 * (from[i] >> 8 & 255) + 114 * (from[i] & 255);
		most = light > most ? light : most;
	}
	return most;
}

// Such a wire never gets near 5 V: the monitor is set so that the brightest color is white.
static void brighten(uint32_t* colors, unsigned count, uint32_t most) {
	float const by = (float) (255000.0 / most);
	for (unsigned i = 0; i < count; i++) {
		uint32_t to = 0;
		for (unsigned shift = 0; shift < 24; shift += 8) {
			int const level = (int) ((float) (colors[i] >> shift & 255) * by);
			to |= (uint32_t) (level > 255 ? 255 : level) << shift;
		}
		colors[i] = to;
	}
}

static bool colorsLoad(void) {
	const struct ArcMemory *const map = arcMemory("chr_color_proms"), *const sprites = arcMemory("spr_color_proms"), *const text = arcMemory("fg_color_proms");
	unsigned const count = is(SPELUNK2) ? 512 : 256;
	if (!map || map->size < (is(SPELUNK2) ? 0x400u : 0x300u) || !sprites || sprites->size < 0x300 || (is(BATTROAD) && (!text || text->size < 32))
			|| (is(LOTLOT) && (!text || text->size < 0x300))) {
		return false;
	}
	for (unsigned i = 0; i < count; i++) {
		hw.colors[i] = is(SPELUNK2) ? color(map->data[i], map->data[i] >> 4, map->data[0x200 + i])
			: color(map->data[i], map->data[0x100 + i], map->data[0x200 + i]);
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[SPRITE_COLORS + i] = color(sprites->data[i], sprites->data[0x100 + i], sprites->data[0x200 + i]);
		hw.colors[TEXT_COLORS + i] = is(LOTLOT) ? color(text->data[i], text->data[0x100 + i], text->data[0x200 + i]) : 0;
	}
	uint32_t most = brightest(hw.colors, count, 1);
	most = brightest(hw.colors + SPRITE_COLORS, 256, most);
	most = is(LOTLOT) ? brightest(hw.colors + TEXT_COLORS, 256, most) : most;
	brighten(hw.colors, count, most), brighten(hw.colors + SPRITE_COLORS, 256, most), brighten(hw.colors + TEXT_COLORS, 256, most);
	if (is(BATTROAD)) {
		static const double ohms[] = { 1000.0, 470.0, 220.0 };
		for (unsigned i = 0; i < 32; i++) {
			unsigned const c = text->data[i];
			hw.colors[TEXT_COLORS + i] = wire(c >> 6, 2, ohms + 1, false) << 16 | wire(c >> 3 & 7, 3, ohms, false) << 8 | wire(c & 7, 3, ohms, false);
		}
	}
	for (unsigned i = 0; i < 64; i++) {
		for (unsigned dot = 0; dot < 8; dot++) {
			uint16_t const pen = (uint16_t) ((i * 8 + dot) & 511);
			hw.all[i][dot] = pen, hw.first[i][dot] = dot ? ARC_CLEAR : pen, hw.others[i][dot] = dot ? pen : ARC_CLEAR;
			hw.textPens[i][dot] = !dot ? ARC_CLEAR : is(BATTROAD) ? (uint16_t) (TEXT_COLORS + (i & 7) * 4 + (dot & 3))
				: is(LOTLOT) ? (uint16_t) (TEXT_COLORS + (i & 31) * 8 + dot) : is(YOUJYUDN) ? (uint16_t) (128 + (i & 15) * 8 + dot) : pen;
			hw.spritePens[i & 31][dot] = dot ? (uint16_t) (SPRITE_COLORS + (i & 31) * 8 + dot) : ARC_CLEAR;
		}
	}
	return true;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const bodies = arcMemory("gfx2"), *const letters = arcMemory("gfx3");
	if (!tiles || !bodies) {
		return false;
	}
	// Three planes, a third of the ROMs each, the highest bit's last; the letters' and all of lotlot's the other way round
	uint32_t const third = tiles->size / 3 * 8, large = bodies->size / 3 * 8;
	struct ArcLayout tile = { .width = 8, .height = is(YOUJYUDN) ? 16 : 8, .planes = 3, .plane = { 2 * third, third, 0 } };
	struct ArcLayout body = { .width = 16, .height = 16, .planes = 3, .count = large / 256, .step = 256, .plane = { 2 * large, large, 0 } };
	tile.step = tile.height * 8, tile.count = third / tile.step;
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = i, tile.y[i] = i * 8;
		body.x[i] = i / 8 * 128 + i % 8, body.y[i] = i * 8;
	}
	struct ArcLayout letter = { .width = 12, .height = 8, .planes = 3 };
	uint32_t const other = letters ? letters->size * 8 / (is(BATTROAD) ? 2 : 3) : 0;
	uint32_t second = 64;            // from a line's first four dots to the other eight
	if (is(BATTROAD)) {
		letter.width = 8, letter.planes = 2, letter.step = 64, second = 0;
	} else if (is(LOTLOT)) {
		letter.height = 10, letter.step = 256, second = 128;
	} else if (is(SPELUNKR) || is(SPELUNK2)) {
		letter.step = 64, second = other / 2;
	} else {
		letter.step = 128;
	}
	letter.count = is(SPELUNKR) || is(SPELUNK2) ? other / 2 / 64 : letter.step ? other / letter.step : 0;
	for (unsigned i = 0; i < 12; i++) {
		letter.x[i] = second ? i < 4 ? i : second + i - 4 : i, letter.y[i] = i * 8;
	}
	letter.plane[1] = other, letter.plane[2] = 2 * other;
	if (is(LOTLOT)) {
		struct ArcLayout map = letter;
		map.count = third / 256, map.plane[1] = third, map.plane[2] = 2 * third;
		return arcTilesLoad(&hw.tiles, tiles, &map) && arcTilesLoad(&hw.bodies, bodies, &body) && arcTilesLoad(&hw.letters, letters, &letter);
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.bodies, bodies, &body)
		&& (!hw.machine->text || arcTilesLoad(&hw.letters, letters, &letter));
}

static void clockSet(void) {
	// (Everything has the one crystal. MAME gives horizon's Z80 the faster one's clock.)
	uint32_t const hertz = arcMameLike && is(HORIZON) ? 4000000 : hw.dots / 2;
	board.clock.hertz = (uint64_t) hertz * arcCpuPercent / 100, board.clock.base = hw.dots;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	arcZ80Loaded(&board.cpu);
	board.across &= 0xFFFF, board.down &= 0xFFFF, board.textDown &= 0xFFFF;
	blit.start = blit.drawn >= 0x10000 || blit.start > hw.dots || blit.start < -(int64_t) hw.dots ? BLIT_IDLE : blit.start;
	board.bank[0] &= 15, board.bank[1] &= 3, board.tileBank &= 1, board.colorBank &= 3, board.late &= 1;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies), arcTilesFree(&hw.letters);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const heights = arcMemory("spr_height_prom"), *const texts = arcMemory("blitterdat");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	hw.dots = hw.machine && hw.machine->narrow ? 18432000 / 3 : 24000000 / 3;
	if (!hw.machine || !program || program->size < 0xC000 || !heights || heights->size < 32 || (is(BKUNGFU) && (!texts || texts->size < 0x10000)) || !colorsLoad() || !tilesLoad()
			|| !m52SoundLoad(M52SOUND_M62, arcMemory("irem_audio:iremsound"), hw.dots)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	hw.program = program->data, hw.programSize = program->size, hw.heights = heights->data, hw.texts = texts ? texts->data : NULL;
	hw.line = m->narrow ? 384 : 512, hw.left = m->narrow ? 128 : 64;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, is(LDRUN3) || is(HORIZON) || is(BKUNGFU) ? 0xBFFF : 0x7FFF, hw.program, NULL);
	if (is(BKUNGFU)) {
		arcZ80Map(&bus, 0xC000, 0xC1FF, board.sprites, board.sprites);
	} else {
		arcZ80Map(&bus, m->map, (uint16_t) (m->map + (is(SPELUNKR) || is(SPELUNK2) ? 0x1FFF : is(YOUJYUDN) ? 0x7FF : 0xFFF)), board.map, board.map);
		arcZ80Map(&bus, 0xC000, is(HORIZON) ? 0xC1FF : 0xC0FF, is(HORIZON) ? board.sprites : NULL, board.sprites);
	}
	if (m->text) {
		arcZ80Map(&bus, m->text, (uint16_t) (m->text + (m->text == 0xC800 ? 0x7FF : 0xFFF)), board.text, board.text);
	} else if (is(HORIZON)) {
		arcZ80Map(&bus, 0xC800, 0xC8FF, board.text, board.text);
	}
	arcZ80Map(&bus, 0xE000, 0xEFFF, board.work, board.work);
	bankSet();

	arcOutput.width = m->narrow ? 256 : 384, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.dots / (hw.line * LINES);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xE000 };
	arcWatched[1] = (struct ArcWork) { is(BKUNGFU) ? blit.map : board.map, MAP, m->map };
	arcWatched[2] = (struct ArcWork) { board.text, TEXT, m->text };
	arcWatched[3] = (struct ArcWork) { board.sprites, SPRITES, 0xC000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) &board.across, 4, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) &board.down, 4, 0 };
	if (is(BKUNGFU)) {
		arcStatePart(&blit, sizeof(blit), NULL);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	blitPower(&blit);
	board.cpu.vector = 0xFF, board.cpu.event = INT64_MAX;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
	m52SoundPower();
	bankSet();
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const length = hw.line * LINES;
	clockSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, length));
	blitTo(&blit, length, hw.dots);
	blit.start -= blit.start == BLIT_IDLE ? 0 : (int64_t) length;
	draw();
	m52SoundFrame(length);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, length));
}

static void mode(void) {
}

const struct ArcBoard m62Board = { "Irem's M62", load, unload, power, frame, mode };
