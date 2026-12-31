/* Copyright (c) Luca Elia, David Haywood, Paul Priest, Angelo Salese, Alex Marshall
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/tetrisp2.cpp, tetrisp2_v.cpp, ms32_sprite.cpp and jaleco_ms32_sysctrl.cpp (BSD-3-Clause). */

// Jaleco's boards of 1997 to 2000 with a 68000 and the picture of the Mega System 32: sprites cut out of sheets of 256 by 256 dots, which don't zoom
// here, a map that turns and zooms, one of large tiles and one for text. The program sets the picture's size and its blanks, and a timer. tetrisp2 and
// the rockn sets have a YMZ280B, whose samples lie in banks on the latter; nndmseal has an MSM6295 with banks.
//
// How the layers lie over each other hangs on a RAM whose meaning isn't known: MAME's reading of it is used here. MAME shows the turning map shifted
// only. Its registers are those of the Mega System 32, and it is turned by them here.
//
// rocknms has two of these boards, which tell each other a byte and share the YMZ280B, with a screen each: the second's lies above the first's, which
// stands upright. They are shown side by side here.

#include "tetrisp2.h"
#include "../ymz280b.h"
#include "msm6295.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 12000000, YMZ_HERTZ = 16934400, OKI_HERTZ = 2000000, OKI_STEP = 44,  // (three of the output's samples to one of the MSM6295's)
	STEPS = 2000,                                        // of the timer in a second: MAME's guess
	COLORS = 0x8000, WIDE = 512, TALL = 256, SPRITES = 0x400, ORDER = 0x20000, SHARE = 0x400000, OKI_BANK = 0x20000,
	BACK_PENS = 0x1000, TURNING_PENS = 0x2000, TEXT_PENS = 0x6000,
};
enum Control { CONTROL, BLANK_ACROSS, ACROSS, BLANK_DOWN = 5, DOWN, TIMER = 12, TIMER_DONE, SOUND_RESET, DONE, CONTROLS };  // the system chip's registers
enum { FAST = 1, TURNED = 2, TIMED = 8 };                // bits of the first
enum Irq { IRQ_FIELD = 1, IRQ_BLANK = 2, IRQ_TIMER = 4 };
enum { BACK_BIT = 1, TURNING_BIT = 2, TEXT_BIT = 4 };    // which maps have a dot somewhere
enum Kind { TETRISP2, NNDMSEAL, ROCKN, ROCKN2, ROCKNMS };
enum {                                                   // rocknms' two screens, side by side: the upper one, and the lower one, which stands upright
	SCREEN_ACROSS = 320, SCREEN_DOWN = 224, BOTH_WIDTH = SCREEN_ACROSS + SCREEN_DOWN, BOTH_HEIGHT = SCREEN_ACROSS,
	UPPER_TOP = (BOTH_HEIGHT - SCREEN_DOWN) / 2,
};

struct Board {
	struct Arc68k cpu;
	struct ArcClock clock, soundClock;
	struct Ymz280b ymz;
	struct Msm6295 oki;
	int64_t okiAt, mixAt;                                // how far the MSM6295 has run, in its clocks, and how far its sound has gone out
	int64_t timerAt;                                     // ticks, or INT64_MAX
	uint16_t ram[0x8000];                                // the sprites, a second room for them, and the work RAM
	uint16_t colors[2 * COLORS];                         // the second word of each pair does nothing
	uint16_t text[0x2000], back[0x2000], more[0x1000], lines[0x8000], turning[0x8000], keeps[0x2000];
	uint8_t order[ORDER];
	uint16_t controls[CONTROLS + 1], textAt[8], backAt[8], turnAt[24];
	uint16_t samplesAt;                                  // the register of the samples' banks
	uint16_t noise;
	uint8_t asks;                                        // interrupts, a bit for each level
	uint8_t odd, late, lower, upper;                     // the last two: the MSM6295's banks
	uint8_t spare[7];
};
struct Sheet {                                           // tiles or sprites, a byte for each dot
	const uint8_t* dots;
	uint32_t count;
};
struct Parts {
	enum Kind kind;
	uint32_t hertz;                                      // the picture's crystal, whose waves are the board's ticks
	unsigned across, down, blankAcross, blankDown;       // the picture's size and its blanks in this frame
	uint8_t number;                                      // of the game, which its program looks for
	struct Sheet text, back, turning, bodies;
	const struct ArcMemory* samples;
	struct Ymz280bRom rom;
	const uint32_t* port[4];                             // at BE0002, BE0004, BE0006 and BE0008
};
static struct Side {
	struct Board state;
	struct Parts parts;
	struct Arc68kBus lines;
	uint32_t shown[COLORS];
} sides[2], *sideNow = sides;                            // rocknms' two boards, and the one that has its turn
static unsigned sideCount = 1;
#define board (sideNow->state)
#define hw (sideNow->parts)
#define bus (sideNow->lines)
#define hues (sideNow->shown)
#define shared (sides[0].state)                          // what has to do with the sound
static struct {
	uint16_t ram[0x2000];                                // the second board has more at 904000
	uint16_t says[2];                                    // what each has told the other
} between;
static struct ArcStream stream;
static uint16_t bodies[TALL][WIDE], maps[TALL][WIDE];    // sprites: their priority, color and dot
static uint8_t has[TALL][WIDE];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

