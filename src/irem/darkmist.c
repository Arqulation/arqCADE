/* Copyright (c) David Haywood, Nicola Salmoria, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/darkmist.cpp (BSD-3-Clause). */

// Seibu's board of darkmist (1986): an encrypted Z80, a map of 512 by 64 tiles of 16 dots in ROM, one of 64 by 256 before it, 128 sprites and a map of
// text, each of which goes through a PROM that names its colors and those that are clear, and a T5182 with a YM2151.

#include "darkmist.h"
#include "../tiles.h"
#include "t5182.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 4000000, SOUND_HERTZ = 14318180 / 4, LINES = 256, LINE = 1000, TICKS_FRAME = LINES * LINE, BASE_HERTZ = 60 * TICKS_FRAME,
	WIDTH = 256, HEIGHT = 224, TOP = 16, BLANK = 16,  // lines from the blank's start to line 0, where the Z80 is asked again
	ENCRYPTED = 0x8000, BANK = 0x4000, BANKED = 0x10000, COLORS = 256, BODIES = 0x1000, BODY = 32,
	BODIES_ON = 1, FRONT_ON = 2, REAR_ON = 4, TEXT_ON = 16, BANK_BIT = 0x80, CLEAR = 0x40,
	RST_08 = 0xCF, RST_10 = 0xD7,
};
enum Port { P1, P2, START, DSW1, DSW2, UNK, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t work[0x1000], bodies[BODIES], text[0x800];
	uint8_t colors[2][COLORS];
	uint8_t scrolls[0x20];
	uint8_t control, bodyBank, late, spare[5];
} board;
enum Layer { REAR, FRONT, BODY_LAYER, TEXT, LAYERS };
static struct {
	const uint32_t* port[PORTS];
	uint8_t* program;
	const uint8_t *rearMap, *frontMap, *looks[LAYERS];
	struct ArcTiles tiles[LAYERS];
	uint16_t pens[LAYERS][COLORS], bodyPens[COLORS];             // 256 for each layer
	uint8_t opcodes[ENCRYPTED];
} hw;
static struct ArcZ80Bus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell romCell(enum Layer layer, const uint8_t* cell) {
	return (struct ArcCell) { cell[0] | (cell[1] & 3) << 8, hw.pens[layer] + (cell[1] >> 4) * 16, false, false };
}

static struct ArcCell rearCell(unsigned column, unsigned row) {
	return romCell(REAR, &hw.rearMap[2 * (row * 512 + column)]);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return romCell(FRONT, &hw.frontMap[2 * (row * 64 + column)]);
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, looks = board.text[0x400 + at];
	return (struct ArcCell) { board.text[at] | (looks & 1) << 8, hw.pens[TEXT] + (looks >> 1 & 15) * 16, false, false };
}

static unsigned scroll(unsigned at) {
	unsigned const low = board.scrolls[at], high = board.scrolls[at - 1];
	return (low << 1 & 0xFF) | low >> 7 | ((high << 4 | high << 12) & 0xFF00);
}

enum { DOTS = WIDTH * HEIGHT };
static uint16_t dots[DOTS];
static uint16_t picture[DOTS];

