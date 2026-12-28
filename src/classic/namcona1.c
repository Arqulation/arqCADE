/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcona1.cpp and namcona1_v.cpp (BSD-3-Clause). */

// Namco's NA-1 and NA-2: a 68000 whose tiles, their outlines and all colors are in RAM, where a block copier brings them, and a C69 or C70 (an M37702)
// for the switches and the C219, which starts the 68000 and plays out of the same 512 KiB in which that one works. There are four maps with a scroll
// value for each line, a fifth that can be turned, and 256 sprites of up to 4 by 8 tiles. A chip of its own tells each game a number that only it knows.

#include "namcona1.h"
#include "turns.h"
#include "../c140.h"
#include "../cpu37702.h"
#include "../msm6242.h"
#include "../sets.h"
#include "../tiles.h"
#include "../simd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAIN, CHIP, CPUS };
enum {
	SECOND = 50113000, THIRDS = SECOND / 20, LINES = 256, MAIN_CYCLE = 4, CHIP_CYCLE = 8,   // THIRDS: a frame, a 60th of a second, in thirds of a unit
	LONGEST = SECOND / 60 / LINES + 1, WIDTH = 304, HEIGHT = 224, SEEN = 32, BLANK_LINE = 224,
	SAMPLE_RATE = 44100, SAMPLES = SAMPLE_RATE / 60,
	RAM = 0x80000, VIDEO = 0x10000, DOTS = 0x40000, OUTLINES = 0x8000, COLORS = 0x1000, KEPT = 0x800, KEPT_MOST = 0x2000, CHIP_ROM = 0x4000, CHIP_RAM = 0x8000,
	PROGRAM_AT = 0xC00000, PROGRAM = 0x200000, DATA_AT = 0x400000, DATA = 0x800000, KEPT_AT = 0xE00000, KEY_AT = 0xE40000, REGISTERS_AT = 0xEFFF00,
	COLORS_AT = 0xF00000, DOTS_AT = 0xF40000, VIDEO_AT = 0xFF0000, SPRITES_AT = 0xFFF000, MAILBOX_AT = 0x3F8000,
	SCROLLS = 0xE000 / 2, SPRITES = 0xF000 / 2, TURNED = 0x8000 / 2,      // in the video RAM, in words
	OTHER_COLORS = 0x1000, DARK = 0x2000, PENS = 0x4000,
};
enum Register {                              // in words
	COPY_TO_FORMAT = 4, COPY_FROM_FORMAT = 1, COPY_BANK = 6, COPY_FROM = 7, COPY_TO = 9, COPY_BYTES = 11, COPIES = 12, UNASKED = 13, SPRITE_BANK = 17,
	WINDOW = 0x80 / 2, PLACE = 0x8A / 2, SHOWS = 0x8E / 2, PRIORITIES = 0xA0 / 2, MAP_COLORS = 0xB0 / 2, SIXTEENS = 0xBC / 2, TURN = 0xC0 / 2,
};
enum { MAPS = 5, TURNED_MAP = 4 };           // the last of them can be turned

// --- The boards ---

enum { NONE = 8, TINKLES = 9 };
static const struct Key {                    // two of the chip's eight words answer: one with the number, one with whatever comes. The rest is noise
	char init[12];
	uint8_t which, random;
	uint16_t answer;
} keys[] = {
	{ "bkrtmaq", 2, NONE, 0x15C }, { "fa", 2, 4, 0x15D }, { "exvania", 2, NONE, 0x15E }, { "cgangpzl", 1, 2, 0x164 }, { "swcourt", 1, 2, 0x165 },
	{ "emeralda", 1, 2, 0x166 }, { "emeraldj", 1, 2, 0x166 }, { "numanath", 1, 2, 0x167 }, { "knckhead", 1, 2, 0x168 }, { "quiztou", 2, NONE, 0x16D },
	{ "tinklpit", 7, TINKLES, 0x16F }, { "xday2", 2, 3, 0x18A }, { "swcourtb", 1, 2, 0x8061 },
};

enum Event { MAIN_RUNS, CHIP_CALLED };

static struct {
	struct Arc68k cpu;
	struct M37702 chip;
	int64_t at;                              // the 68000's clock, as if it ran at its own pace
	struct Later later;
	struct C140 voices;
	struct Msm6242 calendar;
	uint32_t random, key;                    // MAME's own number, and what a chip of its own kind goes on with
	uint32_t rest;                           // how much later the frame began than we count from, in thirds of a unit
	uint16_t count;                          // the last number that came
	uint8_t asks, allows;                    // a bit for each level that is asked for; and whether the program has said which it wants
	uint8_t port[4], stale;                  // the chip's ports 4, 5, 6 and 8; stale: the colors changed with the picture off
	uint8_t spare[7];
	uint16_t mail[8], registers[0x80];
	uint16_t ram[RAM / 2], video[VIDEO / 2], colors[COLORS], shown[COLORS];
	uint8_t dots[DOTS], outlines[OUTLINES], chipRam[CHIP_RAM], kept[KEPT_MOST];
} board;