// --- The picture ---

static uint32_t five(unsigned level) {
	level &= 31;
	return level << 3 | level >> 2;
}

static void hueSet(unsigned color) {
	unsigned const word = board.colors[2 * color];
	hues[color] = five(word >> 1) << 16 | five(word >> 6) << 8 | five(word >> 11);
}

static inline uint32_t within(const struct Sheet* t, uint32_t number) {
	return number < t->count ? number : number % t->count;
}

// A line of the picture from a row of tiles, that begins with the row's dot 'at'. columns and size: powers of two; line: which of the tiles' own
static void rowDraw(const struct Sheet* t, const uint16_t* row, unsigned size, unsigned columns, unsigned line, unsigned at, unsigned y, uint16_t pens,
		uint8_t bit) {
	for (unsigned x = 0; x < hw.across;) {
		unsigned const now = x + at, first = now & (size - 1);
		const uint16_t* const tile = row + 2 * (now / size & (columns - 1));
		const uint8_t* const from = t->dots + within(t, tile[0]) * size * size + line * size;
		uint16_t const color = (uint16_t) (pens + (tile[1] & 15) * 256);
		for (unsigned i = first; i < size && x < hw.across;) {
			if (i & 7 || x + 8 > hw.across) {
				if (from[i]) {
					maps[y][x] = (uint16_t) (color + from[i]), has[y][x] |= bit;
				}
				i++, x++;
				continue;
			}
			uint64_t eight;
			memcpy(&eight, from + i, sizeof(eight));
			if (eight) {
				Dots const dots = dotsBytes(eight), seen = (Dots) (dots != 0);
				dotsStore(&maps[y][x], dotsPick(seen, dots + color, dotsLoad(&maps[y][x])));
				dotsMark(&has[y][x], seen & bit);
			}
			i += 8, x += 8;
		}
	}
}

static void mapDraw(const struct Sheet* t, const uint16_t* ram, unsigned size, unsigned columns, unsigned rows, unsigned scrollX, unsigned scrollY,
		uint16_t pens, uint8_t bit) {
	for (unsigned y = 0; y < hw.down; y++) {
		unsigned const down = y + scrollY;
		rowDraw(t, ram + 2 * ((down / size & (rows - 1)) * columns), size, columns, down & (size - 1), scrollX, y, pens, bit);
	}
}

static uint32_t wide(const uint16_t* low, unsigned bits) {  // a number of 17 or 18 bits in two registers
	uint32_t const value = low[0] | (uint32_t) (low[1] & ((1u << (bits - 16)) - 1)) << 16;
	return value >> (bits - 1) & 1 ? value | ~UINT32_C(0) << bits : value;
}

static void turningDraw(bool turned) {
	const uint16_t* const r = board.turnAt;
	if (arcMameLike) {
		mapDraw(&hw.turning, board.turning, 16, 128, 128, r[0] - (turned ? 0x53Fu : 0x400u), r[2] - (turned ? 0x4DFu : 0x400u), TURNING_PENS, TURNING_BIT);
		return;
	}
	uint32_t const x0 = (wide(r, 18) + r[12] + (r[14] & 1) * 0x400) << 16, y0 = (wide(r + 2, 18) + r[13] + (r[15] & 1) * 0x400) << 16;
	bool const lines = r[23] & 1;                        // each line has its own place and direction
	for (unsigned row = 0; row < hw.down; row++) {
		// (This map isn't turned with the others: the program begins it at the other corner and goes the other way. The whole picture is turned later.)
		unsigned const y = turned ? hw.down - 1 - row : row;
		const uint16_t* const own = board.lines + 8 * y;
		uint32_t u = x0, v = y0, du, dv;
		if (lines) {
			u += wide(own, 18) << 16, v += wide(own + 2, 18) << 16, du = wide(own + 4, 17) << 8, dv = wide(own + 6, 17) << 8;
		} else {
			du = wide(r + 4, 17) << 8, dv = wide(r + 6, 17) << 8;
			u += y * (wide(r + 10, 17) << 8), v += y * (wide(r + 8, 17) << 8);
		}
		if (turned) {
			u += (hw.across - 1) * du, v += (hw.across - 1) * dv, du = 0 - du, dv = 0 - dv;
		}
		if (du == 0x10000 && !dv) {                  // neither turned nor zoomed
			rowDraw(&hw.turning, board.turning + 2 * ((v >> 20 & 127) * 128), 16, 128, v >> 16 & 15, u >> 16, row, TURNING_PENS, TURNING_BIT);
			continue;
		}
		for (unsigned x = 0; x < hw.across; x++, u += du, v += dv) {
			const uint16_t* const tile = board.turning + 2 * ((v >> 20 & 127) * 128 + (u >> 20 & 127));
			uint8_t const dot = hw.turning.dots[within(&hw.turning, tile[0]) * 256 + (v >> 12 & 0xF0) + (u >> 16 & 15)];
			if (dot) {
				maps[row][x] = (uint16_t) (TURNING_PENS + (tile[1] & 15) * 256 + dot), has[row][x] |= TURNING_BIT;
			}
		}
	}
}

