/* Copyright (c) Bryan McPhail, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/snk68.cpp, prehisle.cpp, bbusters.cpp, mechatt.cpp and snk_bbusters_spr.cpp (BSD-3-Clause). */

// SNK's 68000 boards of 1988 and 1989, with the same sound part. One kind has letters over the columns of sprites that Alpha Denshi's boards have too;
// one has a landscape in ROM, a second map, letters and plain sprites; and two have two maps, letters, large sprites that can be made smaller, and
// light guns.

#include "snk68k.h"

#include <stdio.h>
#include <string.h>

#include "../tiles.h"
#include "alphaspr.h"
#include "snksound.h"

enum {
	BASE = 72000000, TICKS_LINE = 384 * 12, LINES = 264, TICKS = TICKS_LINE * LINES, TOP = 16, HEIGHT = 224, BOTTOM = TOP + HEIGHT,
	BLANK_LINES = LINES - HEIGHT, MAME_TICKS = BASE / 60, MAME_BLANK = MAME_TICKS / 256 * 32,  // (the last two: of the boards with guns)
	SIDE = 256, WIDE = 512, PENS = 16, HUES = 2048, FIELDS = 2, FIELD_WORDS = 0x2000, TEXT_WORDS = 0x1000, RAM_WORDS = 0x8000, LIST_WORDS = 0x800,
	KEPT_WORDS = 0x80, KEPT_BYTES = 2 * KEPT_WORDS,
};
enum Kind { POW, SEARCHAR, PREHISLE, BBUSTERS, MECHATT };
enum Port { P1, P2, SYSTEM, SWITCHES_1, SWITCHES_2, EXTRA_1, EXTRA_2, EXTRA_3, EXTRA_4, EXTRA_5, EXTRA_6, PORTS };

struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz;
	uint8_t level;                       // of the interrupt that comes with each blank
	bool eitherWay;                      // pow: its sprites have a bit for each way that they are turned over
	const char* ports[PORTS];
	struct { const char *tag, *scale; } sprites[2];
	uint16_t fieldBase[FIELDS], objectBase[2], hues;
	uint8_t columns;                     // of a map, in 32nds
	struct { uint32_t text, objects, fields[FIELDS], hues; } at;  // where its memories are
};
#define ROLLS .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "ROT1", "ROT2" }
static const struct Machine machines[] = {
	{ .name = "pow", POW, 9000000, 1, true, .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, .hues = 2048, .at = { 0x100000, 0x200000, { 0 }, 0x400000 } },
	{ .name = "powbl", POW, 9000000, 1, true, .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, .hues = 2048, .at = { 0x100000, 0x200000, { 0 }, 0x400000 } },
	{ .name = "streetsm", POW, 9000000, 1, false, .ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, .hues = 2048, .at = { 0x100000, 0x200000, { 0 }, 0x400000 } },
	{ .name = "searchar", SEARCHAR, 9000000, 1, false, ROLLS, .hues = 2048, .at = { 0x200000, 0x100000, { 0 }, 0x400000 } },
	{ .name = "prehisle", PREHISLE, 9000000, 4, false, .ports = { "P1", "P2", "COIN", "DSW0", "DSW1" }, .fieldBase = { 512, 768 }, .objectBase = { 256 }, .hues = 1024,
		.columns = 8, .at = { 0x090000, 0x0A0000, { 0x0B0000 }, 0x0D0000 } },
	{ .name = "bbusters", BBUSTERS, 12000000, 6, false, .ports = { "IN0", "IN1", "COINS", "DSW1", "DSW2", "GUNY1", "GUNX1", "GUNY2", "GUNX2", "GUNY3", "GUNX3" },
		.sprites = { { "sprites1", "sprites1:scale_table" }, { "sprites2", "sprites2:scale_table" } }, .fieldBase = { 768, 1280 }, .objectBase = { 256, 512 }, .hues = 2048,
		.columns = 4, .at = { 0x090000, 0x0A0000, { 0x0B0000, 0x0B2000 }, 0x0D0000 } },
	{ .name = "mechatt", MECHATT, 12000000, 4, false, .ports = { "IN0", "DSW1", NULL, NULL, NULL, "GUNX1", "GUNY1", "GUNX2", "GUNY2" },
		.sprites = { { "sprites", "sprites:scale_table" } }, .fieldBase = { 512, 768 }, .objectBase = { 256 }, .hues = 1024,
		.columns = 8, .at = { 0x090000, 0x0A0000, { 0x0B0000, 0x0C0000 }, 0x0D0000 } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	int64_t converted;                   // bbusters: when its ADC is ready, or INT64_MAX
	uint16_t ram[RAM_WORDS], text[TEXT_WORDS], fields[FIELDS][FIELD_WORDS], more[0x1000], objects[RAM_WORDS], hues[HUES];
	uint16_t shown[2][LIST_WORDS];       // the sprites with sizes, as they were a picture before
	uint16_t scroll[FIELDS][2], result;
	uint8_t dim[HUES / 8];
	uint8_t flip, axis, bank, inverted;
	uint8_t channel, divider, blankAsks, resultAsks;
	uint8_t late, spare[7];
} board;
static uint16_t kept[KEPT_WORDS];            // bbusters' EEPROM
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles text, fields[FIELDS], sprites[2];
	const uint8_t *landscape, *scale[2];
	uint32_t ticks, blank;
} hw;
static struct Arc68kBus bus;
static uint16_t dots[SIDE * SIDE], objectDots[2][WIDE * SIDE];
static uint16_t textPens[PENS][PENS], solidPens[PENS][PENS], fieldPens[FIELDS][PENS][PENS], objectPens[128][PENS];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
enum { FRONT = 0x4000, LETTER = 0x8000, HUE = 0x7FF };  // prehisle's dots of the second map and of the letters

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}
static uint8_t portByte(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// --- The picture: columns of sprites under letters ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const at = 2 * (column * 32 + row);
	uint16_t const word = board.text[at];
	if (hw.machine->kind == POW) {
		return (struct ArcCell) { .tile = (uint32_t) board.bank << 8 | (word & 0xFF), .pens = textPens[board.text[at + 1] & 7] };
	}
	return (struct ArcCell) { .tile = word & 0x7FF, .pens = word & 0x8000 ? solidPens[word >> 12 & 7] : textPens[word >> 12 & 7] };
}

