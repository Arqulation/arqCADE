/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tch/kickgoal.cpp and tch/topdrive.cpp (BSD-3-Clause). */

// TCH's and Proyesel's boards of 1995: a 68000, three maps and objects out of one set of ROMs, a save chip, and an MSM6295, which two of them have
// behind a PIC. That one's program is only known of one of the two. The other's part is played here by what is known of it from MAME.

#include "kickgoal.h"
#include "../eeprom.h"
#include "../oki6295.h"
#include "../pic16c5x.h"
#include "../tiles.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	CPU_HERTZ = 12000000, PIC_HERTZ = 4000000, OKI_HERTZ = 1000000, RAM = 0x10000, MORE = 0x30000, MAPS = 0x10000, MAP = 0x4000, OBJECTS = 0x800, COLORS = 0x400,
	PIC_WORDS = 0x800, MOST_WIDTH = 384, MOST_HEIGHT = 240, OKI_BANK = 0x20000,
};
enum Sound { DIRECT, WITH_PIC, WITH_ITS_PART };
enum Port { PLAYERS, SYSTEM, PORTS };
enum Shape { SMALL, LARGE, HUGE, SHAPES };             // 8, 16 or 32 dots
enum Layer { FRONT, MIDDLE, BACK, LAYERS };
struct Plane {
	enum Shape shape;
	uint16_t base, mask;                           // which tiles it has
};
static struct Machine {
	const char* name;
	uint32_t base, ticks;                          // ticks a second, and in a frame
	uint16_t width, height, left, top;
	uint8_t irq;
	bool one;                                      // a word for each of the maps' tiles, not two
	bool fifteen;                                  // bits of color, not twelve
	bool okiLow;                                   // pin 7 of the MSM6295
	enum Sound sound;
	double gain;
	int16_t mapRight, right, down;                 // where the maps and the objects are
	uint16_t objects;                              // the first of their tiles
	struct Plane plane[LAYERS];
} const machines[] = {
	{ "kickgoal", 48000000, 800000, 368, 224, 72, 16, 6, false, false, true, WITH_PIC, 0.80, 0, -12, -32, 0,
		{ { SMALL, 0x7000, 0xFFF }, { LARGE, 0x1000, 0xFFF }, { HUGE, 0x800, 0x7FF } } },
	{ "actionhw", 48000000, 800000, 352, 240, 82, 0, 6, false, false, false, WITH_ITS_PART, 0.80, 0, -12, -32, 0x4000,
		{ { SMALL, 0xE000, 0xFFF }, { LARGE, 0, 0x1FFF }, { LARGE, 0x2000, 0x1FFF } } },
	{ "topdrive", 47000000, 800000, 384, 240, 0, 0, 2, true, true, false, DIRECT, 1.00, 50, -62, -31, 0,
		{ { LARGE, 0x4000, 0x1FFF }, { LARGE, 0x6000, 0x1FFF }, { LARGE, 0x3000, 0x1FFF } } },
};

static struct {
	struct Arc68k cpu;
	struct Pic16c5x pic;
	struct ArcClock clock, picClock, okiClock;
	struct Oki6295 oki;
	uint16_t ram[RAM / 2], more[MORE / 2], maps[MAPS / 2], objects[OBJECTS / 2], shades[COLORS];
	uint16_t scroll[8];
	uint8_t in;                                    // the save chip's data line
	uint8_t latch, sent;                           // a byte for the PIC, and whether it has yet to take it
	uint8_t data, control;                         // the PIC's ports B and C
	uint8_t next;                                  // the voice that the part of the other's PIC has to start
	uint8_t late;
	uint8_t spare;
} board;
static struct {
	const struct Machine* is;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[SHAPES];
	struct Oki6295Rom voices;
	struct Pic16c5xBus pic;
	uint16_t program[PIC_WORDS];                   // the PIC's
	double rate;                                   // samples a second
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus;
static struct ArcStream said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() * 1000000 / hw.is->base);
}

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voices, arcCycles(&board.okiClock, ticks), &said);
}

// The MSM6295 always has the first 128 KB of the voices, and after them any quarter of the whole.
static void voiceBank(unsigned n) {
	board.oki.bank = (n * OKI_BANK - OKI_BANK) & 0x7FFFF;
}

// --- The PIC ---

static uint64_t picNow(void) {
	return arcTicks(&board.picClock, board.pic.clock);
}