static void bodyDraw(const uint16_t* s) {
	if (!(s[0] & 4)) {
		return;
	}
	// A sheet is stored in blocks of 8 by 8 dots. A sprite ends where its sheet does.
	const uint8_t* const sheet = hw.bodies.dots + (size_t) within(&hw.bodies, s[2] & 0xFFF) * 0x10000;
	uint32_t const color = (uint32_t) (s[2] >> 12) << 8 | (uint32_t) (s[0] & 0xF0) << 8;
	int const left = s[1] & 0xFF, top = s[1] >> 8, x0 = (s[5] & 0x3FF) - (s[5] & 0x400), y0 = (s[4] & 0x1FF) - (s[4] & 0x200);
	int width = (s[3] & 0xFF) + 1, height = (s[3] >> 8) + 1;
	width = width > 0x100 - left ? 0x100 - left : width, height = height > 0x100 - top ? 0x100 - top : height;
	for (int j = y0 < 0 ? -y0 : 0; j < height && y0 + j < (int) hw.down; j++) {
		int const row = top + (s[0] & 2 ? height - 1 - j : j);
		const uint8_t* const from = sheet + (row >> 3) * 0x800 + (row & 7) * 8;
		uint16_t* const out = bodies[y0 + j];
		for (int i = x0 < 0 ? -x0 : 0; i < width && x0 + i < (int) hw.across; i++) {
			int const column = left + (s[0] & 1 ? width - 1 - i : i);
			if ((column & 7) == (s[0] & 1 ? 7 : 0) && i + 8 <= width && x0 + i + 8 <= (int) hw.across) {
				uint64_t eight;
				memcpy(&eight, from + (column >> 3) * 64, sizeof(eight));
				if (eight) {
					Dots const dots = dotsBytes(s[0] & 1 ? __builtin_bswap64(eight) : eight), there = dotsLoad(out + x0 + i);
					dotsStore(out + x0 + i, dotsPick((Dots) (dots != 0) & (Dots) ((there & 0xFF) == 0), dots | (uint16_t) color, there));
				}
				i += 7;
				continue;
			}
			uint8_t const dot = from[(column >> 3) * 64 + (column & 7)];
			if (dot && !(out[x0 + i] & 0xFF)) {          // (the first of the list is on top)
				out[x0 + i] = (uint16_t) (color | dot);
			}
		}
	}
}

static uint8_t ordered(unsigned at) {
	return board.order[at >> 1];
}

static void mapsDraw(bool turned) {
	unsigned text = 0, back = 0, turning = 0;            // which comes when
	*(ordered(0x2B00) == 0x34 ? &text : &turning) += 1;
	*(ordered(0x2E00) == 0x34 ? &text : &back) += 1;
	*(ordered(0x3A00) == 0x0C ? &back : &turning) += 1;
	const uint16_t *const t = board.textAt, *const b = board.backAt;
	bool const strip = hw.kind >= ROCKN;  // of 256 by 16 tiles instead of 64 by 64
	for (unsigned place = 0; place < 3; place++) {
		if (turning == place) {
			turningDraw(turned);
		} else if (back == place && hw.kind == ROCKNMS) {
			bool const second = sideNow != sides;
			mapDraw(&hw.back, board.back, 16, second ? 32 : 256, second ? 256 : 16, b[2], b[5], BACK_PENS, BACK_BIT);
		} else if (back == place) {
			mapDraw(&hw.back, board.back, 16, strip ? 256 : 64, strip ? 16 : 64, b[0] + b[2] + (hw.kind == NNDMSEAL ? 0x18u : 0x14u), b[3] + b[5],
				BACK_PENS, BACK_BIT);
		} else if (text == place) {
			mapDraw(&hw.text, board.text, 8, 64, 64, t[2], t[5], TEXT_PENS, TEXT_BIT);
		}
	}
}