static struct AlphaPicture columnsPicture(void) {
	bool const pow = hw.machine->eitherWay;
	return (struct AlphaPicture) {
		.sprites = { .tiles = &hw.sprites[0], .ram = board.objects, .pens = objectPens, .groupMask = 0x7F, .tileMask = pow ? 0x3FFF : 0x7FFF,
			.acrossBit = pow ? 0x4000 : board.axis ? 0 : 0x8000, .downBit = pow || board.axis ? 0x8000 : 0, .fine = 4, .turned = board.flip },
		.hues = { board.hues, board.dim, HUES }, .text = &hw.text, .letter = letterCell,
	};
}

// --- The pictures: maps, letters and other sprites ---

static struct ArcCell plainLetter(unsigned column, unsigned row) {
	uint16_t const word = board.text[row * 32 + column];
	return (struct ArcCell) { .tile = word & 0xFFF, .pens = textPens[word >> 12] };
}
static struct ArcCell field0(unsigned column, unsigned row) {
	uint16_t const word = board.fields[0][column * 32 + row];
	bool const turns = hw.machine->kind == PREHISLE;
	return (struct ArcCell) { .tile = word & (turns ? 0x7FF : 0xFFF), .pens = fieldPens[0][word >> 12], .flipY = turns && word & 0x800 };
}
static struct ArcCell field1(unsigned column, unsigned row) {
	uint16_t const word = board.fields[1][column * 32 + row];
	return (struct ArcCell) { .tile = word & 0xFFF, .pens = fieldPens[1][word >> 12] };
}
static struct ArcCell landscape(unsigned column, unsigned row) {
	const uint8_t* const word = hw.landscape + 2 * (column * 32 + row);
	return (struct ArcCell) { .tile = (word[0] & 7u) << 8 | word[1], .pens = fieldPens[1][word[0] >> 4], .flipX = word[0] & 8 };
}

static void coloredShow(void) {  // 4 bits for each color
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[HUES];
	for (unsigned i = 0; i < hw.machine->hues; i++) {
		uint32_t const v = board.hues[i];
		colors[i] = ((v >> 12) << 16 | (v >> 8 & 15) << 8 | (v >> 4 & 15)) * 17;
	}
	for (unsigned i = 0; i < SIDE * HEIGHT; i++) {
		arcPicture[i] = colors[dots[TOP * SIDE + i] & HUE];
	}
}

