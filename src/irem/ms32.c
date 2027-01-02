/* Copyright (c) David Haywood, Paul Priest, Luca Elia, Angelo Salese, Alex Marshall
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/ms32.cpp, ms32_v.cpp, ms32_sprite.cpp, jaleco_ms32_sysctrl.cpp, jalcrpt.cpp and bnstars.cpp (BSD-3-Clause). */

// Jaleco's Mega System 32: a V70 with a sprite chip whose sprites are cut out of sheets of 256 by 256 dots and zoomed, a map that turns and zooms,
// one of large tiles and one for text; a Z80 with a YMF271. The board for two players at two screens has all of the picture's parts and the YMF271
// twice. The RAMs of the picture's parts are 8 or 16 bits wide, each with a longword of the V70's for itself.
//
// How the layers lie over each other hangs on a RAM of 8 KiB whose meaning isn't known: MAME's reading of it, found game by game, is used here.
// The maps and the sprites are turned together when the program turns the picture; MAME turns only the maps.

#include "ms32.h"
#include "../cpuv60.h"
#include "../simd.h"
#include "../ymf271.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	HERTZ = 48000000, MAIN_HERTZ = 20000000, SOUND_HERTZ = 8000000, FM_HERTZ = 16934400,
	SLICES = 4, ANSWER = MAIN_HERTZ / 25000,             // parts of a line; cycles that the V70 gives the Z80 to take a command
	STEP = HERTZ / 2000,                                 // ticks for each count of the timer: MAME's guess
	SIDES = 2, COLORS = 0x8000, WIDE = 512, TALL = 256, SPRITES = 0x1000, KEPT = 0x2000,
	TEXT_PENS = 0x6000, BACK_PENS = 0x1000, TURNING_PENS = 0x2000, TURNING_PENS2 = 0x5000,
};
enum Irq { IRQ_TIMER, IRQ_SOUND, IRQ_FIELD = 9, IRQ_BLANK };
enum { BLANK_ACROSS = 0x04, ACROSS = 0x08, BLANK_DOWN = 0x14, DOWN = 0x18 };  // registers with the picture's size: each counts up to 0x1000 from what it has
enum Pick { MAP, BODY, SHADE, DARK };                    // what is seen where a sprite and the maps meet
enum { BACK_BIT = 1, TURNING_BIT = 2, TEXT_BIT = 4 };    // which maps have a dot somewhere
enum What { NOTHING, KEEPS, COMMAND, INPUTS, VIDEO, ANSWERS, ORDER, KEYS, PALETTE, TURNING, LINES_, LIST, TEXT, BACK };  // the bus's areas

struct Side {                                            // one screen's
	uint16_t colors[2 * COLORS];                         // red and green, then blue
	uint16_t turning[0x8000], text[0x2000], back[0x2000], lines[0x800];
	uint16_t list[8 * SPRITES], shown[8 * SPRITES];      // the sprites, and as they were when the last picture ended
	struct Ymf271 fm;
};
static struct Side side[SIDES];
static struct {
	struct ArcV60 main;
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock, fmClock;
	int64_t timerAt;                                     // ticks, or INT64_MAX
	uint32_t work[0x8000];
	uint8_t soundRam[0x4000], order[0x2000];
	uint16_t regs[0x400];                                // the video registers, a longword each
	uint16_t keys;
	uint16_t asks;                                       // interrupts, a bit each
	uint8_t command, answer, waits;                      // between the processors: waits for the Z80 to take it
	uint8_t bank, odd, late, spare[6];
} board;
static uint8_t kept[KEPT];
struct Sheet {                                           // tiles or sprites, a byte for each dot
	const uint8_t* dots;
	uint32_t count;
};
struct Wires {
	struct Sheet text, back, turning, bodies;
	struct Ymf271Bus samples;
	unsigned textAt, backAt, turnAt;                     // its registers
	uint16_t turningPens;
};
static struct {
	bool twin, inverted;                                 // the interrupts of the blank and of every second picture change places
	struct Wires side[SIDES];
	const uint32_t* port[3];                             // INPUTS or P1, P2, DSW
	const uint32_t* key[9];
	const struct ArcMemory* sound;
	uint8_t area[ARC_V70_PAGES];                         // enum What, and from 0x80 on the second side's
	int wait;                                            // cycles that the V70 loses after this instruction
	unsigned across, down, blankAcross, blankDown;       // the picture's size and its blanks in this frame
} hw;
static struct ArcV70Bus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream stream[SIDES];
static uint32_t hues[SIDES][COLORS];
static uint16_t bodies[TALL][WIDE], maps[TALL][WIDE];    // sprites: their priority, color and dot
static uint8_t has[TALL][WIDE];

static uint64_t mainTicks(void) {
	return arcTicks(&board.clock, arcV70Now());
}

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

static unsigned sides(void) {
	return hw.twin ? 2 : 1;
}

// --- Interrupts ---

static uint8_t vector(void) {                            // the highest first
	unsigned n = 15;
	while (n && !(board.asks >> n & 1)) {
		n--;
	}
	return (uint8_t) n;
}

static void ask(enum Irq which, bool line) {
	board.asks = (uint16_t) (line ? board.asks | 1u << which : board.asks & ~(1u << which));
	arcV70Irq(&board.main, board.asks != 0);
}

// --- The picture ---