static void behindSet(const uint8_t* order, uint8_t* behind) {                 // for each priority of the sprites: the sets of maps that lie before them, a bit each
	static const uint16_t places[8] = { 0x1500, 0x1400, 0x1100, 0x1000, 0x0500, 0x0400, 0x0100, 0x0000 };
	for (unsigned priority = 0; priority < 16; priority++) {
		behind[priority] = 0;
		for (unsigned i = 0; i < 8; i++) {
			behind[priority] |= (uint8_t) (order[(priority << 4 | 0x0A00 | places[i]) >> 1] & 0x38 ? 1u << i : 0);
		}
	}
}

static void sideShow(void) {
	uint8_t behind[16];
	bool const turned = board.controls[CONTROL] & TURNED;
	bool const mirrored = turned != (hw.kind == NNDMSEAL);  // (its screen is seen in a mirror)
	for (unsigned y = 0; y < hw.down; y++) {
		memset(bodies[y], 0, hw.across * 2u), memset(maps[y], 0, hw.across * 2u), memset(has[y], 0, hw.across);
	}
	mapsDraw(turned);
	for (unsigned i = 0; i + 1 < SPRITES; i++) {
		bodyDraw(board.ram + 8 * i);
	}
	behindSet(arcMameLike ? shared.order : board.order, behind);  // (MAME has the first board's for both)
	for (unsigned y = 0; y < hw.down; y++) {
		uint32_t* const out = arcPicture + (turned ? hw.down - 1 - y : y) * (unsigned) arcOutput.width;
		for (unsigned x = 0; x < hw.across; x++) {
			if (!(x & 7) && x + 8 <= hw.across) {        // eight dots without a sprite, as most are
				uint64_t eight[2];
				memcpy(eight, &bodies[y][x], sizeof(eight));
				if (!(eight[0] | eight[1])) {
					uint32_t* const to = out + (mirrored ? hw.across - 8 - x : x);
					for (unsigned i = 0; i < 8; i++) {
						to[mirrored ? 7 - i : i] = hues[maps[y][x + i]];
					}
					x += 7;
					continue;
				}
			}
			unsigned const body = bodies[y][x];
			bool const seen = body & 0xFF && !(behind[body >> 12] >> has[y][x] & 1);
			out[mirrored ? hw.across - 1 - x : x] = hues[seen ? body & 0xFFF : maps[y][x]];
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	} else if (sideCount == 1) {
		sideShow();
		return;
	}
	static uint32_t screens[2][SCREEN_DOWN][SCREEN_ACROSS];
	int const width = arcOutput.width;
	for (unsigned n = 0; n < 2; n++) {
		sideNow = &sides[n];
		arcOutput.width = SCREEN_ACROSS;
		hw.across = SCREEN_ACROSS, hw.down = SCREEN_DOWN;
		sideShow();
		memcpy(screens[n], arcPicture, sizeof(screens[n]));
	}
	sideNow = sides, arcOutput.width = width;
	if (arcMameLike) {                                   // (which compares one screen: the second board's is there now)
		return;
	}
	memset(arcPicture, 0, sizeof(uint32_t) * BOTH_WIDTH * BOTH_HEIGHT);
	for (unsigned y = 0; y < SCREEN_DOWN; y++) {
		memcpy(arcPicture + (UPPER_TOP + y) * BOTH_WIDTH, screens[1][y], sizeof(screens[1][y]));
	}
	for (unsigned y = 0; y < SCREEN_ACROSS; y++) {
		uint32_t* const to = arcPicture + y * BOTH_WIDTH + SCREEN_ACROSS;
		for (unsigned x = 0; x < SCREEN_DOWN; x++) {
			to[x] = screens[0][x][SCREEN_ACROSS - 1 - y];
		}
	}
}

// --- Sound ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {  // the upper half has a second bank within the lower one's
	uint32_t const place = at < OKI_BANK ? board.lower * 4u * OKI_BANK + at : (board.lower * 4u + board.upper) * OKI_BANK + (at & (OKI_BANK - 1));
	return place < m->size ? m->data[place] : 0;
}
#define MSM6295_NAME(x) tetrisp2Oki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&shared.soundClock, ticks);
	if (hw.kind != NNDMSEAL) {
		ymz280bTo(&shared.ymz, &hw.rom, until, &stream);
		return;
	}
	int64_t const each = tetrisp2OkiDivider(&board.oki);
	for (; board.okiAt + each <= until; board.okiAt += each) {
		int32_t loud = 0;
		if (!tetrisp2OkiRun(hw.samples, &board.oki, &loud, 1)) {
			loud = 0;
		}
		arcStreamAdd(&stream, loud, loud);
	}
}