static uint8_t picIn(unsigned port) {
	return port == 1 ? board.data : port == 2 ? (uint8_t) ((board.control & ~0x20) | (board.sent ? 0x20 : 0)) : 0xFF;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		saidTo(picNow());
		voiceBank(data == 2 ? 1 : data == 1 ? 3 : 2);
	} else if (port == 1) {
		board.data = data;
	} else {
		unsigned const falls = board.control & ~(unsigned) data;
		if (falls & 0x10) {
			board.data = board.latch, board.sent = 0;
		}
		if (falls & 3) {
			saidTo(picNow());
		}
		if (falls & 1) {
			board.data = oki6295Read(&board.oki);
		}
		if (falls & 2) {
			oki6295Write(&board.oki, &hw.voices, board.data);
		}
		board.control = data;
	}
}

static void picTo(uint64_t ticks) {
	if (hw.is->sound == WITH_PIC) {
		pic16c5xRun(&board.pic, &hw.pic, arcCycles(&board.picClock, ticks));
	}
}

// What MAME has worked out of the other one's: FC to FF are banks, other numbers above 80 a voice, which the next byte starts where it says,
// and any less stops some.
static void itsPart(uint8_t data) {
	static uint8_t const banks[4] = { 0, 2, 1, 3 };
	saidTo(now());
	if (data >= 0xFC) {
		voiceBank(banks[data & 3]);
	} else if (data == 0x78) {
		oki6295Write(&board.oki, &hw.voices, data);
	} else if (board.next) {
		for (int i = 3; i >= 0; i--) {
			if (data >> (4 + i) & 1) {
				if (!(oki6295Read(&board.oki) >> i & 1)) {
					oki6295Write(&board.oki, &hw.voices, board.next);
					oki6295Write(&board.oki, &hw.voices, data);
				}
				board.next = 0;
				break;
			}
		}
	} else if (data > 0x80) {
		board.next = data;
	} else {
		oki6295Write(&board.oki, &hw.voices, data);
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	switch (at) {
	case 0x800000: return (uint16_t) *hw.port[PLAYERS];
	case 0x800002: return (uint16_t) *hw.port[SYSTEM];
	case 0x900006: return eepromOut(&eeprom, microseconds());
	case 0xE00002:
		if (hw.is->sound == DIRECT) {
			saidTo(now());
			return oki6295Read(&board.oki);
		}
		return 0;
	default:
		return at >= 0xC00000 && at < 0xC00800 ? board.shades[(at & 0x7FE) / 2] : hw.is->one && at >= 0xA10000 && at < 0xA10010 ? board.scroll[(at & 14) / 2]
			: hw.is->one && at >= 0xB00000 && at < 0xB00800 ? board.objects[(at & 0x7FE) / 2] : 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | data);
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (at == 0x800004 && hw.is->sound != DIRECT) {
		uint8_t const byte = (uint8_t) (mask & 0xFF ? data : data >> 8);
		if (hw.is->sound == WITH_PIC) {
			picTo(now());
			board.latch = byte, board.sent = 1;
		} else {
			itsPart(byte);
		}
	} else if (at >= 0x900000 && at < 0x900006 && mask & 0xFF) {
		bool const line = data & 1;
		board.in = at == 0x900004 ? line : board.in;
		eepromSet(&eeprom, at == 0x900000 ? line : eeprom.selected, at == 0x900002 ? line : eeprom.clock, board.in, microseconds());
	} else if (at >= 0xA10000 && at < 0xA10010) {
		put(&board.scroll[(at & 14) / 2], data, mask);
	} else if (at >= 0xB00000 && at < 0xB00800) {
		put(&board.objects[(at & 0x7FE) / 2], data, mask);
	} else if (at >= 0xC00000 && at < 0xC00800) {
		put(&board.shades[(at & 0x7FE) / 2], data, mask);
	} else if (at == 0xE00002 && mask & 0xFF && hw.is->sound == DIRECT) {
		saidTo(now());
		oki6295Write(&board.oki, &hw.voices, (uint8_t) data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// As on the CPS1: the maps are in strips 256 dots high, column by column, and a small tile is the left or the right half of one twice as wide.
static struct ArcCell cell(enum Layer layer, unsigned column, unsigned row) {
	static uint16_t pens[16];
	const struct Plane* const plane = &hw.is->plane[layer];
	const uint16_t* const map = board.maps + layer * (MAP / 2);
	unsigned const high = 5u - plane->shape;       // in bits, the tiles in a column of a strip
	unsigned const at = (row & ((1u << high) - 1)) | (column & 63) << high | (row >> high) << (high + 6);
	unsigned const code = map[hw.is->one ? at & (MAP / 2 - 1) : (at * 2) & (MAP / 2 - 1)], look = hw.is->one ? code >> 13 : map[(at * 2 + 1) & (MAP / 2 - 1)];
	unsigned const color = layer * 0x100u + (look & 15) * 16;
	bool const turns = !hw.is->one && layer != FRONT;
	uint32_t tile = (code & plane->mask) + (uint32_t) plane->base;
	tile = plane->shape == SMALL && hw.is->sound == WITH_PIC ? tile * 2 + (column & 1) : tile;
	for (unsigned i = 0; i < 15; i++) {
		pens[i] = (uint16_t) (color + i);
	}
	pens[15] = layer == BACK ? (uint16_t) (color + 15) : ARC_CLEAR;
	return (struct ArcCell) { tile, pens, turns && look & 0x20, turns && look & 0x40 };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(FRONT, column, row);
}

static struct ArcCell middleCell(unsigned column, unsigned row) {
	return cell(MIDDLE, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(BACK, column, row);
}

static void map(struct ArcCanvas* c, enum Layer layer) {
	const struct Plane* const plane = &hw.is->plane[layer];
	unsigned const columns = hw.is->one ? 32 : 64, rows = hw.is->one ? 16 : 64;
	arcMap(c, &hw.tiles[plane->shape], columns, rows, board.scroll[2 * layer] + (unsigned) hw.is->mapRight + hw.is->left, board.scroll[2 * layer + 1] + (unsigned) hw.is->top,
		false, false, layer == FRONT ? frontCell : layer == MIDDLE ? middleCell : backCell);
}

static void objects(struct ArcCanvas* c, int which) {  // on the board of one word: those before (1) or behind (0) the front map; -1: all
	for (const uint16_t* o = board.objects; o < board.objects + OBJECTS / 2 && !(o[0] & 0x100); o += 4) {
		if (which >= 0 && (o[1] >> 4 & 1) != which) {
			continue;
		}
		uint16_t pens[16];
		for (unsigned i = 0; i < 16; i++) {
			pens[i] = i < 15 ? (uint16_t) (0x300 + (o[1] & 15) * 16 + i) : ARC_CLEAR;
		}
		arcDraw(c, &hw.tiles[LARGE], (o[2] & 0x3FFFu) + hw.is->objects, pens, which < 0 && o[1] & 0x20, false,
			o[3] + hw.is->right - hw.is->left, 0x110 - (o[0] & 0xFF) + hw.is->down - hw.is->top);
	}
}

static void show(void) {
	static uint16_t dots[MOST_WIDTH * MOST_HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = hw.is->width, .height = hw.is->height };
	arcCanvasStart(&canvas, 0);
	map(&canvas, BACK);
	map(&canvas, MIDDLE);
	objects(&canvas, hw.is->one ? 0 : -1);
	map(&canvas, FRONT);
	if (hw.is->one) {
		objects(&canvas, 1);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw & 31, g = raw >> 5 & 31, b = raw >> 10 & 31;
		colors[i] = hw.is->fifteen ? (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) : ((raw & 15) << 16 | (raw & 0xF0) << 4 | (raw >> 8 & 15)) * 0x11;
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.picClock.rest, board.okiClock.rest }, base = hw.is->base;
	arcClockSet(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, base);
	arcClockSet(&board.picClock, PIC_HERTZ / PIC16C5X_CLOCKS, base);
	arcClockSet(&board.okiClock, OKI_HERTZ, base * oki6295Clocks(!hw.is->okiLow));
	board.clock.rest = rests[0] % board.clock.base, board.picClock.rest = rests[1] % board.picClock.base, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	if (hw.is->sound == WITH_PIC) {
		pic16c5xLoaded(&board.pic);
	}
	oki6295Loaded(&board.oki);
	board.oki.bank &= 0x60000;
	eepromLoaded(&eeprom);
	arcStreamLoaded(&said);
	board.in &= 1, board.sent &= 1, board.late &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < SHAPES; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

// A tile of 16 by 8 dots becomes two of 8 by 8.
static void halve(struct ArcTiles* t) {
	for (uint32_t n = 0; n < t->count; n++) {
		uint8_t whole[128], *const to = t->dots + (size_t) n * sizeof(whole);
		memcpy(whole, to, sizeof(whole));
		for (unsigned i = 0; i < sizeof(whole); i++) {
			to[(i & 8) * 8 | (i >> 4) * 8 | (i & 7)] = whole[i];
		}
	}
	t->count *= 2, t->width = 8;
}

static bool tilesLoad(void) {
	const struct ArcMemory* const m = arcMemory("gfx1");
	if (!m || m->size < 0x200000) {
		return false;
	}
	uint32_t const quarter = (uint32_t) (m->size / 4) * 8;
	for (unsigned shape = 0; shape < SHAPES; shape++) {
		unsigned const high = 8u << shape, wide = shape == SMALL && hw.is->sound == WITH_PIC ? 16 : high;
		struct ArcLayout l = { (uint8_t) wide, (uint8_t) high, 4, quarter / (wide * high), wide * high, { 3 * quarter, 2 * quarter, quarter, 0 }, { 0 }, { 0 } };
		for (unsigned i = 0; i < wide; i++) {
			l.x[i] = i;
		}
		for (unsigned i = 0; i < high; i++) {
			l.y[i] = i * wide;
		}
		if (!arcTilesLoad(&hw.tiles[shape], m, &l)) {
			return false;
		}
		if (wide != high) {
			halve(&hw.tiles[shape]);
		}
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const voices = arcMemory("oki"), *const pic = arcMemory("audiocpu"), *const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = strcmp(machines[i].name, arcGame.set->machine) ? hw.is : &machines[i];
	}
	if (!hw.is || !program || program->size < 0x100000 || !voices || voices->size < 0x80000 || (hw.is->sound == WITH_PIC && (!pic || pic->size < 2 * PIC_WORDS)) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[PLAYERS] = arcPort("P1_P2"), hw.port[SYSTEM] = arcPort("SYSTEM");
	hw.voices = (struct Oki6295Rom) { voices->data, 0x80000, hw.is->sound == DIRECT ? 0x40000 : OKI_BANK };
	if (hw.is->sound == WITH_PIC) {
		for (unsigned i = 0; i < PIC_WORDS; i++) {
			hw.program[i] = (uint16_t) (pic->data[2 * i] | pic->data[2 * i + 1] << 8);
		}
		hw.pic = (struct Pic16c5xBus) { .program = hw.program, .mask = PIC_WORDS - 1, .banked = true, .three = true, .in = picIn, .out = picOut };
	}
	memset(eeprom.data, hw.is->sound == DIRECT ? 0xFF : 0, sizeof(eeprom.data));
	if (first && first->size >= sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0xA00000, 0xA0FFFF, board.maps, board.maps);
	arc68kMap(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	if (hw.is->one) {
		arc68kMap(&bus, 0xF00000, 0xF2FFFF, board.more, board.more);
	}

	double const frames = (double) hw.is->base / hw.is->ticks;
	hw.rate = 800 * frames;
	arcOutput.width = hw.is->width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = frames;
	arcOutput.soundRate = hw.rate;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, MAPS, 0xA00000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0xB00000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0xC00000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.more, MORE, 0xF00000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	eepromPower(&eeprom, true);
	oki6295Power(&board.oki, !hw.is->okiLow);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(!hw.is->okiLow), hw.rate, hw.is->gain * 16);
	if (hw.is->sound == WITH_PIC) {
		pic16c5xPower(&board.pic, &hw.pic);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	enum { SAMPLES = 800 };
	static int32_t sums[2 * SAMPLES];
	uint64_t const ticks = hw.is->ticks;
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, hw.is->irq);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	picTo(ticks);
	show();
	saidTo(ticks);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&said, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, ticks));
	int64_t const cycles = arcClockFrame(&board.picClock, ticks);
	board.pic.clock -= hw.is->sound == WITH_PIC ? cycles : 0;
	board.picClock.rest = hw.is->sound == WITH_PIC ? board.picClock.rest : 0;
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, ticks));
	eepromFrame(&eeprom, (int32_t) (ticks * 1000000 / hw.is->base));
}

static void mode(void) {
}

const struct ArcBoard kickgoalBoard = { "TCH's and Proyesel's boards of 1995", load, unload, power, frame, mode };