static struct {
	const struct Key* key;
	bool knowsVersion, hasCalendar;
	const uint16_t *program, *data;
	uint8_t* chip;
	uint32_t kept;
	const uint32_t *switches[4], *third;     // as port 6 chooses among them
	struct Turns turns;
} hw;
static struct Arc68kBus bus;
static struct M37702Bus chipBus;
static struct ArcStream voices;
static int running = -1;                     // which processor
static int64_t eventAt;                      // or the time of what happens
static int line, drawn;                      // the frame's next line to begin, and how much of the picture is done

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t units(void) {
	return running == MAIN ? paced(arc68kNow()) * MAIN_CYCLE : running == CHIP ? board.chip.clock * CHIP_CYCLE : eventAt;
}
static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The colors, tiles and outlines, and what copies them ---

static void colorWrite(unsigned which, uint16_t data, uint16_t mask) {
	put(&board.colors[which], data, mask);
	if (board.registers[SHOWS]) {
		board.shown[which] = board.colors[which];
	} else {
		board.stale = 1;
	}
}

enum { BANK_DOTS = 2, BANK_OUTLINES = 3 };
static uint8_t* dotsAt(unsigned word) {      // two bytes, or NULL
	unsigned const bank = board.registers[COPY_BANK];
	return bank == BANK_DOTS ? &board.dots[word * 2] : bank == BANK_OUTLINES && word < OUTLINES / 2 ? &board.outlines[word * 2] : NULL;
}
static void dotsWrite(unsigned word, uint16_t data, uint16_t mask) {
	uint8_t* const to = dotsAt(word);
	if (to) {
		to[0] = mask & 0xFF00 ? (uint8_t) (data >> 8) : to[0], to[1] = mask & 0xFF ? (uint8_t) data : to[1];
	}
}

struct Rows {                                // of what is copied
	uint32_t bytes, pitch;
};
static struct Rows rowsOf(unsigned format) {
	if (board.registers[COPY_BANK] == BANK_OUTLINES) {
		return format == 1 ? (struct Rows) { 0x1000, 0x1000 } : format == 0x81 ? (struct Rows) { 4 << 3, 36 << 3 }
			: (struct Rows) { (64u - (format >> 2)) << 3, 0x200 };
	}
	switch (format) {
	case 0x0000: return (struct Rows) { 0x10, 0 };
	case 0x0001: return (struct Rows) { 0x1000, 0x1000 };
	case 0x008D: return (struct Rows) { 8, 0x120 };
	case 0x00BD: return (struct Rows) { 4, 0x120 };
	case 0x0401: return (struct Rows) { 4 << 6, 36 << 6 };
	default: return (struct Rows) { (64u - (format >> 5)) << 6, 0x1000 };
	}
}
static bool copyWord(uint32_t to, uint32_t from) {
	uint16_t data;
	if (from >= DATA_AT && from < DATA_AT + DATA) {
		data = hw.data[(from - DATA_AT) / 2];
	} else if (from >= PROGRAM_AT && from < PROGRAM_AT + PROGRAM) {
		data = hw.program[(from - PROGRAM_AT) / 2];
	} else if (from >= 0x1000 && from < RAM) {
		data = board.ram[from / 2];
	} else {
		return false;
	}
	if (to >= COLORS_AT && to < COLORS_AT + COLORS * 2) {
		colorWrite((to - COLORS_AT) / 2, data, 0xFFFF);
	} else if (to >= DOTS_AT && to < DOTS_AT + DOTS) {
		dotsWrite((to - DOTS_AT) / 2, data, 0xFFFF);
	} else if ((to >= VIDEO_AT && to < VIDEO_AT + 0xC000) || (to >= SPRITES_AT && to < SPRITES_AT + 0x1000)) {
		board.video[(to - VIDEO_AT) / 2] = data;
	} else if (to >= 2 * COLORS_AT && to < 2 * (COLORS_AT + COLORS * 2)) {
		colorWrite((to / 2 - COLORS_AT) & (COLORS - 1), data, 0xFFFF);
	} else {
		return false;
	}
	return true;
}
static uint32_t copyPlace(unsigned which) {
	return ((uint32_t) (board.registers[which] & 0xFF) << 16 | board.registers[which + 1]) * 2;
}
static void copy(void) {
	uint32_t from = copyPlace(COPY_FROM), to = copyPlace(COPY_TO), fromAt = 0, toAt = 0;
	struct Rows const read = rowsOf(board.registers[COPY_FROM_FORMAT]), written = rowsOf(board.registers[COPY_TO_FORMAT]);
	to += to < COLORS_AT ? DOTS_AT : 0;
	for (int words = (board.registers[COPY_BYTES] + 1) / 2; words && copyWord(to + toAt, from + fromAt); words--) {
		toAt += 2, fromAt += 2;
		if ((int32_t) toAt >= (int32_t) written.bytes) {
			to += written.pitch, toAt = 0;
		}
		if ((int32_t) fromAt >= (int32_t) read.bytes) {
			from += read.pitch, fromAt = 0;
		}
	}
}