static void prehisleShow(void) {
	bool const flip = board.flip;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.fields[1], 1024, 32, board.scroll[1][0], board.scroll[1][1], flip, flip, landscape);
	arcMap(&canvas, &hw.fields[0], 256, 32, board.scroll[0][0], board.scroll[0][1], flip, flip, field0);
	arcMap(&canvas, &hw.text, 32, 32, 0, 0, flip, flip, plainLetter);
	struct ArcCanvas objects = { .dots = objectDots[0], .width = SIDE, .height = SIDE };
	arcCanvasStart(&objects, ARC_CLEAR);
	for (const uint16_t* s = board.objects; s < board.objects + 0x400; s += 4) {  // the last one is above the others, even where a map hides it
		int x = s[1] & 0x1FF, y = s[0] & 0x1FF;
		x -= x & 0x100 ? 0x200 : 0, y -= y & 0x100 ? 0x200 : 0;
		arcDraw(&objects, &hw.sprites[0], s[2] & 0x1FFF, objectPens[s[3] >> 12], !(s[2] & 0x4000) == flip, !(s[2] & 0x8000) == flip, flip ? 240 - x : x, flip ? 240 - y : y);
	}
	for (unsigned i = TOP * SIDE; i < BOTTOM * SIDE; i++) {
		enum { ABOVE = 4 * PENS };                       // the first four groups of colors are over the second map
		uint16_t const object = objectDots[0][i], dot = dots[i];
		unsigned const base = hw.machine->objectBase[0];
		if (object != ARC_CLEAR && !(dot & LETTER) && !(dot & FRONT && object >= base + ABOVE)) {
			dots[i] = object;
		}
	}
	coloredShow();
}

// A sprite of 16, 32, 64 or 128 dots a side. A ROM says which of its lines are to be seen at each size; across, it is evenly made narrower.
static void sizedDraw(unsigned chip, const uint16_t* s) {
	static const struct { uint8_t mask; uint16_t table; } sizes[4] = { { 7, 0x387F }, { 15, 0x707F }, { 31, 0xA07F }, { 63, 0xC07F } };
	enum { ACROSS = 0x800, DOWN = 0x400, ONE = 0x10000 };
	uint16_t const how = s[0], tile = s[1];
	if ((how == 0x00F7 || how == 0xFFFF || how == 0x43F9) && (tile == 0x3FFF || tile == 0xFFFF || tile == 0x0001)) {
		return;                                          // (what the programs write into places without a sprite)
	}
	int x = s[2], y = (int16_t) s[3];
	x = x & 0x200 ? (x & 0xFF) - 0x100 : x;
	y = y > 320 || y < -256 ? y & 0x1FF : y;
	unsigned const block = how >> 8 & 3, small = how & sizes[block].mask;
	int const size = 16 << block, count = size - (int) small, step = count * ONE / size;
	const uint8_t* line = hw.scale[chip] + sizes[block].table + 0x80 * small;
	const uint16_t* const pens = objectPens[chip << 4 | how >> 12];
	for (int i = 0; i < count; i++, y++, line--) {
		if (y < TOP || y >= BOTTOM) {
			continue;
		}
		uint16_t* const to = objectDots[chip] + y * WIDE;
		unsigned const down = (uint8_t) (how & DOWN ? *line : size - *line - 1);
		int at = how & ACROSS ? (count - 1) * ONE : 0;
		for (int across = 0; across < size; across++, at += how & ACROSS ? -step : step) {
			unsigned code = tile & 0x3FFF;
			for (unsigned bit = 0; bit < block; bit++) {
				code += ((down >> (4 + bit) & 1) << 1 | ((unsigned) across >> (4 + bit) & 1)) << (2 * bit);
			}
			uint8_t const dot = hw.sprites[chip].dots[(code % hw.sprites[chip].count) * 256 + (down & 15) * 16 + ((unsigned) across & 15)];
			if (dot != 15) {
				to[(x + (at >> 16)) & (WIDE - 1)] = pens[dot];
			}
		}
	}
}

enum Which { LOW, HIGH, ALL };  // of a sprite chip's groups of colors: the last four are behind the first map
static void objectsMix(unsigned chip, enum Which which) {
	for (unsigned y = TOP; y < BOTTOM; y++) {
		const uint16_t* const from = objectDots[chip] + y * WIDE;
		uint16_t* const to = dots + y * SIDE;
		for (unsigned x = 0; x < SIDE; x++) {
			if (from[x] != ARC_CLEAR && (which == ALL || ((from[x] & 0xC0) == 0xC0) == (which == HIGH))) {
				to[x] = from[x];
			}
		}
	}
}