static void banksSet(void) {                             // what the later three of the YMZ280B's four times 4 MiB are
	static const uint8_t places[9][3] = {
		{ 0, 1, 2 }, { 3, 4, 5 }, { 6, 7, 8 }, { 9, 10, 11 }, { 12, 13, 14 }, { 15, 16, 17 }, { 18, 19, 20 }, { 0, 0, 0 }, { 0, 5, 14 },
	};
	unsigned const bank = shared.samplesAt >> 2;
	if (hw.kind < ROCKN) {
		return;
	}
	for (unsigned i = 0; i < 3; i++) {
		unsigned const place = hw.kind != ROCKN2 ? (bank & 7) * 3 + i : places[(bank & 15) < 9 ? bank & 15 : 0][i];
		shared.ymz.shares[i + 1] = (place + 1) * SHARE;
	}
}

static uint8_t soundRead(unsigned port) {
	soundTo(nowTicks());
	return hw.kind == NNDMSEAL ? tetrisp2OkiRead(&board.oki) : ymz280bRead(&shared.ymz, &hw.rom, port);
}

static void soundWrite(unsigned port, uint8_t data) {
	soundTo(nowTicks());
	if (hw.kind == NNDMSEAL) {
		tetrisp2OkiWrite(hw.samples, &board.oki, data);
	} else {
		ymz280bWrite(&shared.ymz, &hw.rom, port, data);
	}
}

static void bankWrite(uint8_t data) {                    // nndmseal's
	soundTo(nowTicks());
	*(data & 4 ? &board.lower : &board.upper) = data & 3;
}

// --- The system chip ---

static void ask(enum Irq level, bool line) {
	board.asks = (uint8_t) (line ? board.asks | 1u << level : board.asks & ~(1u << level));
	arc68kIrq(&board.cpu, board.asks & 1 << IRQ_TIMER ? IRQ_TIMER : board.asks & 1 << IRQ_BLANK ? IRQ_BLANK : board.asks & 1 << IRQ_FIELD ? IRQ_FIELD : 0);
}

static unsigned sizeOf(enum Control which) {             // the registers have what is to be counted up from
	return 0x1000 - (board.controls[which] & 0xFFF);
}

static int64_t timerTicks(void) {
	return (int64_t) ((uint64_t) sizeOf(TIMER) * hw.hertz / STEPS);
}

static void controlWrite(enum Control which, uint16_t data, uint16_t mask) {
	put(&board.controls[which], data, mask);
	switch (which) {
	case CONTROL: case TIMER:
		if (board.controls[CONTROL] & TIMED) {
			board.timerAt = (int64_t) nowTicks() + timerTicks();
		} else {
			board.timerAt = INT64_MAX;
			ask(IRQ_TIMER, false);
		}
		arc68kStop();
		break;
	case TIMER_DONE: ask(IRQ_TIMER, false); break;
	case DONE: ask(IRQ_BLANK, false), ask(IRQ_FIELD, false); break;
	default: break;                                      // (the picture's size is taken over with the next one)
	}
}

static uint32_t lineTicks(void) {
	return (hw.across + hw.blankAcross) * (board.controls[CONTROL] & FAST ? 6 : 8);
}

static void sizeSet(void) {                              // what the program has asked for, if it is a picture
	hw.across = sizeOf(ACROSS), hw.down = sizeOf(DOWN), hw.blankAcross = sizeOf(BLANK_ACROSS), hw.blankDown = sizeOf(BLANK_DOWN);
	bool const fits = hw.across >= 64 && hw.across <= WIDE && hw.down >= 64 && hw.down <= TALL;
	if (!fits || hw.blankAcross > 512 || hw.blankDown > 256) {
		hw.across = 320, hw.down = 224, hw.blankAcross = 64, hw.blankDown = 39;
	}
	arcOutput.width = (int) hw.across, arcOutput.height = (int) hw.down;
	arcOutput.frameRate = (double) hw.hertz / lineTicks() / (hw.down + hw.blankDown);
	if (sideCount > 1) {
		arcOutput.width = arcMameLike ? SCREEN_ACROSS : BOTH_WIDTH, arcOutput.height = arcMameLike ? SCREEN_DOWN : BOTH_HEIGHT;
		arcOutput.aspect = arcMameLike ? 4.0 / 3.0 : (double) BOTH_WIDTH / BOTH_HEIGHT;
	}
}

// --- The 68000's bus ---