// --- The 68000's bus ---

static void asksSet(void) {
	arc68kIrq(&board.cpu, board.asks ? 31 - __builtin_clz(board.asks) : 0);
}
static void ask(unsigned level) {
	board.asks |= (uint8_t) (1u << level);
	asksSet();
}
static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(1u << level);
	asksSet();
}

static uint16_t randomNext(void) {
	board.random = 1664525 * board.random + 1013904223;
	return (uint16_t) (board.random >> 16);
}
static uint16_t tinkle(void) {               // a shift register of 32 bits, 16 of them in another order
	static const uint8_t bits[16] = { 22, 26, 31, 23, 18, 20, 16, 30, 24, 21, 25, 19, 17, 29, 28, 27 };
	uint16_t data = 0;
	for (unsigned i = 0; i < 16; i++) {
		data = (uint16_t) (data << 1 | (board.key >> bits[i] & 1));
	}
	board.key >>= 1;
	board.key ^= !board.key || __builtin_parity(board.key & 0x58000C00) ? 0x80000000 : 0;
	return data;
}
static uint16_t keyRead(unsigned which) {
	uint16_t const before = board.count;
	do {
		board.count = randomNext();
	} while (board.count == before);
	if (!hw.key) {
		return 0;
	} else if (which == hw.key->which) {
		return hw.key->answer;
	} else if (which == hw.key->random) {
		return board.count;
	} else if (hw.key->random == TINKLES && which == 3) {
		return tinkle();
	} else if (hw.key->random == TINKLES && which == 4) {
		board.key = 0;
	}
	return randomNext();
}

enum { PRINTER_AT = 0xD80000, CALENDAR_AT = 0xDC0000 };
static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= MAILBOX_AT && at < DATA_AT) {
		return board.mail[at >> 1 & 7];
	} else if (at >> 12 == PRINTER_AT >> 12 || at >> 12 == CALENDAR_AT >> 12) {
		uint16_t const rom = hw.program[(at - PROGRAM_AT) / 2];
		return at == PRINTER_AT ? (uint16_t) ((rom & 0xFF00) | 3) : at >> 5 == CALENDAR_AT >> 5
			? (uint16_t) ((rom & 0xFF00) | msm6242Read(&board.calendar, at >> 1 & 15)) : rom;
	} else if (at >= KEPT_AT && at < KEPT_AT + 2 * hw.kept) {
		return board.kept[(at - KEPT_AT) >> 1];
	} else if (at >> 4 == KEY_AT >> 4) {
		return keyRead(at >> 1 & 7);
	} else if (at >> 8 == REGISTERS_AT >> 8) {
		return board.registers[at >> 1 & 0x7F];
	} else if (at >> 13 == COLORS_AT >> 13) {
		return board.colors[at >> 1 & (COLORS - 1)];
	} else if (at >= DOTS_AT && at < DOTS_AT + DOTS) {
		const uint8_t* const from = dotsAt((at - DOTS_AT) / 2);
		return from ? (uint16_t) (from[0] << 8 | from[1]) : 0;
	}
	return 0;
}

static void versionSay(void) {               // the chip's program doesn't answer this command here: "NSA-BIOS ver1.31"
	static const uint16_t words[8] = { 0x534E, 0x2D41, 0x4942, 0x534F, 0x7620, 0x7265, 0x2E31, 0x3133 };
	memcpy(&board.ram[0x1000 / 2], words, sizeof(words));
}
static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= MAILBOX_AT && at < DATA_AT) {
		if (at == MAILBOX_AT + 8) {
			laterAdd(&board.later, units(), CHIP_CALLED, 0);
			arc68kStop();
		}
		put(&board.mail[at >> 1 & 7], data, mask);
		if (hw.knowsVersion && board.ram[0xF72 / 2] >> 8 == 7) {
			versionSay();
		}
	} else if (hw.hasCalendar && at >> 5 == CALENDAR_AT >> 5) {
		if (mask & 0xFF) {
			msm6242Write(&board.calendar, at >> 1 & 15, (uint8_t) data);
		}
	} else if (at >= KEPT_AT && at < KEPT_AT + 2 * hw.kept) {
		if (mask & 0xFF) {
			board.kept[(at - KEPT_AT) >> 1] = (uint8_t) data;
		}
	} else if (at >> 8 == REGISTERS_AT >> 8) {
		unsigned const which = at >> 1 & 0x7F;
		put(&board.registers[which], data, mask);
		if (which == COPIES) {
			copy();
		} else if (which == UNASKED) {
			board.allows = 1;
		}
	} else if (at >> 13 == COLORS_AT >> 13) {
		colorWrite(at >> 1 & (COLORS - 1), data, mask);
	} else if (at >= DOTS_AT && at < DOTS_AT + DOTS) {
		dotsWrite((at - DOTS_AT) / 2, data, mask);
	}
}