static void sizedShow(void) {
	const struct Machine* const m = hw.machine;
	unsigned const chips = m->sprites[1].tag ? 2 : 1, behind = chips - 1, columns = m->columns * 32u;
	memset(objectDots, 0xFF, sizeof(objectDots));
	for (unsigned chip = 0; chip < chips; chip++) {
		for (unsigned i = 0; i < LIST_WORDS; i += 4) {
			sizedDraw(chip, board.shown[chip] + i);
		}
	}
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.fields[1], columns, 32, board.scroll[1][0], board.scroll[1][1], false, false, field1);
	objectsMix(behind, HIGH);
	arcMap(&canvas, &hw.fields[0], columns, 32, board.scroll[0][0], board.scroll[0][1], false, false, field0);
	objectsMix(behind, LOW);
	if (behind) {
		objectsMix(0, ALL);
	}
	arcMap(&canvas, &hw.text, 32, 32, 0, 0, false, false, plainLetter);
	coloredShow();
	memcpy(board.shown[0], board.objects, sizeof(board.shown[0]));
	memcpy(board.shown[1], board.objects + 0x4000, sizeof(board.shown[1]));
}

// --- The main processor's bus ---

static void irqSet(void) {
	enum { RESULT_LEVEL = 2 };
	arc68kIrq(&board.cpu, board.blankAsks ? hw.machine->level : board.resultAsks ? RESULT_LEVEL : 0);
}

static void taken(int level) {
	board.blankAsks = level == hw.machine->level ? 0 : board.blankAsks;
	irqSet();
}

static uint16_t dialBits(enum Port n) {
	return (uint16_t) ~(1u << (*hw.port[n] & 15));
}

static uint16_t columnsRead(uint32_t at) {
	bool const pow = hw.machine->kind == POW;
	switch (at) {
	case 0x080000: return pow ? (uint16_t) (portByte(P2) << 8 | portByte(P1)) : portByte(P1) ^ board.inverted;
	case 0x080002: return pow ? 0 : portByte(P2) ^ board.inverted;
	case 0x080004: return pow ? 0 : portByte(SYSTEM) ^ board.inverted;
	case 0x0C0000: return pow ? (uint16_t) *hw.port[SYSTEM] : (uint16_t) (dialBits(EXTRA_1) << 8);
	case 0x0C8000: return pow ? 0 : (uint16_t) (dialBits(EXTRA_2) << 8);
	case 0x0D0000: return pow ? 0 : (uint16_t) ((dialBits(EXTRA_2) << 4 & 0xF000) | (dialBits(EXTRA_1) & 0x0F00));
	case 0x0F0000: return (uint16_t) *hw.port[SWITCHES_1];
	case 0x0F0008: return (uint16_t) *hw.port[SWITCHES_2];
	case 0x0F8000: return pow ? 0 : (uint16_t) (snkSoundAnswer(nowTicks()) << 8);
	default: return 0;
	}
}

static void columnsWrite(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	if (at >= m->at.objects && at < m->at.objects + 0x8000) {
		struct AlphaPicture const picture = columnsPicture();
		alphaPictureWrite(&picture, board.objects, (at - m->at.objects) >> 1, data, mask, (unsigned) (nowTicks() / TICKS_LINE));
	} else if (at >= m->at.hues && at < m->at.hues + 2 * HUES) {
		struct AlphaHues const hues = { board.hues, board.dim, HUES };
		alphaHueWrite(&hues, (at - m->at.hues) >> 1, data, mask);
	} else if (at >= m->at.text && at < m->at.text + 0x2000) {  // (pow's: 8 bits wide)
		uint16_t* const word = &board.text[(at - m->at.text) >> 1 & 0x7FF];
		*word = (uint16_t) ((*word & ~mask) | (data & mask) | 0xFF00);
	} else if (at == 0x080000 && mask & 0xFF00) {
		snkSoundLatch(nowTicks(), (uint8_t) (data >> 8));
	} else if (at == 0x080006 && mask & 0xFF) {
		board.inverted = (data & 0xFF) == 7 ? 0xFF : 0;
	} else if (at == 0x0C0000 && mask & 0xFF) {
		board.flip = data >> 3 & 1, board.axis = data >> 2 & 1, board.bank = data >> 4 & 7;
	}
}