static unsigned noisy(void) {                            // two bits that are never both 0: the program waits until it has seen them change
	board.noise = (uint16_t) (board.noise >> 1 ^ (board.noise & 1 ? 0xB400 : 0));
	return (board.noise & 3) | 1u << (board.noise >> 2 & 1);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address >> 16) {
	case 0x20: case 0x21: case 0x22: case 0x23: return (uint16_t) (0xFF00 | board.order[address >> 1 & (ORDER - 1)]);
	case 0x80: return address < 0x800004 && hw.kind <= NNDMSEAL ? soundRead(address >> 1 & 1) : 0;
	case 0x90: {                                         // (the RAM's upper half is read at the lower, and the other way round)
		uint16_t const word = board.keeps[address >> 1 & 0x1FFF];
		return (uint16_t) (word >> 8 | word << 8);
	}
	case 0xA3: return 0xFFFF;                            // where the volume is set
	case 0xA4:
		if (address < 0xA40004) {
			return soundRead(address >> 1 & 1);
		}
		return address >> 1 == 0xA44000 >> 1 ? (uint16_t) ((shared.samplesAt & 0xF0FF) | hw.number << 8) : 0;
	case 0xBE:
		if ((address & 0xFFFE) == 4 && hw.kind == TETRISP2) {
			return (uint16_t) ((*hw.port[1] & 0xFCFF) | noisy() << 8);
		}
		if ((address & 0xFFFE) == 2 && hw.kind == ROCKNMS) {
			return sideNow == sides ? (uint16_t) (*hw.port[0] | (between.says[1] & 3)) : between.says[0];
		}
		return (address & 0xFFFE) >= 2 && (address & 0xFFFE) <= 8 && hw.port[(address >> 1 & 7) - 1] ? (uint16_t) *hw.port[(address >> 1 & 7) - 1] : 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const text = hw.kind >= ROCKN2 ? 0x800000 : 0x400000;
	unsigned const at = address >> 1 & 0x7FFF;
	if (address >= text && address < text + 0x4000) {
		// (A byte for the upper half goes to the lower, and the upper is cleared: so the later sets of this family write their letters.)
		put(&board.text[at & 0x1FFF], mask == 0xFF00 ? data >> 8 : data, mask == 0xFF00 ? 0xFFFF : mask);
		return;
	}
	switch (address >> 16) {
	case 0x20: case 0x21: case 0x22: case 0x23: board.order[address >> 1 & (ORDER - 1)] = (uint8_t) (mask & 0xFF ? data : data >> 8); break;
	case 0x30: case 0x31:
		put(&board.colors[address >> 1 & (2 * COLORS - 1)], data, mask);
		hueSet(address >> 2 & (COLORS - 1));
		break;
	case 0x80:
		if (address < 0x800004 && mask & 0xFF && hw.kind <= NNDMSEAL) {
			soundWrite(address >> 1 & 1, (uint8_t) data);
		}
		break;
	case 0xA4:
		if (address < 0xA40004 && mask & 0xFF) {
			soundWrite(address >> 1 & 1, (uint8_t) data);
		} else if (address >> 1 == 0xA44000 >> 1) {
			soundTo(nowTicks());
			put(&shared.samplesAt, data, mask);
			banksSet();
		}
		break;
	case 0xA0: case 0xB0: case 0xBE:                     // (the first board has a coin counter at B0)
		if (hw.kind == ROCKNMS && mask & 0xFF) {
			bool const second = sideNow != sides;
			if (address >> 16 == 0xBE ? second && at == 1 : at == 0 && second == (address >> 16 == 0xB0)) {
				between.says[second] = data ^ 0xFFFF;
			}
		}
		break;
	case 0xB4:
		if (at < 6) {
			put(&board.textAt[at], data, mask);
		} else if (at >= 8 && at < 14) {
			put(&board.backAt[at - 8], data, mask);
		}
		break;
	case 0xB6:
		if (at < 24) {
			put(&board.turnAt[at], data, mask);
		}
		break;
	case 0xB8:
		if (at == 0 && mask & 0xFF && hw.kind == NNDMSEAL) {
			bankWrite((uint8_t) data);
		}
		break;
	case 0xBA:
		if (at < CONTROLS) {
			controlWrite((enum Control) at, data, mask);
		}
		break;
	default: break;                                      // (coin counters and lamps)
	}
}

// --- Loading ---

static bool sheet(struct Sheet* t, const char* tag, uint32_t each) {
	const struct ArcMemory* const m = arcMemory(tag);
	if (!m || m->size < each) {
		return false;
	}
	t->dots = m->data, t->count = (uint32_t) (m->size / each);
	return true;
}

static void busSet(const struct ArcMemory* program) {
	uint32_t const map = hw.kind >= ROCKN2 ? 0x800000 : 0x400000;
	bool const plain = hw.kind >= ROCKN;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, (uint32_t) program->size - 1, program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x10FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x300000, 0x31FFFF, board.colors, NULL);
	arc68kMap(&bus, map, map + 0x3FFF, board.text, NULL);
	arc68kMap(&bus, map + 0x4000, map + 0x7FFF, board.back, board.back);
	arc68kMap(&bus, map + 0x8000, map + 0x9FFF, board.more, board.more);
	arc68kMap(&bus, 0x500000, 0x50FFFF, board.lines, board.lines);
	arc68kMap(&bus, 0x600000, 0x60FFFF, board.turning, board.turning);
	if (!plain) {
		arc68kMap(&bus, 0x650000, 0x651FFF, board.turning, board.turning);
	}
	arc68kMap(&bus, 0x900000, 0x903FFF, plain ? board.keeps : NULL, board.keeps);
	if (sideNow != sides) {
		arc68kMap(&bus, 0x904000, 0x907FFF, between.ram, between.ram);
	}
	if (hw.kind == TETRISP2) {
		arc68kMap(&bus, 0x904000, 0x907FFF, NULL, board.keeps);
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, shared.soundClock.hertz = hw.kind == NNDMSEAL ? OKI_HERTZ : YMZ_HERTZ;
	board.clock.base = shared.soundClock.base = hw.hertz;
	board.clock.rest %= hw.hertz, shared.soundClock.rest %= hw.hertz;
}