// --- The C69 or C70 ---

static uint16_t saidRead(uint32_t at) {      // a byte of what the C219 sees
	return at < RAM ? board.ram[at / 2] >> (at & 1 ? 0 : 8) & 0xFF : 0;
}
static const struct C140Wiring wiring = { true, saidRead, SECOND, SAMPLE_RATE, true };
static void voicesTo(int64_t at) {
	int64_t const sample = (at * 3 - board.rest) * SAMPLES / THIRDS;
	c140To(&board.voices, &wiring, sample < SAMPLES ? sample : SAMPLES, &voices);
}

static uint16_t* sharedAt(uint32_t at) {     // what both processors see, in the 68000's order
	return at >> 12 == 2 ? &board.ram[(at & 0xFFF) / 2] : at >= 0x200000 && at < 0x200000 + RAM ? &board.ram[(at - 0x200000) / 2] : NULL;
}
static uint16_t chipRead(uint32_t at, uint16_t mask) {
	(void) mask;
	const uint16_t* const shared = sharedAt(at);
	if (shared) {
		return __builtin_bswap16(*shared);
	} else if (at >> 12 == 1) {
		voicesTo(units());
		return (uint16_t) (c140Read(&board.voices, &wiring, at & 0x1FE) << 8 | c140Read(&board.voices, &wiring, (at & 0x1FE) + 1));
	}
	return at >= 0x800 && at < 0x1000 ? board.mail[at >> 1 & 7] : 0;
}
static void chipWrite(uint32_t at, uint16_t data, uint16_t mask) {
	uint16_t* const shared = sharedAt(at);
	if (shared) {
		put(shared, __builtin_bswap16(data), __builtin_bswap16(mask));
	} else if (at >> 12 == 1) {                  // (each byte at the other's place)
		voicesTo(units());
		if (mask & 0xFF) {
			c140Write(&board.voices, &wiring, (at & 0x1FE) + 1, (uint8_t) data, units());
		}
		if (mask & 0xFF00) {
			c140Write(&board.voices, &wiring, at & 0x1FE, (uint8_t) (data >> 8), units());
		}
	} else if (at >= 0x800 && at < 0x1000) {
		put(&board.mail[at >> 1 & 7], data, mask);
	}
}
static uint8_t chipIn(unsigned port) {
	switch (port) {
	case 4: return board.port[0];
	case 5: return board.port[1];
	case 6: return 0;
	case 7: return board.port[2] & 0x80 ? 0xFF : (uint8_t) *hw.switches[board.port[2] >> 5];
	case 8: return board.port[3];
	default: return 0xFF;
	}
}
static void chipOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 4) {
		if (data & 8 && !(board.port[0] & 8)) {
			laterAdd(&board.later, units(), MAIN_RUNS, 0);
			arc37702Stop();
		}
		board.port[0] = data;
	} else if (port == 5) {
		board.port[1] = (uint8_t) ((data & 0xFE) | (data >> 1 & 1));  // (the lowest bit is wired to the next)
	} else if (port == 6) {
		board.port[2] = data;
	} else if (port == 8) {
		board.port[3] = data;
	}
}
static uint16_t chipLevel(unsigned input) {      // the third player's switches, for which there was no port left
	static const uint8_t bits[8] = { 6, 5, 4, 0, 1, 2, 3, 7 };
	return *hw.third >> bits[input & 7] & 1 ? 0xFFFF : 0;
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT];
static uint8_t layers[WIDTH * HEIGHT];           // the priority of what each dot is of
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static bool isDrawn(unsigned tile, unsigned x, unsigned y) {
	return board.outlines[tile * 8 + y] << x & 0x80;
}

// A dot of a map's tile, where it has one
static void mapDot(uint16_t* to, uint8_t* mark, uint16_t code, unsigned tile, unsigned x, unsigned y, uint16_t color, bool sixteen, uint8_t priority) {
	if (code & 0x8000 || isDrawn(tile, x, y)) {
		uint8_t const dot = board.dots[tile * 64 + y * 8 + x];
		*to = (uint16_t) (color + (sixteen ? (code >> 12 & 7) << 4 | (dot & 15) : dot));
		*mark = priority;
	}
}