static void hueSet(unsigned s, unsigned color) {
	const struct Side* const from = &side[s];
	unsigned r = from->colors[2 * color] >> 8, g = from->colors[2 * color] & 0xFF, b = from->colors[2 * color + 1] & 0xFF;
	if (!hw.twin && color < 0x4000) {                    // (the sprites, the large tiles and the turning map can be darkened)
		unsigned const dark = board.regs[0x280 >> 2], darkBlue = board.regs[0x284 >> 2] & 0xFF;
		r = r * (0x100 - (dark >> 8)) >> 8, g = g * (0x100 - (dark & 0xFF)) >> 8, b = b * (0x100 - darkBlue) >> 8;
	}
	hues[s][color] = r << 16 | g << 8 | b;
}

static void huesSet(unsigned from, unsigned to) {
	for (unsigned s = 0; s < sides(); s++) {
		for (unsigned i = from; i < to; i++) {
			hueSet(s, i);
		}
	}
}

static inline uint32_t within(const struct Sheet* t, uint32_t number) {
	return number < t->count ? number : number % t->count;
}

// n dots side by side in a tile's line, over what the maps have
static inline void dotsOnMaps(const uint8_t* from, unsigned n, uint16_t color, uint8_t bit, uint16_t* map, uint8_t* seen) {
	unsigned i = 0;
	for (; i + 8 <= n; i += 8) {
		uint64_t eight;
		memcpy(&eight, from + i, sizeof(eight));
		if (eight) {
			Dots const dots = dotsWide(from + i), where = (Dots) (dots != 0);
			dotsStore(map + i, dotsPick(where, dots + color, dotsLoad(map + i)));
			dotsMark(seen + i, where & bit);
		}
	}
	for (; i < n; i++) {
		if (from[i]) {
			map[i] = (uint16_t) (color + from[i]), seen[i] |= bit;
		}
	}
}

static void mapDraw(const struct Sheet* t, const uint16_t* ram, unsigned size, unsigned columns, unsigned rows, unsigned scrollX, unsigned scrollY,
		uint16_t pens, uint8_t bit) {
	for (unsigned y = 0; y < hw.down; y++) {
		unsigned const row = (y + scrollY) / size % rows, line = (y + scrollY) % size;
		for (unsigned x = 0; x < hw.across;) {
			unsigned const at = x + scrollX, column = at / size % columns, first = at % size;
			const uint16_t* const tile = ram + 2 * (row * columns + column);
			const uint8_t* const from = t->dots + within(t, tile[0]) * size * size + line * size;
			uint16_t const color = (uint16_t) (pens + (tile[1] & 15) * 256);
			unsigned const n = size - first < hw.across - x ? size - first : hw.across - x;
			dotsOnMaps(from + first, n, color, bit, &maps[y][x], &has[y][x]);
			x += n;
		}
	}
}

static uint32_t wide(const uint16_t* low, unsigned bits) {  // a number of 17 or 18 bits in two registers
	uint32_t const value = low[0] | (uint32_t) (low[1] & ((1u << (bits - 16)) - 1)) << 16;
	return value >> (bits - 1) & 1 ? value | ~UINT32_C(0) << bits : value;
}

static void turningDraw(const struct Side* from, const struct Wires* w) {
	const uint16_t* const r = board.regs + w->turnAt;
	uint32_t const x0 = (wide(r, 18) + r[12] + (r[14] & 1) * 0x400) << 16, y0 = (wide(r + 2, 18) + r[13] + (r[15] & 1) * 0x400) << 16;
	bool const lines = r[23] & 1;                        // each line has its own place and direction
	for (unsigned y = 0; y < hw.down; y++) {
		const uint16_t* const own = from->lines + 8 * (y & 0xFF);
		uint32_t u = x0, v = y0, du, dv;
		if (lines) {
			u += wide(own, 18) << 16, v += wide(own + 2, 18) << 16, du = wide(own + 4, 17) << 8, dv = wide(own + 6, 17) << 8;
		} else {
			du = wide(r + 4, 17) << 8, dv = wide(r + 6, 17) << 8;
			u += y * (wide(r + 10, 17) << 8), v += y * (wide(r + 8, 17) << 8);
		}
		if (du == 1u << 16 && !dv) {                     // neither turned nor sized: whole tiles
			for (unsigned x = 0, at = u >> 16; x < hw.across;) {
				unsigned const first = at & 15, n = 16 - first < hw.across - x ? 16 - first : hw.across - x;
				const uint16_t* const tile = from->turning + 2 * ((v >> 20 & 127) * 128 + (at >> 4 & 127));
				const uint8_t* const dots = w->turning.dots + within(&w->turning, tile[0]) * 256 + (v >> 12 & 0xF0);
				dotsOnMaps(dots + first, n, (uint16_t) (w->turningPens + (tile[1] & 15) * 256), TURNING_BIT, &maps[y][x], &has[y][x]);
				x += n, at += n;
			}
			continue;
		}
		for (unsigned x = 0; x < hw.across; x++, u += du, v += dv) {
			unsigned const column = u >> 20 & 127, row = v >> 20 & 127;
			const uint16_t* const tile = from->turning + 2 * (row * 128 + column);
			uint8_t const dot = w->turning.dots[within(&w->turning, tile[0]) * 256 + (v >> 12 & 0xF0) + (u >> 16 & 15)];
			if (dot) {
				maps[y][x] = (uint16_t) (w->turningPens + (tile[1] & 15) * 256 + dot), has[y][x] |= TURNING_BIT;
			}
		}
	}
}