static uint16_t prehisleRead(uint32_t at) {
	switch (at) {
	case 0x0E0010: return (uint16_t) *hw.port[P2];
	case 0x0E0020: return (uint16_t) *hw.port[SYSTEM];
	case 0x0E0040: return portByte(P1) ^ board.inverted;
	case 0x0E0042: return (uint16_t) *hw.port[SWITCHES_1];
	case 0x0E0044: return (uint16_t) ((*hw.port[SWITCHES_2] & ~0x80u) | (nowTicks() < hw.blank ? 0 : 0x80));
	default: return 0;
	}
}

static void wordWrite(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

static void prehisleWrite(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at) {
	case 0x0F0000: wordWrite(&board.scroll[0][1], data, mask); break;
	case 0x0F0010: wordWrite(&board.scroll[0][0], data, mask); break;
	case 0x0F0020: wordWrite(&board.scroll[1][1], data, mask); break;
	case 0x0F0030: wordWrite(&board.scroll[1][0], data, mask); break;
	case 0x0F0046: board.inverted = data ? 0xFF : 0; break;
	case 0x0F0060: board.flip = data & 1; break;
	case 0x0F0070: snkSoundLatch(nowTicks(), (uint8_t) data); break;
	default: break;
	}
}

// bbusters' µPD7004: ten bits of one of eight levels, 101 cycles after it was asked for
static void converterWrite(unsigned at, uint8_t data) {
	enum { CYCLE = BASE / 4000000, CYCLES = 101 };
	if (at) {
		board.divider = data & 3;
	} else {
		board.channel = data & 7;
		board.converted = (int64_t) nowTicks() + (CYCLES * CYCLE << board.divider);
		arc68kStop();
	}
}

static uint16_t gunsRead(uint32_t at) {
	const struct Machine* const m = hw.machine;
	if (m->kind == MECHATT) {
		if (at == 0x0E0000 || at == 0x0E0002) {
			return (uint16_t) *hw.port[at & 2 ? P2 : P1];
		} else if (at == 0x0E0004 || at == 0x0E0006) {
			enum { RIGHT = 0x18, LAST = 0xFF, LOWEST = 0xEF };
			enum Port const first = at & 2 ? EXTRA_3 : EXTRA_1;
			unsigned const x = portByte(first) + RIGHT, y = portByte(first + 1);
			return (uint16_t) ((x > LAST ? LAST : x) | (y > LOWEST ? LOWEST : y) << 8);
		}
		return at == 0x0E8000 ? snkSoundAnswer(nowTicks()) : 0;
	}
	if (at >= 0x0F8000 && at < 0x0F8000 + KEPT_BYTES) {
		return kept[(at - 0x0F8000) >> 1] | 0xFF00;
	}
	switch (at) {
	case 0x0E0000: return (uint16_t) *hw.port[SYSTEM];
	case 0x0E0002: return (uint16_t) *hw.port[P1];
	case 0x0E0004: return (uint16_t) *hw.port[P2];
	case 0x0E0008: return (uint16_t) *hw.port[SWITCHES_1];
	case 0x0E000A: return (uint16_t) *hw.port[SWITCHES_2];
	case 0x0E0018: return snkSoundAnswer(nowTicks());
	case 0x0E8000: case 0x0E8002:
		board.resultAsks = 0;
		irqSet();
		return at & 2 ? board.result >> 2 : (uint16_t) ((board.result & 3) << 6);
	default: return 0;
	}
}

static void gunsWrite(uint32_t at, uint16_t data, uint16_t mask) {
	bool const mechatt = hw.machine->kind == MECHATT;
	uint32_t const second = mechatt ? 0x0C8000 : 0x0B8008;
	if (at == 0x0B8000 || at == 0x0B8002) {
		wordWrite(&board.scroll[0][at >> 1 & 1], data, mask);
	} else if (at == second || at == second + 2) {
		wordWrite(&board.scroll[1][at >> 1 & 1], data, mask);
	} else if (at == (mechatt ? 0x0E8000 : 0x0F0018) && mask & 0xFF) {
		snkSoundLatch(nowTicks(), (uint8_t) data);
	} else if (!mechatt && (at == 0x0E8000 || at == 0x0E8002) && mask & 0xFF) {
		converterWrite(at >> 1 & 1, (uint8_t) data);
	} else if (!mechatt && at >= 0x0F8000 && at < 0x0F8000 + KEPT_BYTES) {
		wordWrite(&kept[(at - 0x0F8000) >> 1], data, mask);
	}
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	enum Kind const kind = hw.machine->kind;
	(void) mask;
	return kind == PREHISLE ? prehisleRead(address & ~1u) : kind == BBUSTERS || kind == MECHATT ? gunsRead(address & ~1u) : columnsRead(address & ~1u);
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	enum Kind const kind = hw.machine->kind;
	(kind == PREHISLE ? prehisleWrite : kind == BBUSTERS || kind == MECHATT ? gunsWrite : columnsWrite)(address & ~1u, data, mask);
}