static void turnedDraw(const struct ArcCanvas* c, uint16_t color, bool sixteen, uint8_t priority) {
	enum { SIDE = 512, AWAY_X = 46, AWAY_Y = -8 };
	const uint16_t* const r = &board.registers[TURN];
	uint32_t const xx = (uint32_t) (int16_t) r[0] << 8, xy = (uint32_t) (int16_t) r[1] << 8, yx = (uint32_t) (int16_t) r[2] << 8, yy = (uint32_t) (int16_t) r[3] << 8;
	for (int y = c->top; y < c->bottom; y++) {
		uint32_t const left = (uint32_t) (c->left + AWAY_X), down = (uint32_t) (y + SEEN + AWAY_Y);
		uint32_t fromX = ((uint32_t) (int16_t) r[4] << 12) + xx * left + yx * down, fromY = ((uint32_t) (int16_t) r[5] << 12) + xy * left + yy * down;
		for (int x = c->left; x < c->right; x++, fromX += xx, fromY += xy) {
			unsigned const atX = fromX >> 16, atY = fromY >> 16;
			if (atX < SIDE && atY < SIDE) {
				uint16_t const code = board.video[TURNED + (atY >> 5 << 6) + (atX >> 5)];
				unsigned const tile = ((code & 0xFBFu) + (atX >> 3 & 3) + ((atY >> 3 & 3) << 6)) & 0xFFF;
				mapDot(&dots[y * WIDTH + x], &layers[y * WIDTH + x], code, tile, atX & 7, atY & 7, color, sixteen, priority);
			}
		}
	}
}

// Eight dots of a row, those whose bits are set in the outline (the left one's is the highest)
static inline void eightDots(uint16_t* to, uint8_t* mark, const uint8_t* from, unsigned outline, uint16_t color, bool four, uint8_t priority) {
	typedef uint8_t Bytes __attribute__((vector_size(8)));
	static const Dots bits = { 128, 64, 32, 16, 8, 4, 2, 1 };
	static const Bytes marks = { 128, 64, 32, 16, 8, 4, 2, 1 };
	Dots const dots = (dotsWide(from) & (uint16_t) (four ? 15 : 255)) + color;
	if (outline == 0xFF) {
		dotsStore(to, dots);
		memset(mark, priority, 8);
		return;
	}
	Bytes m;
	memcpy(&m, mark, sizeof(m));
	Bytes const seen = (Bytes) ((marks & (uint8_t) outline) != 0);
	m = (m & ~seen) | (seen & priority);
	memcpy(mark, &m, sizeof(m));
	dotsStore(to, dotsPick((Dots) ((bits & (uint16_t) outline) != 0), dots, dotsLoad(to)));
}

static void lineOfDots(const struct ArcCanvas* c, int y, unsigned from) {   // straight out of the map's memory
	for (int x = 0; x < WIDTH; x++) {
		uint16_t const two = board.video[(from + (unsigned) x / 2) & (VIDEO / 2 - 1)];
		layers[y * WIDTH + x] = 0xFF;
		if (x >= c->left && x < c->right) {
			dots[y * WIDTH + x] = x & 1 ? two & 0xFF : two >> 8;
		}
	}
}
static void mapDraw(const struct ArcCanvas* c, unsigned which, uint16_t color, bool sixteen, uint8_t priority) {
	enum { AS_DOTS = 0xC001 };
	const uint16_t *const scroll = &board.video[SCROLLS + which * 0x200], *const map = &board.video[which << 12];
	unsigned const away = 0x3A - which * 2;
	unsigned scrollX = away, scrollY = 0;
	for (int at = 0; at < c->bottom + SEEN; at++) {
		uint16_t const across = scroll[at], down = scroll[at + 0x100];
		int const y = at - SEEN;
		scrollX = across & 0x4000 ? away + across : scrollX + (across & 0x1FF);
		scrollY = down & 0x4000 ? (unsigned) (down - at) & 0x1FF : scrollY;
		if (y < c->top) {
			continue;
		}
		if (across == AS_DOTS) {
			lineOfDots(c, y, down + 25u);
			continue;
		}
		unsigned const fromY = ((unsigned) at + scrollY) & 0x1FF;
		for (int x = c->left; x < c->right; x++) {
			unsigned const fromX = ((unsigned) x + scrollX) & 0x1FF;
			uint16_t const code = map[(fromY >> 3) << 6 | fromX >> 3];
			if (!(fromX & 7) && x + 8 <= c->right) {     // a whole tile's row
				unsigned const row = (code & 0xFFFu) * 8 + (fromY & 7), outline = code & 0x8000 ? 0xFF : board.outlines[row];
				if (outline) {
					eightDots(&dots[y * WIDTH + x], &layers[y * WIDTH + x], &board.dots[row * 8], outline,
						(uint16_t) (color + (sixteen ? (code >> 12 & 7) << 4 : 0)), sixteen, priority);
				}
				x += 7;
				continue;
			}
			mapDot(&dots[y * WIDTH + x], &layers[y * WIDTH + x], code, code & 0xFFF, fromX & 7, fromY & 7, color, sixteen, priority);
		}
	}
}