// A sprite's line from its dot i on, onto the picture's from x on
static void lineDraw(const uint8_t* from, unsigned left, unsigned width, unsigned i, bool flip, uint32_t color, uint16_t* to, unsigned x) {
	if (x >= hw.across || i >= width) {
		return;
	}
	uint8_t line[2 * 256];                               // (what is beyond the sheet's 256 dots is clear)
	unsigned const last = left + width - 1;
	for (unsigned block = left >> 3; block <= last >> 3; block++) {
		uint64_t const eight = 0;
		memcpy(line + 8 * block, block < 32 ? from + 64 * block : (const uint8_t*) &eight, 8);
	}
	unsigned const n = width - i < hw.across - x ? width - i : hw.across - x;
	unsigned k = 0;
	for (; k + 8 <= n; k += 8) {
		const uint8_t* const at = flip ? line + last - i - k - 7 : line + left + i + k;
		uint64_t eight;
		memcpy(&eight, at, sizeof(eight));
		if (eight) {
			Dots const dots = dotsTurned(at, flip), old = dotsLoad(to + x + k);
			dotsStore(to + x + k, dotsPick((Dots) (dots != 0) & (Dots) ((old & 0xFF) == 0), dots | (uint16_t) color, old));
		}
	}
	for (; k < n; k++) {
		uint8_t const dot = line[flip ? last - i - k : left + i + k];
		if (dot && !(to[x + k] & 0xFF)) {
			to[x + k] = (uint16_t) (color | dot);
		}
	}
}

static void bodyDraw(const uint16_t* s, const struct Sheet* t) {
	if (!(s[0] & 4) || !s[6] || !s[7]) {
		return;
	}
	// A sheet is stored in blocks of 8 by 8 dots.
	const uint8_t* const sheet = t->dots + (size_t) within(t, s[2] & 0xFFF) * 0x10000;
	uint32_t const color = (uint32_t) (s[2] >> 12) << 8 | (uint32_t) (s[0] & 0xF0) << 8;
	uint32_t const left = s[1] & 0xFF, top = s[1] >> 8, width = ((s[3] & 0xFFu) + 1) << 8, height = ((s[3] >> 8) + 1u) << 8;
	int x0 = (s[5] & 0x3FF) - (s[5] & 0x400), y0 = (s[4] & 0x1FF) - (s[4] & 0x200);
	uint32_t u0 = 0, v = 0;
	if (x0 < 0) {
		u0 = (uint32_t) -x0 * s[6], x0 = 0;
	}
	if (y0 < 0) {
		v = (uint32_t) -y0 * s[7], y0 = 0;
	}
	for (unsigned y = (unsigned) y0; y < hw.down && v < height; y++, v += s[7]) {
		uint32_t const row = top + ((s[0] & 2 ? height - v - 1 : v) >> 8);
		if (row > 0xFF) {
			continue;
		}
		const uint8_t* const from = sheet + (row >> 3) * 0x800 + (row & 7) * 8;
		if (s[6] == 0x100) {                             // as wide as it is stored
			lineDraw(from, left, width >> 8, u0 >> 8, s[0] & 1, color, bodies[y], (unsigned) x0);
			continue;
		}
		for (unsigned x = (unsigned) x0, u = u0; x < hw.across && u < width; x++, u += s[6]) {
			uint32_t const column = left + ((s[0] & 1 ? width - u - 1 : u) >> 8);
			uint8_t const dot = column > 0xFF ? 0 : from[(column >> 3) * 64 + (column & 7)];
			if (dot && !(bodies[y][x] & 0xFF)) {         // (the first of the list is on top)
				bodies[y][x] = (uint16_t) (color | dot);
			}
		}
	}
}

static void bodiesDraw(const uint16_t* list, const struct Sheet* t) {
	if (board.regs[0x210 >> 2] & 0x8000) {
		for (unsigned i = 0; i + 1 < SPRITES; i++) {
			bodyDraw(list + 8 * i, t);
		}
	} else {
		for (unsigned i = SPRITES; i--;) {
			bodyDraw(list + 8 * i, t);
		}
	}
}

static uint8_t ordered(unsigned at) {
	return board.order[at >> 1];
}

static void mapsDraw(void) {
	unsigned text = 0, back = 0, turning = 0;            // which comes when
	*((ordered(0x2B00) == 0x34) ? &text : &turning) += 1;
	*((ordered(0x2E00) == 0x34) ? &text : &back) += 1;
	text = ordered(0x3A00) == 0x09 ? 3 : text;
	*((ordered(0x3A00) & 0x30) ? &turning : &back) += 1;
	const struct Side* const s = &side[0];
	const struct Wires* const w = &hw.side[0];
	const uint16_t *const t = board.regs + w->textAt, *const b = board.regs + w->backAt;
	bool const strip = board.regs[0xA7C >> 2] & 1;       // of 256 by 16 tiles instead of 64 by 64
	for (unsigned place = 0; place < 4; place++) {
		if (turning == place) {
			turningDraw(s, w);
		} else if (back == place) {
			mapDraw(&w->back, s->back, 16, strip ? 256 : 64, strip ? 16 : 64, b[0] + b[2] + 0x10u, b[3] + b[5], BACK_PENS, BACK_BIT);
		} else if (text == place) {
			mapDraw(&w->text, s->text, 8, 64, 64, t[0] + t[2] + 0x18u, t[3] + t[5], TEXT_PENS, TEXT_BIT);
		}
	}
}