// --- Loading ---

static bool packedLoad(struct ArcTiles* t, const char* tag, unsigned size) {  // 8 dots a side, or four of these, the first two over each other
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = 4, .step = size * size * 4, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = i % 8 * 4 + i / 8 * 512, l.y[i] = i * 32;
	}
	l.count = from ? (uint32_t) (from->size * 2 / (size * size)) : 0;
	return from && arcTilesLoad(t, from, &l);
}

static bool sizedLoad(struct ArcTiles* t, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 4, 8, 12 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 4 + (i / 4 & 1) * 16 + i / 8 * 256, l.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	l.count = from ? (uint32_t) (from->size / 128) : 0;
	return from && arcTilesLoad(t, from, &l);
}

static bool columnsLoad(void) {
	const struct ArcMemory* const text = arcMemory("tiles");
	struct ArcMemory* const sprites = arcMemory("sprites");
	if (!text || !sprites) {
		return false;
	}
	if (!strcmp(hw.machine->name, "powbl")) {  // it has the bits of two planes side by side
		for (size_t i = 0; i < sprites->size; i++) {
			unsigned const v = sprites->data[i];
			sprites->data[i] = (uint8_t) ((v & 0x81) | (v & 0x08) << 3 | (v & 0x40) >> 1 | (v & 0x04) << 2 | (v & 0x20) >> 2 | (v & 0x02) << 1 | (v & 0x10) >> 3);
		}
	}
	uint32_t const half = (uint32_t) text->size * 4, far = (uint32_t) sprites->size * 4;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { 0, 4, half, half + 4 } };
	struct ArcLayout large = { .width = 16, .height = 16, .planes = 4, .count = far / 512, .step = 512, .plane = { 0, 8, far, far + 8 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i < 8 ? 256 + 7 - i : 15 - i, large.y[i] = i * 16;
		if (i < 8) {
			l.x[i] = i < 4 ? 64 + 3 - i : 7 - i, l.y[i] = i * 8;
		}
	}
	return arcTilesLoad(&hw.text, text, &l) && arcTilesLoad(&hw.sprites[0], sprites, &large);
}

static bool tilesLoad(void) {
	const struct Machine* const m = hw.machine;
	if (m->kind == POW || m->kind == SEARCHAR) {
		return columnsLoad();
	} else if (m->kind == PREHISLE) {
		const struct ArcMemory* const map = arcMemory("bgtilemap");
		hw.landscape = map ? map->data : NULL;
		return map && map->size >= 0x10000 && packedLoad(&hw.text, "chars", 8) && packedLoad(&hw.fields[0], "fgtiles", 16) && packedLoad(&hw.fields[1], "bgtiles", 16)
			&& packedLoad(&hw.sprites[0], "sprites", 16);
	}
	for (unsigned i = 0; i < 2 && m->sprites[i].tag; i++) {
		const struct ArcMemory* const scale = arcMemory(m->sprites[i].scale);
		if (!scale || scale->size < 0x10000 || !sizedLoad(&hw.sprites[i], m->sprites[i].tag)) {
			return false;
		}
		hw.scale[i] = scale->data;
	}
	return packedLoad(&hw.text, "tx_tiles", 8) && packedLoad(&hw.fields[0], "bg1_tiles", 16) && packedLoad(&hw.fields[1], "bg2_tiles", 16);
}