struct Piece {                                   // one tile of a sprite
	int x, y;
	unsigned tile;
	uint16_t color;
	uint8_t priority;
	bool flipX, flipY, whole, sixteen, shaded, darkens;
};
static void pieceDraw(const struct ArcCanvas* c, const struct Piece* p) {
	int const left = p->x > c->left ? p->x : c->left, right = p->x + 8 < c->right ? p->x + 8 : c->right;
	int const top = p->y > c->top ? p->y : c->top, bottom = p->y + 8 < c->bottom ? p->y + 8 : c->bottom;
	for (int y = top; y < bottom; y++) {
		unsigned const fromY = (unsigned) (p->flipY ? 7 - (y - p->y) : y - p->y);
		for (int x = left; x < right; x++) {
			unsigned const fromX = (unsigned) (p->flipX ? 7 - (x - p->x) : x - p->x);
			if (!p->whole && !isDrawn(p->tile, fromX, fromY)) {
				continue;
			}
			uint16_t* const to = &dots[y * WIDTH + x];
			uint8_t* const mark = &layers[y * WIDTH + x];
			if (*mark <= p->priority) {
				uint8_t const dot = board.dots[p->tile * 64 + fromY * 8 + fromX];
				if (p->darkens && !p->whole) {
					*to |= DARK;
				} else {
					*to = (uint16_t) (p->color + (p->sixteen ? dot & 15 : dot) + (p->shaded && !p->whole ? OTHER_COLORS : 0));
				}
			}
			*mark = 0xFF;
		}
	}
}
static void spritesDraw(const struct ArcCanvas* c) {
	const uint16_t* s = &board.video[SPRITES + (board.registers[SPRITE_BANK] & 1) * 0x400];
	for (unsigned i = 0; i < 256; i++, s += 4) {
		int const high = (s[0] >> 12 & 7) + 1, wide = (s[2] >> 12 & 3) + 1;
		bool const sixteen = s[2] & 8;
		unsigned const color = sixteen ? (s[2] & 0xF0u) | (s[2] >> 8 & 15u) : s[2] >> 4 & 15u;
		struct Piece p = { .color = (uint16_t) (color << (sixteen ? 4 : 8)), .priority = s[2] & 7, .flipX = s[2] >> 15, .flipY = s[0] >> 15, .whole = s[1] >> 15,
			.sixteen = sixteen, .shaded = s[2] >> 14 & 1, .darkens = s[2] >> 14 & 1 && color == (sixteen ? 0xFFu : 0xFu) };
		for (int row = 0; row < high; row++) {
			int const y = (s[0] & 0x1FF) + 2 + (p.flipY ? high - 1 - row : row) * 8;
			p.y = ((y + 8) & 0x1FF) - 8 - SEEN;
			for (int column = 0; column < wide; column++) {
				int const x = (s[3] & 0x1FF) - 10 + (p.flipX ? wide - 1 - column : column) * 8;
				p.x = ((x + 16) & 0x1FF) - 8;
				p.tile = ((s[1] & 0xFFFu) + (unsigned) (row << 6) + (unsigned) column) & 0xFFF;
				pieceDraw(c, &p);
			}
		}
	}
}

static void drawTo(int bottom) {                 // the lines up to this one, without it
	int const top = drawn;
	if (bottom <= top) {
		return;
	}
	drawn = bottom;
	const uint16_t *const r = board.registers, *const window = &r[WINDOW];
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		dots[i] = (uint16_t) ((r[MAP_COLORS + 5] & 15) << 8), layers[i] = 0;
	}
	struct ArcCanvas* const c = &canvas;
	c->left = window[0] - 0x48, c->right = window[1] - 0x48;
	c->top = window[2] - SEEN > top ? window[2] - SEEN : top, c->bottom = window[3] - SEEN < bottom ? window[3] - SEEN : bottom;
	if (!r[SHOWS] || c->left < 0 || c->left >= c->right || c->top >= c->bottom) {
		return;
	}
	c->right = c->right < WIDTH ? c->right : WIDTH;
	if (board.stale) {
		memcpy(board.shown, board.colors, sizeof(board.shown));
		board.stale = 0;
	}
	for (uint8_t priority = 0; priority < 8; priority++) {
		for (unsigned map = MAPS; map--;) {
			unsigned const its = map == TURNED_MAP ? 5 : map;
			uint16_t const color = (uint16_t) ((r[MAP_COLORS + its] & 15) << 8);
			bool const sixteen = r[SIXTEENS] >> map & 1;
			if ((r[PRIORITIES + its] & 7) != priority) {
				continue;
			} else if (map == TURNED_MAP) {
				turnedDraw(c, color, sixteen, priority);
			} else {
				mapDraw(c, map, color, sixteen, priority);
			}
		}
	}
	spritesDraw(c);
}