static void picksSet(uint8_t (*picks)[8]) {              // by the sprites' priority and the maps that have a dot there
	static const uint16_t places[8] = { 0x1500, 0x1400, 0x1100, 0x1000, 0x0500, 0x0400, 0x0100, 0x0000 };
	for (unsigned priority = 0; priority < 16; priority++) {
		unsigned kind = 0;
		for (unsigned i = 0; i < 8; i++) {
			kind |= ordered(priority << 4 | 0x0A00 | places[i]) & 0x38 ? 1u << i : 0;
		}
		for (unsigned m = 0; m < 8; m++) {
			enum Pick pick;
			switch (kind) {
			case 0x00: case 0xC0: pick = BODY; break;
			case 0xCC: pick = m & TURNING_BIT ? MAP : BODY; break;
			case 0xF0: pick = m & TEXT_BIT ? MAP : BODY; break;
			case 0xF8: pick = m == TURNING_BIT ? BODY : MAP; break;
			case 0xFC: pick = m > 1 ? MAP : BODY; break;
			case 0xFE: pick = m & TEXT_BIT ? MAP : m ? SHADE : BODY; break;
			default: pick = DARK; break;
			}
			picks[priority][m] = (uint8_t) pick;
		}
	}
}

static void twinPicksSet(uint8_t (*picks)[8]) {
	for (unsigned priority = 0; priority < 16; priority++) {
		unsigned const behind = priority == 0 ? 0 : priority < 14 ? 0xF0 : priority == 14 ? 0xFC : 0xFE;
		for (unsigned m = 0; m < 8; m++) {
			picks[priority][m] = behind >> m & 1 ? MAP : BODY;
		}
	}
}

static void sideDraw(unsigned s, unsigned left) {
	if (arcPictureSkipped) {
		return;
	}
	uint8_t picks[16][8];
	for (unsigned y = 0; y < hw.down; y++) {
		memset(bodies[y], 0, hw.across * 2u), memset(maps[y], 0, hw.across * 2u), memset(has[y], 0, hw.across);
	}
	if (hw.twin) {
		const struct Wires* const w = &hw.side[s];
		const uint16_t *const t = board.regs + w->textAt, *const b = board.regs + w->backAt;
		mapDraw(&w->back, side[s].back, 16, 64, 64, b[0] + b[2] + 0x10u, b[3] + b[5], BACK_PENS, BACK_BIT);
		turningDraw(&side[s], w);
		mapDraw(&w->text, side[s].text, 8, 64, 64, t[0] + t[2] + 0x18u, t[3] + t[5], TEXT_PENS, TEXT_BIT);
		bodiesDraw(side[s].list, &w->bodies);
		twinPicksSet(picks);
	} else {
		mapsDraw();
		bodiesDraw(side[s].shown, &hw.side[s].bodies);
		picksSet(picks);
	}
	bool const turned = board.regs[0] & 2;
	const uint32_t* const hue = hues[s];
	for (unsigned y = 0; y < hw.down; y++) {
		uint32_t* const out = arcPicture + (turned ? hw.down - 1 - y : y) * (unsigned) arcOutput.width + left;
		for (unsigned x = 0; x < hw.across; x++) {
			unsigned const body = bodies[y][x], pick = picks[body >> 12][has[y][x]];
			uint32_t const map = hue[maps[y][x]];
			uint32_t const color = pick == BODY && body & 0xFF ? hue[body & 0xFFF] : pick == SHADE ? map >> 1 & 0x7F7F7F : pick == DARK ? 0 : map;
			out[turned ? hw.across - 1 - x : x] = color;
		}
	}
}

// --- The sound side ---

static void fmTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.fmClock, ticks);
	for (unsigned s = 0; s < sides(); s++) {
		ymf271To(&side[s].fm, &hw.side[s].samples, clock, &stream[s], NULL);
	}
}