static void layerPut(enum Layer layer) {
	static const uint8_t first[LAYERS] = { 0x80, 0x00, 0x40, 0xC0 };
	for (unsigned i = 0; i < DOTS; i++) {
		unsigned const dot = dots[i] % COLORS, of = dots[i] / COLORS;
		if (dots[i] != ARC_CLEAR && !(hw.looks[layer][dot] & CLEAR)) {
			picture[i] = (uint16_t) ((hw.looks[of][dot] & 0x3F) | first[of]);
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (int i = BODIES - BODY; i >= 0; i -= BODY) {  // the first one lies on top
		const uint8_t* const s = &board.bodies[i];
		// (bit 0 of the second byte isn't known: MAME shows random colors then)
		arcDraw(c, &hw.tiles[BODY_LAYER], s[0] | (s[1] & 0x20 ? (unsigned) board.bodyBank << 8 : 0), hw.bodyPens + (s[1] >> 1 & 15) * 16, s[1] & 0x80, s[1] & 0x40, s[3], s[2] - TOP);
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[COLORS + 1];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = board.colors[0][i], high = board.colors[1][i];
		colors[i] = (high & 15) * 0x11u << 16 | (low >> 4) * 0x11u << 8 | (low & 15) * 0x11u;
	}
	colors[COLORS] = 0;
	for (unsigned i = 0; i < DOTS; i++) {
		picture[i] = COLORS;                     // (black, where nothing is)
	}
	arcCanvasStart(&canvas, ARC_CLEAR);
	if (board.control & REAR_ON) {
		arcMap(&canvas, &hw.tiles[REAR], 512, 64, scroll(0x02), scroll(0x06) + TOP, false, false, rearCell);
		layerPut(REAR);
	}
	if (board.control & FRONT_ON) {
		arcMap(&canvas, &hw.tiles[FRONT], 64, 256, scroll(0x0A), scroll(0x0E) + TOP, false, false, frontCell);
		layerPut(FRONT);
	}
	if (board.control & BODIES_ON) {
		if (!arcMameLike) {                      // (MAME asks the sprites' PROM about the map's dots too, where there is no sprite)
			arcCanvasStart(&canvas, ARC_CLEAR);
		}
		bodiesDraw(&canvas);
		layerPut(BODY_LAYER);
	}
	if (board.control & TEXT_ON) {
		arcMap(&canvas, &hw.tiles[TEXT], 32, 32, 0, TOP, false, false, letterCell);
		layerPut(TEXT);
	}
	for (unsigned i = 0; i < DOTS; i++) {
		arcPicture[i] = colors[picture[i]];
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	if (at >= 0xD600 && at < 0xD680) {
		return t5182Read(nowTicks(), at & 0x7F);
	}
	if (at >= 0xD400 && at < 0xD420) {
		return board.scrolls[at - 0xD400];
	}
	switch (at) {
	case 0xC801: return (uint8_t) *hw.port[P1];
	case 0xC802: return (uint8_t) *hw.port[P2];
	case 0xC803: return (uint8_t) *hw.port[START];
	case 0xC806: return (uint8_t) *hw.port[DSW1];
	case 0xC807: return (uint8_t) *hw.port[DSW2];
	case 0xC808: return (uint8_t) *hw.port[UNK];
	case 0xD681: return t5182Busy(nowTicks());
	default: return 0;
	}
}

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + BANKED + (board.control & BANK_BIT ? BANK : 0), NULL);
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD600 && at < 0xD680) {
		t5182Write(nowTicks(), at & 0x7F, data);
	} else if (at >= 0xD400 && at < 0xD420) {
		board.scrolls[at - 0xD400] = data;
	} else {
		switch (at) {
		case 0xC804:
			board.control = data;
			bankSet();
			break;
		case 0xC805: board.bodyBank = data; break;
		case 0xD680: t5182Ask(nowTicks()); break;
		case 0xD682: case 0xD683: t5182Hold(nowTicks(), at == 0xD682); break;
		default: break;
		}
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	board.late &= 1;
	bankSet();
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

// A number whose bits come from another's: `from` names the one that each comes from, the highest first
static uint32_t shuffled(uint32_t value, const uint8_t* from, unsigned count) {
	uint32_t made = 0;
	for (unsigned i = 0; i < count; i++) {
		made = made << 1 | (value >> from[i] & 1);
	}
	return made;
}

enum { LARGEST = 0x40000 };
static uint8_t sorted[LARGEST];

// The tiles' ROMs have the data lines of each pair, and their address lines below `high`, in an order of their own
static void romsSort(struct ArcMemory* m, const uint8_t* lines, unsigned count) {
	static const uint8_t data[16] = { 9, 14, 7, 2, 6, 8, 3, 15, 10, 13, 5, 12, 0, 11, 4, 1 };
	uint32_t const half = m->size / 2, low = (1u << count) - 1;
	for (uint32_t i = 0; i < half; i++) {
		uint32_t const pair = shuffled((uint32_t) m->data[i] << 8 | m->data[i + half], data, 16);
		sorted[i] = (uint8_t) (pair >> 8), sorted[i + half] = (uint8_t) pair;
	}
	for (uint32_t i = 0; i < m->size; i++) {
		m->data[i] = sorted[(i & ~low) | shuffled(i, lines, count)];
	}
}

static bool tilesLoad(enum Layer layer, const char* tag, const uint8_t* lines, unsigned count) {
	struct ArcMemory* const m = (struct ArcMemory*) arcMemory(tag);
	unsigned const side = layer == TEXT ? 8 : 16;
	if (!m || m->size > LARGEST) {
		return false;
	}
	romsSort(m, lines, count);
	uint32_t const half = m->size / 2 * 8;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .count = half / (side * side * 2), .step = side * side * 2,
		.plane = { 0, 4, half, half + 4 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i & 3) + (i >> 2) * 8, l.y[i] = i * side * 2;
	}
	return arcTilesLoad(&hw.tiles[layer], m, &l);
}

static const uint8_t* mapLoad(const char* tag, uint32_t bytes, const uint8_t* lines) {
	struct ArcMemory* const m = (struct ArcMemory*) arcMemory(tag);
	if (!m || m->size < bytes) {
		return NULL;
	}
	memcpy(sorted, m->data, bytes);
	for (uint32_t i = 0; i < bytes; i++) {
		m->data[i] = sorted[shuffled(i, lines, 16)];
	}
	return m->data;
}

// The program's first half is encrypted, opcodes and data each their own way
static void decrypt(void) {
	for (unsigned at = 0; at < ENCRYPTED; at++) {
		uint8_t code = hw.program[at], data = code;
		code ^= !(at & 0x20) && at & 0x08 ? 0x20 : 0;
		data ^= !(at & 0x20) && at & 0x0A ? 0x20 : 0;
		code ^= at & 0x200 && at & 0x408 ? 0x10 : 0;
		if ((at & 0x220) != 0x200) {             // bits 4 and 2 change places
			code = (uint8_t) ((code & 0xEB) | (code & 0x10) >> 2 | (code & 0x04) << 2);
			data = (uint8_t) ((data & 0xEB) | (data & 0x10) >> 2 | (data & 0x04) << 2);
		}
		hw.opcodes[at] = code, hw.program[at] = data;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "START", "DSW1", "DSW2", "UNK" };
	static const char* const lookTags[LAYERS] = { "bg_clut", "fg_clut", "spr_clut", "tx_clut" };
	static const uint8_t letterLines[13] = { 12, 3, 2, 1, 11, 10, 9, 8, 0, 7, 6, 5, 4 }, tileLines[14] = { 13, 5, 4, 3, 2, 12, 11, 10, 9, 8, 1, 0, 7, 6 };
	static const uint8_t bodyLines[15] = { 14, 12, 11, 10, 9, 8, 5, 4, 3, 13, 7, 6, 1, 0, 2 };
	static const uint8_t rearLines[16] = { 7, 6, 5, 4, 3, 15, 14, 13, 12, 9, 8, 2, 1, 11, 10, 0 }, frontLines[16] = { 15, 6, 5, 4, 3, 12, 11, 10, 9, 14, 13, 2, 1, 8, 7, 0 };
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory *const program = (struct ArcMemory*) arcMemory("maincpu"), *const music = (struct ArcMemory*) arcMemory("t5182:external");
	bool there = program && program->size >= BANKED + 2 * BANK && music;
	for (unsigned i = 0; i < LAYERS; i++) {
		const struct ArcMemory* const m = arcMemory(lookTags[i]);
		there = there && m && m->size >= COLORS;
		hw.looks[i] = m ? m->data : NULL;
	}
	for (uint32_t i = 0; there && i < music->size; i++) {  // (the lines between the music's ROM and the T5182 are crossed)
		unsigned const d = music->data[i];
		music->data[i] = (uint8_t) ((d & 0x81) | (d & 0x02) << 5 | (d & 0x04) << 3 | (d & 0x08) << 1 | (d & 0x10) >> 1 | (d & 0x20) >> 3 | (d & 0x40) >> 5);
	}
	if (!there || !tilesLoad(TEXT, "tx_gfx", letterLines, 13) || !tilesLoad(REAR, "bg_gfx", tileLines, 14) || !tilesLoad(FRONT, "fg_gfx", tileLines, 14)
		|| !tilesLoad(BODY_LAYER, "spr_gfx", bodyLines, 15) || !(hw.rearMap = mapLoad("bg_map", 0x10000, rearLines))
		|| !(hw.frontMap = mapLoad("fg_map", 0x8000, frontLines)) || !t5182Load(SOUND_HERTZ, BASE_HERTZ, 1.0)) {
		unload();
		snprintf(problem, size, "ROMs are missing, of the set or of its sound chip (t5182.zip, which belongs beside the game's zip)");
		return false;
	}
	hw.program = program->data;
	decrypt();
	for (unsigned i = 0; i < COLORS; i++) {
		for (unsigned l = 0; l < LAYERS; l++) {
			hw.pens[l][i] = (uint16_t) (l * COLORS + i);
		}
		hw.bodyPens[i] = i % 16 ? hw.pens[BODY_LAYER][i] : ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, ENCRYPTED - 1, hw.program, NULL);
	for (unsigned page = 0; page < ENCRYPTED >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	arcZ80Map(&bus, 0xD000, 0xD0FF, board.colors[0], board.colors[0]);
	arcZ80Map(&bus, 0xD200, 0xD2FF, board.colors[1], board.colors[1]);
	arcZ80Map(&bus, 0xD800, 0xDFFF, board.text, board.text);
	arcZ80Map(&bus, 0xE000, 0xEFFF, board.work, board.work);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.bodies, board.bodies);
	bankSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcWork = (struct ArcWork) { board.work, sizeof(board.work), 0xE000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.bodies, sizeof(board.bodies), 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.text, sizeof(board.text), 0xD800 };
	arcWatched[3] = (struct ArcWork) { board.colors[0], sizeof(board.colors[0]), 0xD000 };
	arcWatched[4] = (struct ArcWork) { board.colors[1], sizeof(board.colors[1]), 0xD200 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	bankSet();
	t5182Power();
	arcZ80Power(&board.cpu);
}

static void ask(uint8_t restart) {
	board.cpu.irq = 1, board.cpu.vector = restart;
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	if (!board.late) {
		ask(RST_10);
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, BLANK * LINE));
	ask(RST_08);
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	t5182Frame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard darkmistBoard = { "Seibu's board of darkmist", load, unload, power, frame, mode };