static uint32_t rgb(unsigned r, unsigned g, unsigned b) {
	return r << 16 | g << 8 | b;
}
static unsigned five(unsigned value) {
	return (value & 31) << 3 | (value & 31) >> 2;
}
static void show(void) {
	static uint32_t colors[PENS];
	for (unsigned i = 0; i < COLORS; i++) {      // one word, that stands for a color in two ways
		unsigned const w = board.shown[i];
		colors[i] = rgb(five(w >> 10), five(w >> 5), five(w));
		colors[OTHER_COLORS + i] = rgb(((w >> 5 & 7) + (w >> 13 & 7) * 2) * 255 / 21, ((w >> 2 & 7) + (w >> 10 & 7) * 2) * 255 / 21, ((w & 3) + (w >> 8 & 3) * 2) * 255 / 9);
	}
	for (unsigned i = 0; i < DARK; i++) {
		uint32_t const it = colors[i];
		colors[DARK + i] = rgb((it >> 16) * 3 / 5, (it >> 8 & 0xFF) * 3 / 5, (it & 0xFF) * 3 / 5);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Turns ---

static int64_t lineAt(void) {
	return line < LINES ? ((int64_t) line * THIRDS + (int64_t) board.rest * LINES + 3 * LINES - 1) / (3 * LINES) : INT64_MAX;
}
static void lineBegins(void) {                   // (as the picture counts: the blank's are the last ones before the frame's start)
	unsigned const lets = board.allows ? (uint16_t) ~board.registers[UNASKED] : 0;
	if (line == BLANK_LINE) {
		arc37702Ask(&board.chip, M37702_INT1);
		board.ram[0xF60 / 2] = 0;                // that the chip is ready, which its program doesn't say here
		if (lets & 8) {
			ask(4);
		}
	}
	if (line == (board.registers[PLACE] & 0xFF) && lets & 4) {
		drawTo(line ? line + 1 - SEEN : 0);
		ask(3);
	}
	line++;
}

static int64_t next(void) {
	int64_t const event = laterNext(&board.later), begins = lineAt();
	return event < begins ? event : begins;
}
static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		eventAt = at;
		if (!laterTake(&board.later, at, &one)) {
			lineBegins();
		} else if (one.what == CHIP_CALLED) {
			arc37702Ask(&board.chip, M37702_INT0);
		} else if (board.cpu.held) {
			board.cpu.held = 0;
			arc68kReset(&board.cpu, &bus);
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arc68kRun(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	board.at = paced(board.cpu.clock);
	running = -1;
}
static void runChip(int64_t until) {
	running = CHIP;
	arc37702Run(&board.chip, &chipBus, until);
	running = -1;
}

// --- The board ---

static void loadedState(void) {
	arc68kLoaded(&board.cpu);
	arc37702Loaded(&board.chip);
	board.at = paced(board.cpu.clock);
	laterLoaded(&board.later);
	c140Loaded(&board.voices);
	msm6242Loaded(&board.calendar);
	arcStreamLoaded(&voices);
	board.rest %= 3 * CHIP_CYCLE;
	board.asks &= 0x18, board.allows &= 1, board.stale &= 1;
	memset(board.spare, 0, sizeof(board.spare));
	asksSet();
}

static void unload(void) {
	free(hw.chip);
	hw.chip = NULL;
}

static void map(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, RAM - 1, board.ram, board.ram);
	arc68kMap(&bus, DATA_AT, DATA_AT + DATA - 1, hw.data, NULL);
	if (hw.hasCalendar) {                        // (two pages of the program's space have something else in them)
		arc68kMap(&bus, PROGRAM_AT, PRINTER_AT - 1, hw.program, NULL);
		arc68kMap(&bus, PRINTER_AT + 0x1000, CALENDAR_AT - 1, hw.program + (PRINTER_AT + 0x1000 - PROGRAM_AT) / 2, NULL);
		arc68kMap(&bus, CALENDAR_AT + 0x1000, PROGRAM_AT + PROGRAM - 1, hw.program + (CALENDAR_AT + 0x1000 - PROGRAM_AT) / 2, NULL);
	} else {
		arc68kMap(&bus, PROGRAM_AT, PROGRAM_AT + PROGRAM - 1, hw.program, NULL);
	}
	arc68kMap(&bus, VIDEO_AT, VIDEO_AT + VIDEO - 1, board.video, board.video);
	memset(&chipBus, 0, sizeof(chipBus));
	chipBus.readOther = chipRead, chipBus.writeOther = chipWrite, chipBus.in = chipIn, chipBus.out = chipOut, chipBus.level = chipLevel;
	arc37702Map(&chipBus, 0x3000, 0x3000 + CHIP_RAM - 1, board.chipRam, board.chipRam);
	arc37702Map(&chipBus, 0x10000 - CHIP_ROM, 0xFFFF, hw.chip, NULL);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory *const program = arcMemory("maincpu"), *const data = arcMemory("maskrom");
	const struct ArcMemory* const kept = arcMemory("eeprom");
	bool const isFirst = !strcmp(set->machine, "namcona1");
	hw.hasCalendar = !strcmp(set->machine, "xday2");
	if ((!isFirst && !hw.hasCalendar && strcmp(set->machine, "namcona2") && strcmp(set->machine, "zelos")) || !program || program->size < PROGRAM
		|| !data || data->size < DATA) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.chip = isFirst ? arcChipFile("namcoc69", 0x349134D9, CHIP_ROM) : arcChipFile("namcoc70", 0xB4015F23, CHIP_ROM);
	if (!hw.chip) {
		snprintf(problem, size, "%s.zip is missing: the program inside the chip that starts the board", isFirst ? "namcoc69" : "namcoc70");
		return false;
	}
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		hw.key = strcmp(set->init, keys[i].init) ? hw.key : &keys[i];
	}
	hw.knowsVersion = hw.key && (hw.key->answer == 0x167 || hw.key->answer == 0x168);
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(data->data, data->size);
	hw.program = (const uint16_t*) (const void*) program->data, hw.data = (const uint16_t*) (const void*) data->data;
	hw.kept = hw.hasCalendar ? KEPT_MOST : KEPT;
	static const char* const names[4] = { "P4", "DSW", "P1", "P2" };
	for (unsigned i = 0; i < 4; i++) {
		hw.switches[i] = arcPort(names[i]);
	}
	hw.third = arcPort("P3");
	map();

	hw.turns.cpus[MAIN] = (struct TurnsCpu) { runMain, &board.at, MAIN_CYCLE, &board.cpu.held, 0 };
	hw.turns.cpus[CHIP] = (struct TurnsCpu) { runChip, &board.chip.clock, CHIP_CYCLE, NULL, 0 };
	hw.turns.count = CPUS, hw.turns.longest = LONGEST, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60, arcOutput.soundRate = SAMPLE_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { board.kept, hw.kept };
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video, VIDEO, VIDEO_AT };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.colors, COLORS * 2, COLORS_AT };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	memset(board.kept, 0xFF, sizeof(board.kept));
	if (kept) {
		memcpy(board.kept, kept->data, kept->size < hw.kept ? kept->size : hw.kept);
	}
	return true;
}