static void banksSet(void) {
	for (unsigned i = 0; i < 2; i++) {
		uint32_t const at = 0x4000 + (board.bank >> 4 * i & 15) * UINT32_C(0x4000);
		uint16_t const to = (uint16_t) (0x8000 + 0x4000 * i);
		arcZ80Map(&soundBus, to, to + 0x3FFF, at + 0x4000 <= hw.sound->size ? hw.sound->data + at : NULL, NULL);
	}
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static struct Ymf271* chipAt(uint16_t address, unsigned* s) {  // NULL for none
	unsigned const at = address & 0xFFF0;
	*s = hw.twin && at == 0x3F00 ? 1 : 0;
	return at == 0x3F00 || (hw.twin && at == 0x3F20) ? &side[*s].fm : NULL;
}

static uint8_t soundRead(uint16_t address) {
	unsigned s;
	struct Ymf271* const chip = chipAt(address, &s);
	if (address == 0x3F10) {
		board.waits = 0;
		return (uint8_t) ~board.command;
	} else if (chip) {
		fmTo(soundTicks());
		return ymf271Read(chip, &hw.side[s].samples, address & 15);
	}
	return address < 0x3F00 ? hw.sound->data[address] : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	unsigned s;
	struct Ymf271* const chip = chipAt(address, &s);
	if (address == 0x3F10) {
		board.answer = data;
		ask(IRQ_SOUND, true);
	} else if (chip) {
		fmTo(soundTicks());
		ymf271Write(chip, &hw.side[s].samples, address & 15, data);
	} else if (address == 0x3F80) {
		board.bank = data;
		banksSet();
	}
}

static uint8_t soundIn(uint16_t port) {
	(void) port;
	return 0;
}

static void soundOutPort(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.z80, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The V70's bus ---

static uint32_t keysRead(unsigned player) {              // a row of keys: MAME has its lines in another order than the board
	uint32_t row = 0x3F;
	if (hw.twin) {
		unsigned const n = (board.keys >> 13 & 1) << 1 | (board.keys >> 7 & 1);
		row = *hw.key[5 * player + n];  // (a panel has five rows; the game doesn't ask for the fifth, a betting one's)
	} else {
		for (unsigned i = 0; i < 5; i++) {
			row &= board.keys >> i & 1 ? *hw.key[i] : 0x3F;
		}
	}
	return 0xC0 | (row >> 4 & 1) << 5 | (row >> 2 & 1) << 4 | (row >> 3 & 1) << 3 | (row >> 1 & 1) << 2 | (row & 1) << 1 | (row >> 5 & 1);
}

static uint32_t inputs(unsigned at) {
	if (at == 0x10) {
		return *hw.port[2];
	} else if (at == 4 || (at == 8 && hw.twin)) {
		uint32_t const port = *hw.port[at == 8];
		return hw.key[0] ? (port & ~UINT32_C(0xFF)) | keysRead(at == 8) : port;
	}
	return 0;
}

static bool readable(unsigned reg) {                     // of the video registers
	return (reg >= 0x200 && reg < 0x280) || (!hw.twin && ((reg >= 0x600 && reg < 0x660) || (reg >= 0xA00 && reg < 0xA18) || (reg >= 0xA20 && reg < 0xA38)));
}

static uint16_t* wordAt(uint32_t address, unsigned area) {  // in the RAMs of 16 bits; NULL for none
	struct Side* const s = &side[area >> 7];
	unsigned const at = address >> 2;
	switch (area & 0x7F) {
	case PALETTE: return &s->colors[at & 0xFFFF];
	case TURNING: return &s->turning[at & 0x7FFF];
	case LINES_: return &s->lines[at & 0x7FF];
	case LIST: return &s->list[at & 0x7FFF];
	case TEXT: return &s->text[at & 0x1FFF];
	case BACK: return &s->back[at & 0x1FFF];
	default: return NULL;
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	unsigned const area = hw.area[address >> ARC_V60_PAGE];
	bool const upper = address & 2;
	if (area == INPUTS) {
		return (uint16_t) (inputs(address & 0x1C) >> (upper ? 16 : 0));
	} else if (upper) {
		return 0;
	}
	const uint16_t* const word = wordAt(address, area);
	if (word) {
		return *word;
	} else if (area == KEEPS) {
		return kept[address >> 2 & (KEPT - 1)];
	} else if (area == ORDER) {
		return board.order[address >> 2 & 0x1FFF];
	} else if (area == VIDEO && readable(address & 0xFFC)) {
		return board.regs[address >> 2 & 0x3FF];
	} else if (area == ANSWERS) {
		soundTo(mainTicks());
		ask(IRQ_SOUND, false);
		return (uint8_t) ~board.answer;
	}
	return 0;
}

static void timerSet(void) {                             // from now on
	bool const runs = board.regs[0] & 8;
	unsigned const count = 0x1000 - (board.regs[0x30 >> 2] & 0xFFF);
	board.timerAt = runs ? (int64_t) mainTicks() + (int64_t) count * STEP : INT64_MAX;
	if (!runs) {
		ask(IRQ_TIMER, false);
	}
	arcV70Stop();
}

static void videoWrite(unsigned reg, uint16_t data, uint16_t mask) {
	uint16_t* const r = &board.regs[reg >> 2];
	uint16_t const before = *r;
	put(r, data, mask);
	switch (reg) {
	case 0x00: case 0x30: timerSet(); break;
	case 0x34: ask(IRQ_TIMER, false); break;
	case 0x38:
		if (data & 1) {
			soundTo(mainTicks());
			arcZ80Reset(&board.z80);
		}
		break;
	case 0x3C: ask(IRQ_BLANK, false), ask(IRQ_FIELD, false); break;
	case 0x4C: board.answer = 0xFF; break;
	case 0x58: ask(IRQ_FIELD, false); break;           // (by the interrupt's number, also where the two have changed places)
	case 0x5C: ask(IRQ_BLANK, false); break;
	case 0x280: case 0x284:
		if (!hw.twin && *r != before) {
			huesSet(0, 0x4000);
		}
		break;
	case 0xE00: board.keys = hw.twin ? *r : board.keys; break;
	default: break;
	}
}

static void commandWrite(uint8_t data) {
	soundTo(mainTicks());
	board.command = data;
	if (!board.waits) {
		board.waits = 1, board.z80.nmi |= 1;
	}
	arcV70Stop();
	hw.wait = ANSWER;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const area = hw.area[address >> ARC_V60_PAGE];
	if (address & 2) {
		return;
	}
	uint16_t* const word = wordAt(address, area);
	if (word) {
		put(word, data, mask);
		if ((area & 0x7F) == PALETTE) {
			hueSet(area >> 7, address >> 3 & (COLORS - 1));
		}
	} else if (area == VIDEO) {
		videoWrite(address & 0xFFC, data, mask);
	} else if (area == KEYS) {
		put(&board.keys, data, mask);
	} else if (mask & 0xFF && area == KEEPS) {
		kept[address >> 2 & (KEPT - 1)] = (uint8_t) data;
	} else if (mask & 0xFF && area == ORDER) {
		board.order[address >> 2 & 0x1FFF] = (uint8_t) data;
	} else if (mask & 0xFF && area == COMMAND) {
		commandWrite((uint8_t) data);
	}
}

// --- Loading ---

// The tiles are stored with their address lines and data crossed by a chip on the game's own board, in two groups of cascading XORs.
struct Cross {
	const char* init;
	uint32_t place;
	uint8_t text, back;                                  // for the data
};
static const struct Cross crosses[] = {
	{ "ss91022_10", 0x00000, 0x35, 0xA3 }, { "ss92046_01", 0x00020, 0x7E, 0x9B }, { "ss92047_01", 0x24000, 0x18, 0x55 },
	{ "ss92048_01", 0x20400, 0xD6, 0xD4 }, { "bnstars", 0x00020, 0x7E, 0x9B },
};

static uint32_t crossed(uint32_t at, const uint8_t* lines, unsigned bits) {  // lines: from which bit each one comes, the highest first
	uint32_t to = 0;
	for (unsigned bit = bits; bit--;) {
		if (at >> lines[bits - 1 - bit] & 1) {           // each inverts all of its group from there on up
			to ^= bit >= 10 ? ((1u << bits) - 1) & ~((1u << bit) - 1) : 0x3FF & ~((1u << bit) - 1);
		}
	}
	return to;
}

static bool uncross(struct ArcMemory* m, const uint8_t* lines, unsigned bits, uint32_t place, uint8_t flip) {
	uint8_t* const from = malloc(m->size);
	if (!from) {
		return false;
	}
	memcpy(from, m->data, m->size);
	uint32_t const inside = (1u << bits) - 1;
	for (uint32_t i = 0; i < m->size; i++) {
		uint32_t const at = (i & ~inside) | crossed(i ^ place, lines, bits);
		m->data[i] = (at < m->size ? from[at] : 0) ^ (uint8_t) i ^ flip;
	}
	free(from);
	return true;
}

static bool uncrossAll(void) {
	static const uint8_t text[19] = { 18, 17, 7, 3, 14, 13, 0, 11, 10, 9, 8, 16, 6, 12, 4, 15, 2, 1, 5 };
	static const uint8_t back[20] = { 19, 8, 17, 2, 15, 14, 13, 12, 1, 10, 9, 3, 7, 6, 5, 4, 18, 16, 11, 0 };
	static const char* const names[2][SIDES][2] = { { { "txtiles", "bgtiles" }, { NULL, NULL } }, { { "txtiles_l", "bgtiles_l" }, { "txtiles_r", "bgtiles_r" } } };
	const struct Cross* c = NULL;
	for (unsigned i = 0; i < sizeof(crosses) / sizeof(crosses[0]); i++) {
		c = !strcmp(arcGame.set->init, crosses[i].init) ? &crosses[i] : c;
	}
	bool good = c != NULL;
	for (unsigned s = 0; good && s < sides(); s++) {
		struct ArcMemory* const t = (struct ArcMemory*) arcMemory(names[hw.twin][s][0]);
		struct ArcMemory* const b = (struct ArcMemory*) arcMemory(names[hw.twin][s][1]);
		// (the second one's place differs from the first's by a bit on one of the chips)
		uint32_t const low = c->place == 0x00020 ? 0x00001 : c->place;
		good = t && b && uncross(t, text, 19, c->place ^ 0x1005D, c->text) && uncross(b, back, 20, low ^ 0xC1C5B, c->back);
	}
	return good;
}

static bool sheet(struct Sheet* t, const char* tag, uint32_t each) {
	const struct ArcMemory* const m = arcMemory(tag);
	if (!m || m->size < each) {
		return false;
	}
	t->dots = m->data, t->count = (uint32_t) (m->size / each);
	return true;
}

static bool sheetsLoad(void) {
	static const char* const one[5] = { "txtiles", "bgtiles", "roztiles", "sprite", "ymf" };
	static const char* const two[SIDES][5] = {
		{ "txtiles_l", "bgtiles_l", "roztiles_l", "sprite.0", "ymf.1" }, { "txtiles_r", "bgtiles_r", "roztiles_r", "sprite.1", "ymf.2" },
	};
	for (unsigned s = 0; s < sides(); s++) {
		const char* const* const tags = hw.twin ? two[s] : one;
		struct Wires* const w = &hw.side[s];
		const struct ArcMemory* const samples = arcMemory(tags[4]);
		if (!samples || !sheet(&w->text, tags[0], 64) || !sheet(&w->back, tags[1], 256) || !sheet(&w->turning, tags[2], 256)
				|| !sheet(&w->bodies, tags[3], 0x10000)) {
			return false;
		}
		w->samples = (struct Ymf271Bus) { .data = samples->data, .size = (uint32_t) samples->size };
		w->textAt = (s ? 0xC00 : 0xA00) >> 2, w->backAt = (s ? 0xC20 : 0xA20) >> 2, w->turnAt = (s ? 0x700 : hw.twin ? 0x400 : 0x600) >> 2;
		w->turningPens = hw.twin ? TURNING_PENS2 : TURNING_PENS;
	}
	return true;
}

static void area(uint32_t from, uint32_t to, uint8_t what) {  // of the last 64 MiB
	memset(hw.area + (from >> ARC_V60_PAGE), what, ((to - from) >> ARC_V60_PAGE) + 1);
}

static void plain(uint32_t from, uint32_t to, void* data, uint32_t size, bool writes) {  // repeated from there to there
	for (uint32_t at = from; at < to; at += 1 << ARC_V60_PAGE) {
		uint8_t* const page = (uint8_t*) data + ((at - from) & (size - 1));
		bus.read[at >> ARC_V60_PAGE] = page, bus.write[at >> ARC_V60_PAGE] = writes ? page : NULL;
	}
}

static void busSet(struct ArcMemory* program) {
	enum { SECOND = 0x80 };
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = vector;
	area(0x0800000, 0x09FFFFF, COMMAND), area(0x0C00000, 0x0DFFFFF, INPUTS), area(0x0E00000, 0x0FFFFFF, VIDEO);
	area(0x1000000, 0x103FFFF, ANSWERS), area(0x1400000, 0x15FFFFF, PALETTE);
	if (hw.twin) {
		area(0x1200000, 0x123FFFF, PALETTE | SECOND), area(0x2000000, 0x201FFFF, TURNING | SECOND), area(0x2400000, 0x241FFFF, TURNING);
		area(0x2800000, 0x281FFFF, LIST), area(0x2820000, 0x283FFFF, LIST | SECOND);
		area(0x2A00000, 0x2A07FFF, TEXT | SECOND), area(0x2A08000, 0x2A0FFFF, BACK | SECOND);
		area(0x2C00000, 0x2C07FFF, TEXT), area(0x2C08000, 0x2C0FFFF, BACK);
		plain(0x0000000, 0x0200000, program->data, 0x200000, false);
	} else {
		area(0x0000000, 0x01FFFFF, KEEPS), area(0x1180000, 0x11BFFFF, ORDER), area(0x11C0000, 0x11C0FFF, KEYS);
		area(0x2000000, 0x21FFFFF, TURNING), area(0x2200000, 0x23FFFFF, LINES_), area(0x2800000, 0x29FFFFF, LIST);
		for (uint32_t at = 0x2C00000; at < 0x2E00000; at += 0x10000) {
			area(at, at + 0x7FFF, TEXT), area(at + 0x8000, at + 0xFFFF, BACK);
		}
	}
	plain(0x2E00000, 0x2F00000, board.work, sizeof(board.work), true);
	plain(0x3000000, 0x4000000, program->data, 0x200000, false);

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOutPort;
	arcZ80Map(&soundBus, 0x0000, 0x3EFF, hw.sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x7FFF, board.soundRam, board.soundRam);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.fmClock.hertz = FM_HERTZ;
	board.clock.base = board.soundClock.base = board.fmClock.base = HERTZ;
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.fmClock.rest %= HERTZ;
}

static uint32_t lineTicks(void) {
	return (hw.across + hw.blankAcross) * (board.regs[0] & 1 ? 6 : 8);
}

static unsigned sizeOf(unsigned reg) {
	return 0x1000 - (board.regs[reg >> 2] & 0xFFF);
}

static void sizeSet(void) {                              // what the program has asked for by now, if it is a picture
	hw.across = sizeOf(ACROSS), hw.down = sizeOf(DOWN), hw.blankAcross = sizeOf(BLANK_ACROSS), hw.blankDown = sizeOf(BLANK_DOWN);
	bool const fits = hw.across >= 64 && hw.across <= (hw.twin ? 432 : WIDE) && hw.down >= 64 && hw.down <= TALL;
	bool const paced = hw.blankAcross <= 512 && hw.blankDown && hw.blankDown <= 256;
	if (!fits || !paced) {
		hw.across = 320, hw.down = 224, hw.blankAcross = 64, hw.blankDown = 39;
	}
	arcOutput.width = (int) (hw.across * sides()), arcOutput.height = (int) hw.down;
	arcOutput.frameRate = (double) HERTZ / lineTicks() / (hw.down + hw.blankDown);
}

static void stateLoaded(void) {
	arcV70Loaded();
	clocksSet();
	sizeSet();
	banksSet();
	arcZ80Loaded(&board.z80);
	board.main.clock = board.main.clock < -100000 || board.main.clock > 100000 ? 0 : board.main.clock;
	board.main.dead &= 1, board.odd &= 1, board.late &= 1, board.waits &= 1;
	board.timerAt = board.timerAt < 0 ? 0 : board.timerAt;
	board.asks &= 1u << IRQ_TIMER | 1u << IRQ_SOUND | 1u << IRQ_FIELD | 1u << IRQ_BLANK;
	arcV70Irq(&board.main, board.asks != 0);
	for (unsigned s = 0; s < sides(); s++) {
		ymf271Loaded(&side[s].fm);
		arcStreamLoaded(&stream[s]);
	}
	huesSet(0, COLORS);
}

static bool load(char* problem, size_t size) {
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.twin = !strcmp(machine, "bnstars"), hw.inverted = !strcmp(machine, "ms32_invert_lines");
	if (!hw.twin && !hw.inverted && strcmp(machine, "ms32")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	hw.sound = arcMemory("audiocpu");
	if (!program || program->size < 0x200000 || !hw.sound || hw.sound->size < 0x4000 || !sheetsLoad() || !uncrossAll()) {
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.port[0] = arcPort(hw.twin ? "P1" : "INPUTS"), hw.port[1] = arcPort("P2"), hw.port[2] = arcPort("DSW");
	bool const mahjong = arcPort("KEY0") != arcPort("");  // (no port has an empty name: it gives what stands for one that isn't there)
	for (unsigned i = 0; mahjong && i < (hw.twin ? 9 : 5); i++) {
		char tag[8];
		snprintf(tag, sizeof(tag), "KEY%u", i);
		hw.key[i] = arcPort(tag);
	}
	busSet(program);
	sizeSet();
	arcOutput.aspect = (hw.twin ? 8.0 : 4.0) / 3.0, arcOutput.soundRate = (double) FM_HERTZ / YMF271_SAMPLE;
	arcWork = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0xFEE00000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) side[0].colors, sizeof(side[0].colors), 0xFD400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) side[0].text, sizeof(side[0].text), 0xFEC00000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) side[0].back, sizeof(side[0].back), 0xFEC08000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) side[0].turning, sizeof(side[0].turning), 0xFE000000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) side[0].list, sizeof(side[0].list), 0xFE800000 };
	memset(kept, 0, sizeof(kept));
	if (!hw.twin) {
		arcKept = (struct ArcKept) { kept, KEPT };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	arcStatePart(side, sides() * sizeof(side[0]), NULL);
	for (unsigned s = 0; s < sides(); s++) {
		arcStreamPart(&stream[s]);
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(side, 0, sizeof(side));
	board.regs[ACROSS >> 2] = 0x1000 - 320, board.regs[DOWN >> 2] = 0x1000 - 224;
	board.regs[BLANK_ACROSS >> 2] = 0x1000 - 64, board.regs[BLANK_DOWN >> 2] = 0x1000 - 39;
	board.regs[0x280 >> 2] = board.regs[0x284 >> 2] = 0xFFFF, board.regs[0x210 >> 2] = 0x8000;
	board.bank = 0x10, board.late = arcMameLike;
	board.timerAt = INT64_MAX;
	clocksSet();
	sizeSet();
	arcV70Power(&board.main, true);
	arcZ80Power(&board.z80);
	banksSet();
	for (unsigned s = 0; s < sides(); s++) {
		ymf271Power(&side[s].fm);
		arcStreamSet(&stream[s], arcOutput.soundRate, arcOutput.soundRate, 0.25);
	}
	huesSet(0, COLORS);
}

// --- Running ---

static void runTo(uint64_t ticks) {
	for (;;) {
		int64_t const at = board.timerAt, until = arcCycles(&board.clock, at < (int64_t) ticks ? (uint64_t) at : ticks);
		if (board.main.clock < until) {                  // (a write that sets the timer, or that waits for the Z80, ends the run)
			hw.wait = 0;
			arcV70Run(&board.main, &bus, until);
			board.main.clock += hw.wait;
		} else if (at <= (int64_t) ticks) {
			ask(IRQ_TIMER, true);
			board.timerAt += (int64_t) (0x1000 - (board.regs[0x30 >> 2] & 0xFFF)) * STEP;
		} else {
			break;
		}
	}
	soundTo(ticks);
}

static void soundOut(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	fmTo(length);
	unsigned const n = stream[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned s = 0; s < sides(); s++) {
		arcStreamMix(&stream[s], sums, n);
	}
	arcSoundFinish(sums, n);
}

static void frame(void) {                                // from one blank's start to the next one's
	clocksSet();
	sizeSet();
	uint32_t const line = lineTicks(), lines = hw.down + hw.blankDown, length = line * lines;
	for (unsigned n = 0; n < lines; n++) {
		if (n == 0) {
			memcpy(side[0].shown, side[0].list, sizeof(side[0].shown));
		}
		if (!board.late && (n == 0 || (n == hw.blankDown && board.odd))) {
			ask((n == 0) != hw.inverted ? IRQ_BLANK : IRQ_FIELD, true);
		}
		for (unsigned i = 1; i <= SLICES; i++) {
			runTo((uint64_t) n * line + i * line / SLICES);
		}
	}
	board.odd ^= 1, board.late = 0;
	for (unsigned s = 0; s < sides(); s++) {
		sideDraw(s, s * hw.across);
	}
	soundOut(length);
	board.main.clock -= arcClockFrame(&board.clock, length);
	arcZ80Frame(&board.z80, arcClockFrame(&board.soundClock, length));
	int64_t const passed = arcClockFrame(&board.fmClock, length);
	for (unsigned s = 0; s < sides(); s++) {
		ymf271Frame(&side[s].fm, passed);
	}
	if (board.timerAt != INT64_MAX) {
		board.timerAt -= length;
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void mode(void) {
}

const struct ArcBoard ms32Board = { .name = "ms32", .load = load, .unload = unload, .power = power, .frame = frame, .mode = mode };
const struct ArcBoard bnstarsBoard = { .name = "bnstars", .load = load, .unload = unload, .power = power, .frame = frame, .mode = mode };