static void sideLoaded(void) {
	clocksSet();
	sizeSet();
	arc68kLoaded(&board.cpu);
	ymz280bLoaded(&shared.ymz);
	banksSet();
	tetrisp2OkiLoaded(&board.oki);
	arcStreamLoaded(&stream);
	board.okiAt = board.okiAt <= 0 && board.okiAt > -165 ? board.okiAt : 0;
	board.mixAt = board.mixAt <= 0 && board.mixAt > -OKI_STEP ? board.mixAt : 0;
	board.timerAt = board.timerAt < 0 ? 0 : board.timerAt;
	board.noise = board.noise ? board.noise : 1;
	board.odd &= 1, board.late &= 1, board.lower &= 3, board.upper &= 3;
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < sideCount; n++) {
		sideNow = &sides[n];
		sideLoaded();
	}
	sideNow = sides;
}

static bool sideLoad(char* problem, size_t size) {
	bool const second = sideNow != sides;
	static const char* const names[] = { [TETRISP2] = "tetrisp2", [NNDMSEAL] = "nndmseal", [ROCKN] = "rockn", [ROCKN2] = "rockn2", [ROCKNMS] = "rocknms" };
	static const char* const ports[4] = { "PLAYERS", "SYSTEM", NULL, "DSW" };
	static const char* const sealPorts[4] = { "BUTTONS", "COINS", "PRINT", "DSW" };
	const char* const machine = arcGame.set->machine;
	unsigned kind = 0;
	while (kind <= ROCKNMS && strcmp(names[kind], machine)) {
		kind++;
	}
	if (kind > ROCKNMS) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	memset(&hw, 0, sizeof(hw));
	hw.kind = (enum Kind) kind, hw.hertz = kind == NNDMSEAL ? 42954545 : 48000000;
	const char* const init = arcGame.set->init ? arcGame.set->init : "";
	hw.number = !strcmp(init, "rockn") ? 1 : !strcmp(init, "rockn2") ? 2 : !strcmp(init, "rockn3") ? 4 : !strcmp(init, "rocknms") ? 3 : 0;
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory(second ? "sub" : "maincpu");
	hw.samples = arcMemory(kind == NNDMSEAL ? "oki" : "ymz");
	if (!program || program->size < 0x80000 || !hw.samples || !sheet(&hw.text, second ? "sub_tiles_fg" : "tiles_fg", 64) || !sheet(&hw.back, second ? "sub_tiles_bg" : "tiles_bg", 256)
			|| !sheet(&hw.turning, second ? "sub_tiles_rot" : "tiles_rot", 256) || !sheet(&hw.bodies, second ? "sub_sprite" : "sprite", 0x10000)) {
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.rom = (struct Ymz280bRom) { hw.samples->data, (uint32_t) hw.samples->size, NULL };
	for (unsigned i = 0; i < 4; i++) {
		const char* const tag = kind == NNDMSEAL ? sealPorts[i] : ports[i];
		hw.port[i] = tag && !second ? arcPort(tag) : NULL;
	}
	busSet(program);
	sizeSet();
	return true;
}

static bool load(char* problem, size_t size) {
	unsigned const kind = !strcmp(arcGame.set->machine, "nndmseal") ? NNDMSEAL : !strcmp(arcGame.set->machine, "rockn2") || !strcmp(arcGame.set->machine, "rocknms") ? ROCKN2 : TETRISP2;
	sideCount = !strcmp(arcGame.set->machine, "rocknms") ? 2 : 1;
	for (unsigned n = 0; n < sideCount; n++) {
		sideNow = &sides[n];
		if (!sideLoad(problem, size)) {
			sideNow = sides;
			return false;
		}
	}
	sideNow = sides;
	arcOutput.aspect = 4.0 / 3.0;
	sizeSet();
	arcOutput.soundRate = kind == NNDMSEAL ? (double) OKI_HERTZ / OKI_STEP : (double) YMZ_HERTZ / YMZ280B_SAMPLE;
	memset(board.keeps, 0, sizeof(board.keeps));
	arcKept = (struct ArcKept) { (uint8_t*) board.keeps, sizeof(board.keeps) };
	arcWork = (struct ArcWork) { ARC_BIG((board.ram + 0x4000)), 0x8000, 0x108000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x300000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.text, sizeof(board.text), kind == ROCKN2 ? 0x800000 : 0x400000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.back, sizeof(board.back), kind == ROCKN2 ? 0x804000 : 0x404000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.turning, sizeof(board.turning), 0x600000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.ram, SPRITES * 16, 0x100000 };
	if (sideCount > 1) {
		arcStatePart(&sides[1].state, sizeof(sides[1].state), NULL);
		arcStatePart(&between, sizeof(between), NULL);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&stream);
	return true;
}

static void unload(void) {
}

static void sidePower(void) {
	uint16_t keeps[sizeof(board.keeps) / 2] = { 0 };
	if (sideNow == sides) {
		memcpy(keeps, board.keeps, sizeof(keeps));
	}
	memset(&board, 0, sizeof(board));
	memcpy(board.keeps, keeps, sizeof(keeps));
	board.controls[BLANK_ACROSS] = 0x1000 - 64, board.controls[ACROSS] = 0x1000 - 320;
	board.controls[BLANK_DOWN] = 0x1000 - 39, board.controls[DOWN] = 0x1000 - 224, board.controls[TIMER] = 0xFFF;
	board.timerAt = INT64_MAX, board.noise = 1, board.late = arcMameLike;
	clocksSet();
	sizeSet();
	arc68kPower(&board.cpu, &bus);
	ymz280bPower(&shared.ymz);
	banksSet();
	tetrisp2OkiPower(&board.oki, true);
	if (hw.kind == NNDMSEAL) {
		arcStreamSet(&stream, (double) OKI_HERTZ / tetrisp2OkiDivider(&board.oki), arcOutput.soundRate, 16);
	} else {
		arcStreamSet(&stream, arcOutput.soundRate, arcOutput.soundRate, YMZ280B_GAIN);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

static void power(void) {
	memset(&between, 0, sizeof(between));
	for (unsigned n = 0; n < sideCount; n++) {
		sideNow = &sides[n];
		sidePower();
	}
	sideNow = sides;
}

// --- Running ---

static void runTo(uint64_t ticks) {
	for (;;) {
		int64_t const at = board.timerAt, until = arcCycles(&board.clock, at < (int64_t) ticks ? (uint64_t) at : ticks);
		if (board.cpu.clock < until) {
			arc68kRun(&board.cpu, &bus, until);          // (a write that sets the timer ends the run)
		} else if (at <= (int64_t) ticks) {
			ask(IRQ_TIMER, true);
			board.timerAt += timerTicks();
		} else {
			break;
		}
	}
}

static void soundOut(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	soundTo(length);
	unsigned n = stream.count - 1;
	if (hw.kind == NNDMSEAL) {
		n = (unsigned) ((arcCycles(&shared.soundClock, length) - board.mixAt) / OKI_STEP);
		board.mixAt += (int64_t) n * OKI_STEP;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&stream, sums, n);
	arcSoundFinish(sums, n);
}

static void frameTo(uint64_t from, uint64_t to) {        // a part of a frame
	uint64_t const blank = (uint64_t) lineTicks() * hw.blankDown;
	if (from == 0 && !board.late) {
		ask(IRQ_BLANK, true);
	}
	if (from <= blank && blank < to) {
		runTo(blank);
		if (board.odd && !board.late) {                  // (with every second picture; why isn't known)
			ask(IRQ_FIELD, true);
		}
	}
	runTo(to);
}

static void frame(void) {                                // from one blank's start to the next one's
	for (unsigned n = sideCount; n--;) {                 // (the first's size is what counts, so it is the last)
		sideNow = &sides[n];
		clocksSet();
		sizeSet();
	}
	uint32_t const line = lineTicks(), length = line * (hw.blankDown + hw.down);
	uint32_t const step = sideCount > 1 ? line : length;
	for (uint32_t at = 0; at < length; at += step) {
		for (unsigned n = 0; n < sideCount; n++) {
			sideNow = &sides[n];
			frameTo(at, at + step);
		}
	}
	sideNow = sides;
	show();
	soundOut(length);
	int64_t const passed = arcClockFrame(&shared.soundClock, length);
	if (hw.kind == NNDMSEAL) {
		board.okiAt -= passed, board.mixAt -= passed;
	} else {
		ymz280bFrame(&shared.ymz, passed);
	}
	for (unsigned n = 0; n < sideCount; n++) {
		sideNow = &sides[n];
		board.odd ^= 1, board.late = 0;
		arc68kFrame(&board.cpu, arcClockFrame(&board.clock, length));
		if (board.timerAt != INT64_MAX) {
			board.timerAt -= length;
		}
	}
	sideNow = sides;
}

static void mode(void) {
}

const struct ArcBoard tetrisp2Board = { "Jaleco's 68000 boards with the Mega System 32's picture", load, unload, power, frame, mode };