static void power(void) {
	static uint8_t before[KEPT_MOST];
	memcpy(before, board.kept, sizeof(before));
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, before, sizeof(before));
	running = MAIN;
	arc68kPower(&board.cpu, &bus);
	board.cpu.held = 1;                          // until the chip lets it run
	running = CHIP;
	arc37702Power(&board.chip, &chipBus);
	running = -1;
	board.port[1] = 1;
	c140Power(&board.voices);
	msm6242Power(&board.calendar, arcTime());
	arcStreamSet(&voices, SAMPLE_RATE, arcOutput.soundRate, 1.0);
	board.random = 0x9D14ABD7;
}

static void frame(void) {
	int64_t const thirds = (int64_t) board.rest + THIRDS, length = thirds / (3 * CHIP_CYCLE) * CHIP_CYCLE;
	line = 0, drawn = 0, eventAt = 0;
	turnsRun(&hw.turns, 0, length);
	eventAt = length;
	drawTo(HEIGHT);
	show();
	voicesTo(length + CHIP_CYCLE);

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	board.rest = (uint32_t) (thirds - length * 3);
	c140Frame(&board.voices, SAMPLES, length);
	msm6242Run(&board.calendar, (uint32_t) length, SECOND);
	arc68kFrame(&board.cpu, length / MAIN_CYCLE * arcCpuPercent / 100);
	arc37702Frame(&board.chip, length / CHIP_CYCLE);
	board.at = paced(board.cpu.clock);
	laterFrame(&board.later, length);
}

static void mode(void) {
}

const struct ArcBoard namcona1Board = { "Namco's NA-1", load, unload, power, frame, mode };