static void pensMake(void) {
	const struct Machine* const m = hw.machine;
	bool const columns = m->kind == POW || m->kind == SEARCHAR;
	unsigned const clear = columns ? 0 : 15;
	for (unsigned i = 0; i < 128 * PENS; i++) {
		unsigned const group = i / PENS, pen = i % PENS, chip = group >> 4;
		objectPens[group][pen] = pen == clear ? ARC_CLEAR : columns ? (uint16_t) i : (uint16_t) (m->objectBase[chip & 1] + (i & 0xFF));
		if (group < PENS) {
			textPens[group][pen] = pen == clear ? ARC_CLEAR : (uint16_t) (i | (columns ? 0 : LETTER)), solidPens[group][pen] = (uint16_t) i;
			fieldPens[0][group][pen] = pen == clear ? ARC_CLEAR : (uint16_t) (m->fieldBase[0] + i) | FRONT;
			fieldPens[1][group][pen] = (uint16_t) (m->fieldBase[1] + i);
		}
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= BASE;
	arc68kLoaded(&board.cpu);
	board.divider &= 3, board.channel &= 7, board.bank &= 7;
	board.flip = board.flip != 0;
}

static void unload(void) {
	arcTilesFree(&hw.text);
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.fields[i]);
		arcTilesFree(&hw.sprites[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void busMake(const struct ArcMemory* program) {
	const struct Machine* const m = hw.machine;
	memset(&bus, 0, sizeof(bus));
	bool const columns = m->kind == POW || m->kind == SEARCHAR, guns = m->kind == BBUSTERS || m->kind == MECHATT;
	const uint16_t* const rom = (const uint16_t*) (const void*) program->data;
	uint32_t const ram = columns ? 0x040000 : m->kind == PREHISLE || m->kind == MECHATT ? 0x070000 : 0x080000, ramSize = guns ? 0x10000 : 0x4000;
	arc68kMap(&bus, 0x000000, guns ? ram - 1 : 0x03FFFF, rom, NULL);
	arc68kMap(&bus, ram, ram + ramSize - 1, board.ram, board.ram);
	if (columns) {
		bool const pow = m->kind == POW;
		for (unsigned i = 0; i < 2; i++) {
			arc68kMap(&bus, m->at.text + i * 0x1000, m->at.text + i * 0x1000 + 0xFFF, board.text, pow ? NULL : board.text);
		}
		arc68kMap(&bus, m->at.objects, m->at.objects + 0x7FFF, board.objects, NULL);
		arc68kMap(&bus, m->at.hues, m->at.hues + 0xFFF, board.hues, NULL);
		if (!pow) {
			arc68kMap(&bus, 0x300000, 0x33FFFF, rom + 0x20000, NULL);
		}
	} else {
		arc68kMap(&bus, m->at.text, m->at.text + 0xFFF, board.text, board.text);
		arc68kMap(&bus, m->at.objects, m->at.objects + (m->kind == BBUSTERS ? 0xFFFF : 0xFFF), board.objects, board.objects);
		arc68kMap(&bus, m->at.hues, m->at.hues + 0xFFF, board.hues, board.hues);
		for (unsigned i = 0; i < FIELDS && m->at.fields[i]; i++) {
			arc68kMap(&bus, m->at.fields[i], m->at.fields[i] + (m->kind == BBUSTERS ? 0x1FFF : 0x3FFF), board.fields[i], board.fields[i]);
		}
		if (m->kind == BBUSTERS) {
			arc68kMap(&bus, 0x0B4000, 0x0B5FFF, board.more, board.more);
		}
	}
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = taken;
	unsigned n = 0;
	const struct ArcWork seen[] = {
		{ (uint8_t*) board.ram, ramSize, ram }, { (uint8_t*) board.text, m->kind == PREHISLE ? 0x800 : 0x1000, m->at.text },
		{ (uint8_t*) board.objects, columns ? 0x8000 : m->kind == PREHISLE ? 0x800 : 0x1000, m->at.objects }, { (uint8_t*) board.hues, 2u * m->hues, m->at.hues },
		{ (uint8_t*) board.fields[0], m->kind == BBUSTERS ? 0x2000 : 0x4000, m->at.fields[0] }, { (uint8_t*) board.fields[1], m->kind == BBUSTERS ? 0x2000 : 0x4000, m->at.fields[1] },
		{ (uint8_t*) (board.objects + 0x4000), m->kind == BBUSTERS ? 0x1000 : 0, 0x0A8000 },
	};
	for (unsigned i = 0; i < sizeof(seen) / sizeof(seen[0]); i++) {
		if (seen[i].address && seen[i].size) {
			arcWatched[n++] = seen[i];
		}
	}
	arcWork = arcWatched[0];
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(machines[i].name, arcGame.set->machine) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const player = m && (m->kind == POW || m->kind == SEARCHAR) ? arcMemory("soundcpu") : arcMemory("audiocpu");
	if (!m || !program || program->size < (m->kind == POW || m->kind == PREHISLE ? 0x40000u : 0x80000u) || !player || player->size < 0x10000 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	bool const guns = m->kind == BBUSTERS || m->kind == MECHATT;
	arcWordsToHost(program->data, program->size);
	hw.ticks = guns && arcMameLike ? MAME_TICKS : TICKS, hw.blank = guns && arcMameLike ? MAME_BLANK : BLANK_LINES * TICKS_LINE;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i] ? m->ports[i] : "");
	}
	pensMake();
	busMake(program);
	arcOutput.width = SIDE, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) BASE / hw.ticks;
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct SnkSound sound = { .program = player->data, .chip = m->kind == BBUSTERS ? SNK_YM2610 : m->kind == MECHATT ? SNK_YM2608 : SNK_YM3812, .fm = 1, .psg = 1,
		.speech = guns || !strcmp(m->name, "powbl") ? NULL : arcMemory("upd"), .spoken = m->kind == PREHISLE ? 0.9 : 0.5 };
	if (m->kind == BBUSTERS) {
		const struct ArcMemory *const a = arcMemory("ymsnd:adpcma"), *const b = arcMemory("ymsnd:adpcmb");
		sound.samples = (struct Ym2610Rom) { a ? a->data : NULL, b ? b->data : NULL, a ? (uint32_t) a->size : 0, b ? (uint32_t) b->size : 0 };
	} else if (m->kind == MECHATT) {
		enum { DRUMS = 0x2000 };
		static uint8_t* drums;
		const struct ArcMemory* const b = arcMemory("ymsnd");
		drums = drums ? drums : arcChipFile("ym2608", 0x23C9E0D8, DRUMS);  // (without it, it plays no drums)
		sound.samples = (struct Ym2610Rom) { drums, b ? b->data : NULL, drums ? DRUMS : 0, b ? (uint32_t) b->size : 0 };
		sound.fm = 0.8, sound.psg = 0.45;
	}
	snkSoundLoad(&sound, BASE);
	if (m->kind == BBUSTERS) {
		memset(kept, 0xFF, sizeof(kept));
		arcKept = (struct ArcKept) { (uint8_t*) kept, sizeof(kept) };
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.converted = INT64_MAX;
	alphaPictureStart();
	for (unsigned i = 0; i < 0x4000 && hw.machine->kind <= SEARCHAR; i += 2) {  // the bytes that aren't there
		board.objects[i] = 0xFF00;
	}
	for (unsigned i = 0; i < 0x800 && hw.machine->kind == POW; i++) {
		board.text[i] = 0xFF00;
	}
	arc68kPower(&board.cpu, &bus);
	snkSoundPower();
	board.late = arcMameLike;  // (MAME's first blank asks for nothing)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	enum Kind const kind = hw.machine->kind;
	clocksSet();
	board.blankAsks |= !board.late;
	board.late = 0;
	irqSet();
	int64_t const end = arcCycles(&board.clock, hw.ticks);
	while (board.cpu.clock < end) {
		int64_t const due = board.converted == INT64_MAX ? INT64_MAX : arcCycles(&board.clock, (uint64_t) board.converted) + 1;
		arc68kRun(&board.cpu, &bus, due < end ? due : end);
		if (board.converted != INT64_MAX && board.cpu.clock >= arcCycles(&board.clock, (uint64_t) board.converted) + 1) {
			board.converted = INT64_MAX, board.resultAsks = 1;
			board.result = board.channel < 6 ? *hw.port[EXTRA_1 + board.channel] & 0x3FF : 0x3FF;
			irqSet();
		}
	}
	if (kind == PREHISLE) {
		prehisleShow();
	} else if (kind == BBUSTERS || kind == MECHATT) {
		sizedShow();
	} else {
		struct AlphaPicture const picture = columnsPicture();
		alphaPictureShow(&picture);
	}
	arcSoundFinish(sums, snkSoundFrame(hw.ticks, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	board.converted -= board.converted == INT64_MAX ? 0 : hw.ticks;
}

static void mode(void) {
}

const struct ArcBoard snk68kBoard = { "SNK's 68000 boards of 1988 and 1989", load, unload, power, frame, mode };
