/* Copyright (c) Luca Elia, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs011.cpp, igs011_video.cpp and igs012.cpp (BSD-3-Clause). */

// IGS's boards of 1995 and 1996 around the 011, a chip that draws rectangles of its ROM into layers as large as the screen: a 68000 at 7.33 MHz whose RAM
// has a battery, and an MSM6295 with a YM3812, or an ICS2115.
//
// The programs are ciphered and full of checks. The 011, the 012 and something else on the board hold a small number each, which writes to certain
// addresses in the ROM's range change; what comes of it is read back in that range too. As these words only change with such a write, they are put into the
// program's memory then, and the 68000 reads all of it at full speed.

#include "igs011.h"
#include "../ics2115.h"
#include "../ym3812.h"

#include "msm6295.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Samples {
	const uint8_t* rom;
	uint32_t size;
};
#define MSM6295_NAME(x) igsOki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) ((a) < (m)->size ? (m)->rom[a] : 0)
#include "msm6295.inc"

enum {
	CRYSTAL = 22000000, TICKS_SECOND = 3 * CRYSTAL, FRAMES = 60, TICKS_FRAME = TICKS_SECOND / FRAMES,  // (nobody has measured the picture's rate)
	TIMER_EACH = TICKS_FRAME / 4, TICKS_CPU = 9, OKI_HERTZ = 1047619, OKI_TICKS = 63, OPL_HERTZ = 3579545, ICS_HERTZ = 33868800,
	SOUND_RATE = 48000, SAMPLES = SOUND_RATE / FRAMES,
	WIDE = 512, HIGH = 240, ROWS = 256, LAYERS = 4, LAYER_SIZE = WIDE * ROWS, ROM_SIZE = 0x80000, DRAWING_TURNED = 0x400000, COLORS = 0x800,
	WORK_WORDS = 0x2000, PRIORITY_WORDS = 0x800, SOUND_LEVEL = 3, TIMER_LEVEL = 5, BLANK_LEVEL = 6, NO_ADDRESS = 0x10000,
};
enum Blit { BLIT_X, BLIT_Y, BLIT_WIDE, BLIT_HIGH, BLIT_FROM_LOW, BLIT_FROM_HIGH, BLIT_FLAGS, BLIT_PEN, BLIT_DEPTH, BLIT_REGISTERS };
enum { FLAG_LAYER = 0x07, FLAG_HOLES = 0x08, FLAG_CLEAR = 0x10, FLAG_FLIP_X = 0x20, FLAG_FLIP_Y = 0x40, FLAG_GO = 0x400, DEPTH_OFF = 0x10 };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock, oplClock, icsClock;
	struct Msm6295 oki;
	struct Ym3812 opl;
	struct Ics2115 ics;
	int64_t okiAt;
	uint8_t layers[LAYERS][LAYER_SIZE];
	uint16_t priorities[PRIORITY_WORDS];   // for each of eight choices, which layer is seen where a set of them has holes
	uint8_t colors[2][COLORS];             // their low bytes, their high bytes
	uint16_t blit[BLIT_REGISTERS];
	uint16_t choice, dipsWanted, ioReg;
	uint8_t penHigh;
	uint8_t asks, late, running;
	// The checks
	uint32_t place11;                      // where in the program the 011's are, by what was written; NO_ADDRESS: nowhere
	uint8_t value11, swapped11, value12, swapped12, mode12, value;
	uint16_t hash;                         // the 003's
	uint8_t hashLast[2], hashMix;
	uint8_t spare;
	uint16_t ball[2];                      // the trackball's place, a frame ago and now
	uint8_t ballLast[2], spare2[2];
} board;
static uint16_t work[WORK_WORDS];          // (has a battery, so is apart)
static struct {
	uint16_t* program;
	uint16_t original[ROM_SIZE / 2];       // the program without the chips' words
	const uint8_t *drawing, *drawingHigh;  // the fifth bit of each dot, on some
	uint32_t drawingMask, drawingHighMask;
	struct Samples samples;
	struct Ics2115Rom icsRom;
	const uint32_t *in[3], *dips[4], *coins, *ball[2], *turned;
	bool has12, bowling, hongKong, v21, v40k;
} hw;
static struct Arc68kBus bus;
static struct ArcStream oki, opl, ics;
static int64_t icsSeen;                    // while the 68000 runs: when the 2115 is looked at next

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks ? 31 - __builtin_clz(board.asks) : 0);
}

// The bowling boards' ICS2115 interrupts the 68000 itself, and stops when its routine has served the chip: 262.5 times a second for the music's timer.
// (MAME has the line cut and calls the routine 240 times a second instead.)
static bool icsAsks(void) {
	return hw.bowling && !arcMameLike;
}

static void acknowledge(int level) {
	if (level != SOUND_LEVEL || !icsAsks()) {
		board.asks &= (uint8_t) ~(1u << level);
	}
	interrupts();
}

static inline unsigned bit(unsigned value, unsigned n) {
	return value >> n & 1;
}

// --- The checks ---

static uint16_t answer11(void) {
	unsigned const x = board.value11;
	return (uint16_t) (!(bit(x, 1) & bit(x, 2)) << 5 | (bit(x, 0) ^ bit(x, 3)) << 2);
}

static uint16_t answer12(void) {
	unsigned const x = board.value12;
	return (uint16_t) (!(bit(x, 3) | bit(x, 1)) << 1 | (bit(x, 3) ^ bit(x, 0)));
}

static uint16_t answerOther(void) {
	unsigned const x = board.value;
	bool const b0 = bit(x, 0), b1 = bit(x, 1), b2 = bit(x, 2), b3 = bit(x, 3), b4 = bit(x, 4);
	bool yes;
	if (hw.v40k) {
		yes = (!b4 && !b0) || (b3 && !b2 && b1 == b0);
	} else if (hw.v21) {
		yes = !b4 || (!b0 && b2) || (b3 == b1 && !b2);
	} else {
		yes = !b4 || !b0 || !(b3 || b1) || !b2;
	}
	return (uint16_t) (yes << 9);
}

static uint16_t answerBowling(void) {
	unsigned const x = board.value;
	bool const b0 = bit(x, 0), b1 = bit(x, 1), b2 = bit(x, 2), b3 = bit(x, 3), b4 = bit(x, 4);
	bool const yes = hw.hongKong ? (!b4 && !b3) || b2 || b1 || (!b4 && b0) : (!b4 && !b3) || !(b2 && b1) || !(b4 || b0);
	return (uint16_t) (yes << 9);
}

static void wordsPut(uint32_t from, uint32_t to, uint16_t data) {
	for (uint32_t at = from; at < to; at += 2) {
		hw.program[at / 2] = data;
	}
}

static uint32_t place11(void) {
	return (board.place11 << 4 ^ 0x8340) & 0xFFFFF;
}

// The words that the chips lay over the program, as they are now
static void answersPut(void) {
	if (hw.has12) {
		uint16_t const answer = answer12();
		for (uint32_t again = 0; again < 0x20000; again += 0x4000) {
			wordsPut(again + 0x1610, again + 0x1620, answer);
			wordsPut(again + 0x1660, again + 0x1670, answer);
		}
		wordsPut(0xD4C0, 0xD500, answerOther());
	}
	if (board.place11 != NO_ADDRESS && place11() + 8 < ROM_SIZE) {
		hw.program[place11() / 2 + 4] = answer11();
	}
}

static void placeSet(uint16_t data) {
	board.value11 = board.swapped11 = 0;
	if (board.place11 != NO_ADDRESS && place11() + 8 < ROM_SIZE) {
		hw.program[place11() / 2 + 4] = hw.original[place11() / 2 + 4];
	}
	board.place11 = data;
	answersPut();
}

static void check11(unsigned what, uint8_t data) {
	unsigned const x = board.value11;
	if (what == 0 && data == 0x33) {
		board.value11 = board.swapped11;
	} else if (what == 1 && data == 0xFF) {
		board.value11++;
	} else if (what == 2 && data == 0xAA) {
		board.value11--;
	} else if (what == 3 && data == 0x55) {
		board.swapped11 = (uint8_t) (bit(x, 1) << 3 | (bit(x, 2) | bit(x, 3)) << 2 | bit(x, 2) << 1 | (bit(x, 0) & bit(x, 3)));
	}
}

static void check12(unsigned what, uint8_t data) {
	unsigned const x = board.value12;
	uint8_t const mode = board.mode12;
	if (what == 0 && data == (mode ? 0xA5 : 0x55)) {
		board.swapped12 = (uint8_t) (!(bit(x, 3) | bit(x, 1)) << 3 | (bit(x, 2) & bit(x, 1)) << 2 | (bit(x, 3) ^ bit(x, 0)) << 1 | !bit(x, 2));
	} else if ((what == 2 && !mode && data == 0xAA) || (what == 5 && mode && data == 0x5A)) {
		board.value12 = (x - 1) & 0x1F;
	} else if ((what == 2 && mode && data == 0xFA) || (what == 3 && !mode && data == 0xFF)) {
		board.value12 = (x + 1) & 0x1F;
	} else if ((what == 4 && mode && data == 0x22) || (what == 5 && !mode && data == 0x33)) {
		board.value12 = board.swapped12;
	} else if (what == 7 && (data == 0xCC || data == 0xDD)) {
		board.mode12 ^= 1;
	}
}

// The third number: down, mixed, or 0
static void checkOther(unsigned what, bool bowling) {
	unsigned const x = board.value, b0 = bit(x, 0), b1 = bit(x, 1), b2 = bit(x, 2), b3 = bit(x, 3), b4 = bit(x, 4);
	if (what == 0) {
		board.value--;
	} else if (what == 1) {
		board.value = (uint8_t) (bowling ? (b3 ^ b2) << 4 | (b2 ^ b1) << 3 | (b1 ^ b0) << 2 | (b4 ^ b0) << 1 | (b4 ^ b3)
			: (b3 & b0) << 4 | b2 << 3 | (b0 | b1) << 2 | !(b2 ^ b4) << 1 | !(b1 ^ b3));
	} else if (what == 2) {
		board.value = 0;
	}
}

static void programWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (board.place11 != NO_ADDRESS && address >= place11() && address < place11() + 8) {
		if (mask & 0xFF00) {
			check11((address - place11()) / 2, (uint8_t) (data >> 8));
		}
	} else if (hw.has12) {
		for (unsigned low = 0; low < 2; low++) {  // (a word is two bytes to them)
			if (!(mask & (low ? 0x00FF : 0xFF00))) {
				continue;
			}
			uint32_t const at = address & ~0x1C000u;
			if (address < 0x20000 && at >= 0x1600 && at < 0x1680) {
				check12((at - 0x1600) >> 4, (uint8_t) (low ? data : data >> 8));
			} else if (address >= 0xD400 && address < 0xD4C0) {
				checkOther((address - 0xD400) >> 6, false);
			}
		}
	}
	answersPut();
}

// The 003 makes a number of 16 bits of the bits it is given.
static void hashStep(unsigned which, uint16_t data) {
	uint16_t const old = board.hash;
	unsigned const x = board.hashMix, in = bit(data & 0xFF, which);
	uint16_t const turned = (uint16_t) ((old << 1 | old >> 15) ^ 0x2BAD ^ in);
	board.hash = (uint16_t) (hw.hongKong ? turned ^ bit(old, 7) ^ bit(old, 6) ^ bit(old, 5) ^ bit(x, 0) << 3 ^ bit(x, 1) << 8 ^ bit(x, 2) << 10 ^ bit(x, 3) << 14
		: turned ^ bit(old, 10) ^ bit(old, 8) ^ bit(old, 5) ^ bit(x, 0) << 4 ^ bit(x, 1) << 6 ^ bit(x, 2) << 10 ^ bit(x, 3) << 12);
}

static void ioWrite(uint16_t data) {
	uint16_t const reg = board.ioReg;
	if (!hw.bowling) {
		return;  // (a coin counter)
	}
	if (reg == 0x40) {
		board.hashLast[1] = board.hashLast[0];
		board.hashLast[0] = (uint8_t) data;
	} else if (reg == 0x48) {
		uint8_t const a = board.hashLast[0], b = board.hashLast[1];
		board.hashMix = (uint8_t) (((b & 0x0A) != 0x0A) << 3 | ((b & 0x90) != 0x90) << 2 | ((a & 0x06) != 0x06) << 1 | ((a & 0x90) != 0x90));
	} else if (reg == 0x50) {
		board.hash = 0;
	} else if (reg >= 0x80 && reg < 0x88) {
		hashStep(reg & 7, data);
	}
}

static uint16_t ioRead(void) {
	enum { FIRST = 0x20 };
	static const uint8_t name[] = { 0x49, 0x47, 0x53, 0, 0x41, 0x41, 0x7F, 0x41, 0x41, 0, 0x3E, 0x41, 0x49, 0xF9, 0x0A, 0, 0x26, 0x49, 0x49, 0x49, 0x32 };  // ("IGS", and how it is drawn)
	static const uint8_t bits[] = { 5, 2, 9, 7, 10, 13, 12, 15 };
	uint16_t const reg = board.ioReg;
	if (reg < (hw.bowling ? 2 : 3)) {
		return (uint16_t) *hw.in[reg];
	}
	if (reg == 3 && hw.bowling) {
		unsigned data = 0;
		for (unsigned i = 0; i < 8; i++) {
			data = data << 1 | bit(board.hash, bits[i]);
		}
		return (uint16_t) data;
	}
	return reg >= FIRST && reg < FIRST + sizeof(name) ? name[reg - FIRST] : 0;
}

// --- The 011 draws ---

// How many of the four memories are one layer of 256 colors; the others are two of 16.
static int wholeLayers(void) {
	unsigned const few = board.blit[BLIT_DEPTH] & 7;
	return few > LAYERS ? LAYERS : LAYERS - (int) few;
}

static void blitGo(void) {
	const uint16_t* const b = board.blit;
	unsigned const flags = b[BLIT_FLAGS], layer = flags & FLAG_LAYER;
	int const whole = wholeLayers();
	bool const half = (int) layer >= whole, packed = half || (b[BLIT_FROM_HIGH] & 0x80);
	int const memory = half ? whole + ((int) layer - whole) / 2 : (int) layer;
	if (!(flags & FLAG_GO) || memory >= LAYERS) {
		return;
	}
	unsigned const shift = half && (((int) layer - whole) & 1) ? 4 : 0;
	uint8_t const keep = half ? (uint8_t) (0xF0 >> shift) : 0, high = (uint8_t) (board.penHigh << 5);
	uint8_t const hole = packed ? (hw.drawingHigh && (b[BLIT_FROM_HIGH] & 0x80) ? 0x1F : 0x0F) : hw.drawingHigh ? 0x1F : 0xFF;
	uint8_t const pen = (uint8_t) (packed ? b[BLIT_PEN] | 0xF0 : b[BLIT_PEN]);
	uint32_t from = ((uint32_t) (b[BLIT_FROM_HIGH] & 0x7F) << 16 | b[BLIT_FROM_LOW]) << packed;
	int const left = (int) ((b[BLIT_X] & 0x3FF) ^ 0x200) - 0x200, top = (int) ((b[BLIT_Y] & 0x1FF) ^ 0x100) - 0x100;
	int const wide = (b[BLIT_WIDE] & 0x1FF) + 1, tall = (b[BLIT_HIGH] & 0xFF) + 1, right = flags & FLAG_FLIP_X ? -1 : 1, down = flags & FLAG_FLIP_Y ? -1 : 1;
	for (int row = 0; row < tall; row++, from += (uint32_t) wide) {
		int const y = top + row * down;
		if (y < 0 || y >= ROWS) {
			continue;
		}
		uint8_t* const to = board.layers[memory] + y * WIDE;
		for (int i = 0, x = left; i < wide; i++, x += right) {
			if (x < 0 || x >= WIDE) {
				continue;
			}
			uint8_t dot = pen;
			if (!(flags & FLAG_CLEAR)) {
				uint32_t const at = from + (uint32_t) i;
				dot = packed ? hw.drawing[at >> 1 & hw.drawingMask] >> (at & 1) * 4 & 0x0F : hw.drawing[at & hw.drawingMask];
				if (hw.drawingHigh) {
					dot = (uint8_t) ((dot & 0x0F) | bit(hw.drawingHigh[at >> 3 & hw.drawingHighMask], at & 7) << 4);
				}
				if (dot == hole) {
					if (flags & FLAG_HOLES) {
						continue;
					}
					dot = 0xFF;
				} else {
					dot |= high;
				}
			}
			to[x] = half ? (uint8_t) ((to[x] & keep) | (dot & 0x0F) << shift) : dot;
		}
	}
}

static void rowDraw(uint32_t* to, unsigned y, int whole, const uint8_t* top, const uint32_t* pens) {
	const uint8_t* const from[LAYERS] = { board.layers[0] + y * WIDE, board.layers[1] + y * WIDE, board.layers[2] + y * WIDE, board.layers[3] + y * WIDE };
	for (unsigned x = 0; x < WIDE; x++) {
		uint8_t dots[2 * LAYERS] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
		unsigned holes = 0xFF, n = 0;
		for (int i = 0; i < LAYERS; i++) {
			uint8_t const dot = from[i][x];
			if (i < whole) {
				dots[n] = dot;
				holes ^= (unsigned) (dot != 0xFF) << n++;
			} else {
				dots[n] = dot & 0x0F, dots[n + 1] = dot >> 4;
				holes ^= (unsigned) ((dot & 0x0F) != 0x0F) << n | (unsigned) (dot >> 4 != 0x0F) << (n + 1);
				n += 2;
			}
		}
		unsigned const layer = top[holes];
		to[x] = pens[layer << 8 | dots[layer]];
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t pens[COLORS];
	uint8_t top[0x100];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[0][i] | board.colors[1][i] << 8, r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
		pens[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	for (unsigned i = 0; i < 0x100; i++) {
		top[i] = board.priorities[(board.choice & 7) * 0x100 + i] & 7;
	}
	if (board.blit[BLIT_DEPTH] & DEPTH_OFF) {
		for (unsigned i = 0; i < WIDE * HIGH; i++) {
			arcPicture[i] = pens[top[0xFF] << 8 | 0xFF];
		}
		return;
	}
	for (unsigned y = 0; y < HIGH; y++) {
		uint32_t* const to = arcPicture + y * WIDE;
		switch (wholeLayers()) {  // (each with a loop of its own)
		case 0: rowDraw(to, y, 0, top, pens); break;
		case 1: rowDraw(to, y, 1, top, pens); break;
		case 2: rowDraw(to, y, 2, top, pens); break;
		case 3: rowDraw(to, y, 3, top, pens); break;
		default: rowDraw(to, y, 4, top, pens); break;
		}
	}
}

// --- Sound ---

static void okiTo(uint64_t ticks) {
	enum { MOST = 256 };
	int64_t const clock = arcCycles(&board.okiClock, ticks), each = igsOkiDivider(&board.oki);
	int32_t out[MOST];
	while (hw.samples.rom && clock - board.okiAt >= each) {
		int64_t const due = (clock - board.okiAt) / each;
		unsigned const count = due < MOST ? (unsigned) due : MOST;
		if (!igsOkiRun(&hw.samples, &board.oki, out, count)) {
			memset(out, 0, count * sizeof(out[0]));
		}
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(&oki, out[i], out[i]);
		}
		board.okiAt += count * each;
	}
}

static void oplTo(uint64_t ticks) {
	ym3812To(&board.opl, arcCycles(&board.oplClock, ticks), &opl);
}

static void icsTo(uint64_t ticks) {
	ics2115To(&board.ics, &hw.icsRom, arcCycles(&board.icsClock, ticks), &ics);
}

static void icsLine(void) {
	if (icsAsks()) {
		board.asks = (uint8_t) ((board.asks & ~(1u << SOUND_LEVEL)) | (unsigned) ics2115Irq(&board.ics) << SOUND_LEVEL);
		interrupts();
	}
}

// The program has looked at it, or changed it, which may bring its next interrupt nearer.
static void icsTouched(void) {
	icsLine();
	if (icsAsks() && ics2115Next(&board.ics) < icsSeen) {
		arc68kStop();
	}
}

static void icsWrite(unsigned port, uint8_t data) {
	unsigned const each = ics2115Each(&board.ics);
	ics2115Write(&board.ics, port, data, arcCycles(&board.icsClock, nowTicks()));
	if (ics2115Each(&board.ics) != each) {
		arcStreamRate(&ics, (double) ICS_HERTZ / ics2115Each(&board.ics), SOUND_RATE);
	}
}

// --- The 68000's bus, where it isn't memory ---

static uint8_t* layerAt(uint32_t address) {
	uint32_t const at = (address & 0xFFFFF) >> 1;
	return &board.layers[at >> 18 << 1 | (at & 1)][at >> 1 & (LAYER_SIZE - 1)];
}

static uint16_t dipsRead(void) {
	unsigned data = 0xFF;
	for (unsigned i = 0; i < (hw.bowling ? 4 : 3); i++) {
		data &= board.dipsWanted >> i & 1 ? 0xFF : *hw.dips[i];
	}
	return (uint16_t) data;  // (bit 8 is up while the 011 draws; here it is always done at once)
}

static uint16_t read(uint32_t address, uint16_t mask) {
	if (address >= 0x400000 && address < 0x402000) {
		return board.colors[address >> 12 & 1][address >> 1 & 0x7FF];
	}
	if (hw.bowling) {
		if (address >= 0x300000 && address < 0x400000) {
			return *layerAt(address);
		}
		if (address >= 0x600000 && address < 0x600008) {
			unsigned const at = address >> 1 & 3;
			icsTo(nowTicks());
			uint16_t data = 0;
			if (at < 2) {
				data = mask & 0xFF ? ics2115Read(&board.ics, at) : 0;
			} else if (at == 2) {
				data = ics2115ReadWord(&board.ics) & mask;
			}
			icsTouched();
			return data;
		}
		if (address >= 0x50F600 && address < 0x50F800) {
			return answerBowling();
		}
		switch (address) {
		case 0x520000: return (uint16_t) *hw.coins;
		case 0x700000: case 0x700002: return board.ball[address >> 1 & 1];
		case 0xA80000: case 0xA90000: case 0xA98000: return 0xFFFF;  // the other cabinets
		default: break;
		}
	} else if (address == 0x500000) {
		return (uint16_t) *hw.coins;
	} else if (address == 0x600000) {
		okiTo(nowTicks());
		return mask & 0xFF ? igsOkiRead(&board.oki) : 0;
	}
	return address == 0x800002 ? ioRead() : address == 0xA88000 ? dipsRead() : board.place11 != NO_ADDRESS && address == place11() + 8 ? answer11() : 0;
}

static void combine(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (*to & ~mask) | (data & mask);
}

static void write(uint32_t address, uint16_t data, uint16_t mask) {
	if (address < 0x100000) {
		programWrite(address, data, mask);
		return;
	}
	if (address >= 0x400000 && address < 0x402000) {
		if (mask & 0xFF) {
			board.colors[address >> 12 & 1][address >> 1 & 0x7FF] = (uint8_t) data;
		}
		return;
	}
	if (address >= 0xA58000 && address < 0xA5D000) {
		unsigned const which = (address - 0xA58000) >> 11;
		if (!(address & 0x7FF) && which < BLIT_REGISTERS) {
			combine(&board.blit[which], data, mask);
			if (which == BLIT_FLAGS) {
				blitGo();
			}
		}
		return;
	}
	if (hw.has12 && address >= 0x902000 && address < 0x903000) {
		board.value12 = board.swapped12 = board.mode12 = 0;
		answersPut();
		return;
	}
	if (hw.bowling) {
		if (address >= 0x300000 && address < 0x400000) {
			if (mask & 0xFF) {
				*layerAt(address) = (uint8_t) data;
			}
			return;
		}
		if (address >= 0x600000 && address < 0x600008) {
			unsigned const at = address >> 1 & 3;
			icsTo(nowTicks());
			if (at < 3 && (mask & 0xFF)) {
				icsWrite(at, (uint8_t) data);
			}
			if (at == 2 && (mask & 0xFF00)) {
				icsWrite(3, (uint8_t) (data >> 8));
			}
			icsTouched();
			return;
		}
		if (address >= 0x50F000 && address < 0x50F600) {
			for (unsigned i = 0; i < 2; i++) {
				if (mask & (i ? 0x00FF : 0xFF00)) {
					checkOther((address - 0x50F000) >> 9, true);
				}
			}
			answersPut();
			return;
		}
	}
	switch (address) {
	case 0x600000:
		if (mask & 0xFF) {
			okiTo(nowTicks());
			igsOkiWrite(&hw.samples, &board.oki, (uint8_t) data);
		}
		break;
	case 0x700000: case 0x700002:
		if (hw.bowling) {
			combine(&board.ball[address >> 1 & 1], data, mask);
		} else if (mask & 0xFF) {
			oplTo(nowTicks());
			ym3812Write(&board.opl, address >> 1 & 1, (uint8_t) data);
		}
		break;
	case 0x700004:
		if (hw.bowling && (mask & 0xFF)) {
			board.penHigh = data & 7;
		}
		break;
	case 0x800000:
		combine(&board.ioReg, data, mask);
		break;
	case 0x800002:
		ioWrite(data);
		break;
	case 0xA20000:
		combine(&board.choice, data, mask);
		break;
	case 0xA40000:
		combine(&board.dipsWanted, data, mask);
		break;
	case 0xA48000: case 0xA50000:
		if (hw.bowling == (address == 0xA48000)) {
			placeSet(data);
		}
		break;
	default:
		break;
	}
}

// --- Loading ---

// The programs' ciphers: which words have bits turned round, by the word's number
static uint16_t plain(const char* how, uint32_t i, uint16_t x) {
	bool const four = !(i & 0x2000) || !(i & 0x0004) || !(i & 0x0090), twenty = (i & 0x0100) || (i & 0x0040) || (i & 0x0012) == 0x0012;
	if (!strncmp(how, "vbowl", 5)) {
		x ^= (i & 0x4100) == 0x0100 ? 0x0200 : 0;
		x ^= (i & 0x4000) && (i & 0x0300) != 0x0100 ? 0x0200 : 0;
		x ^= (i & 0x5700) == 0x5100 ? 0x0200 : 0;
		x ^= (i & 0x5500) == 0x1000 ? 0x0200 : 0;
		x ^= (i & 0x0140) || (i & 0x0012) == 0x0012 ? 0x0004 : 0;
		x ^= (i & 0x2004) != 0x2004 || !(i & 0x0090) ? 0x0020 : 0;
		if (!strcmp(how, "vbowlhk")) {
			static const struct { uint16_t mask, value; } more[] = {
				{ 0xD700, 0x0100 }, { 0xC700, 0x0500 }, { 0xD500, 0x4000 }, { 0xC500, 0x4400 }, { 0xD100, 0x8000 }, { 0xD700, 0x9500 }, { 0xD300, 0xC100 }, { 0xD500, 0xD400 },
			};
			for (unsigned n = 0; n < sizeof(more) / sizeof(more[0]); n++) {
				x ^= (i & more[n].mask) == more[n].value ? 0x0200 : 0;
			}
		}
		return x;
	}
	if (!strcmp(how, "drgnwrldv21")) {
		x ^= !(i & 0x0090) || (i & 0x2004) != 0x2004 ? 0x0004 : 0;
		x ^= (!(i & 0x0050) || (i & 0x0142)) && (i & 0x0150) ? 0x0020 : 0;
		x ^= (i & 0x4280) == 0x4000 || !(i & 0x4080) ? 0x0200 : 0;
		x ^= (i & 0x11A0) != 0x1000 ? 0x0200 : 0;
		x ^= (i & 0x0180) == 0x0100 ? 0x0200 : 0;
	} else {
		x ^= four ? 0x0004 : 0;
		x ^= twenty ? 0x0020 : 0;
		if (!strcmp(how, "drgnwrldv21j") || !strcmp(how, "drgnwrldv20j")) {
			x ^= !(i & 0x1000) != !(i & 0x0100) || (i & 0x0880) == 0x0800 || (i & 0x0240) == 0x0240 ? 0x0200 : 0;
		}
	}
	x ^= (x & 0x0024) == 0x0004 || (x & 0x0024) == 0x0020 ? 0x0024 : 0;
	if (!strcmp(how, "drgnwrldv40k")) {
		x ^= !(i & 0x0800) ? 0x0200 : 0;
		x ^= ((i & 0x3A00) == 0x0A00) ^ ((i & 0x3A00) == 0x2A00) ? 0x0200 : 0;
		x ^= ((i & 0x3AE0) == 0x0860) ^ ((i & 0x3AE0) == 0x2860) ? 0x0200 : 0;
		x ^= ((i & 0x1C00) == 0x1800) ^ ((i & 0x1E00) == 0x1E00) ? 0x0200 : 0;
		x ^= (i & 0x1EE0) == 0x1C60 ? 0x0200 : 0;
	}
	return x;
}

// The 011 has 23 address lines for its drawings. Where a small ROM follows the large one, it is seen again and again up to the end.
static bool drawingFill(struct ArcMemory* m) {
	uint32_t large = 1;
	while (large <= m->size / 2) {
		large *= 2;
	}
	uint32_t const small = m->size - large;
	if (!small) {
		return true;
	}
	uint8_t* const data = realloc(m->data, 2 * (size_t) large);
	if (!data) {
		return false;
	}
	for (uint32_t i = large + small; i < 2 * large; i++) {
		data[i] = data[i - small];
	}
	m->data = data, m->size = 2 * large;
	return true;
}

// Address lines 12 and 14 of the large ROM with drgnwrld's drawings are the other way round.
static void drawingTurn(uint8_t* data) {
	for (uint32_t at = 0; at < DRAWING_TURNED; at += 0x8000) {
		for (uint32_t i = 0; i < 0x8000; i += 0x1000) {
			if ((i & 0x5000) == 0x1000) {
				for (uint32_t n = at + i; n < at + i + 0x1000; n++) {
					uint8_t const other = data[n + 0x3000];
					data[n + 0x3000] = data[n], data[n] = other;
				}
			}
		}
	}
}

static void clocksSet(void) {
	if (arcMameLike) {  // (it cuts the third of 22 MHz to whole Hertz)
		arcClockRate(&board.clock, CRYSTAL / 3, TICKS_SECOND);
	} else {
		arcClockRate(&board.clock, (uint64_t) CRYSTAL * arcCpuPercent / 100, (uint64_t) CRYSTAL * TICKS_CPU);
	}
	arcClockRate(&board.okiClock, 1, OKI_TICKS);
	arcClockRate(&board.oplClock, OPL_HERTZ, TICKS_SECOND);
	arcClockRate(&board.icsClock, ICS_HERTZ, TICKS_SECOND);
}

static void stateLoaded(void) {
	clocksSet();
	memcpy(hw.program, hw.original, ROM_SIZE);
	board.place11 = board.place11 > NO_ADDRESS ? NO_ADDRESS : board.place11;
	answersPut();
	arc68kLoaded(&board.cpu);
	if (hw.bowling) {
		ics2115Loaded(&board.ics);
		arcStreamLoaded(&ics);
		arcStreamRate(&ics, (double) ICS_HERTZ / ics2115Each(&board.ics), SOUND_RATE);
	} else {
		ym3812Loaded(&board.opl);
		igsOkiLoaded(&board.oki);
		arcStreamLoaded(&opl);
		arcStreamLoaded(&oki);
	}
	board.penHigh &= 7, board.late &= 1, board.running &= 1, board.asks &= 0x7F;
}

static bool load(char* problem, size_t size) {
	const char* const machine = arcGame.set->machine;
	const char* const init = arcGame.set->init;
	memset(&hw, 0, sizeof(hw));
	hw.bowling = !strncmp(machine, "vbowl", 5);
	hw.has12 = hw.bowling || !strcmp(machine, "drgnwrld_igs012");
	hw.hongKong = !strcmp(machine, "vbowlhk");
	hw.v21 = !strcmp(init, "drgnwrldv21"), hw.v40k = !strcmp(init, "drgnwrldv40k");
	if (!hw.has12 && strcmp(machine, "drgnwrld")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	struct ArcMemory *const program = arcMemory("maincpu"), *const drawing = arcMemory("igs011"), *const high = arcMemory("igs011:gfx_hi");
	const struct ArcMemory* const samples = arcMemory(hw.bowling ? "ics" : "oki");
	if (!program || program->size < ROM_SIZE || !drawing || drawing->size < (hw.bowling ? 1 : DRAWING_TURNED) || !drawingFill(drawing) || !samples || (hw.bowling && (!high || (high->size & (high->size - 1))))) {
		snprintf(problem, size, "A memory of this set is missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (uint16_t*) program->data;
	for (uint32_t i = 0; i < ROM_SIZE / 2; i++) {
		hw.program[i] = plain(init, i, hw.program[i]);
	}
	if (!strcmp(init, "vbowl")) {
		hw.program[0x80E0 / 2] = 0xE549;  // (the ROM was read badly; vbowlj has this word)
	}
	memcpy(hw.original, hw.program, ROM_SIZE);
	if (hw.bowling) {  // one dot of 16 colors to a nibble, with another ROM for the fifth bit
		for (uint32_t i = (uint32_t) drawing->size / 2; i-- > 0;) {
			uint8_t const two = drawing->data[i];
			drawing->data[2 * i] = two & 0x0F, drawing->data[2 * i + 1] = two >> 4;
		}
		hw.drawingHigh = high->data, hw.drawingHighMask = (uint32_t) high->size - 1;
		hw.icsRom = (struct Ics2115Rom) { samples->data, (uint32_t) samples->size };
	} else {
		drawingTurn(drawing->data);
		hw.samples = (struct Samples) { samples->data, (uint32_t) samples->size };
	}
	hw.drawing = drawing->data, hw.drawingMask = (uint32_t) drawing->size - 1;
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.in[2] = arcPort("IN2"), hw.coins = arcPort("COIN");
	hw.dips[0] = arcPort("DSW1"), hw.dips[1] = arcPort("DSW2"), hw.dips[2] = arcPort("DSW3"), hw.dips[3] = arcPort("DSW4");
	hw.ball[0] = arcPort("AN0"), hw.ball[1] = arcPort("AN1"), hw.turned = arcPort("CONF");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, ROM_SIZE - 1, hw.program, NULL);
	arc68kMap(&bus, 0x100000, 0x103FFF, work, work);
	arc68kMap(&bus, 0x200000, 0x200FFF, board.priorities, board.priorities);

	arcOutput.width = WIDE, arcOutput.height = HIGH;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(work), sizeof(work), 0x100000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.priorities, sizeof(board.priorities), 0x200000 };
	arcWatched[2] = (struct ArcWork) { board.colors[0], COLORS, 0 };
	arcWatched[3] = (struct ArcWork) { board.colors[1], COLORS, 0 };
	for (unsigned i = 0; i < LAYERS; i++) {
		arcWatched[4 + i] = (struct ArcWork) { board.layers[i], LAYER_SIZE, 0 };
	}
	memset(work, 0, sizeof(work));
	arcKept = (struct ArcKept) { (uint8_t*) work, sizeof(work) };
	if (hw.bowling) {
		arcStreamPart(&ics);
	} else {
		arcStreamPart(&opl);
		arcStreamPart(&oki);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	memcpy(hw.program, hw.original, ROM_SIZE);
	board.place11 = NO_ADDRESS;
	answersPut();
	if (hw.bowling) {
		ics2115Power(&board.ics);
		arcStreamSet(&ics, (double) ICS_HERTZ / ics2115Each(&board.ics), SOUND_RATE, 0.375);
	} else {
		ym3812Power(&board.opl);
		igsOkiPower(&board.oki, 1);
		arcStreamSet(&opl, (double) OPL_HERTZ / YM3812_SAMPLE, SOUND_RATE, 1.9);
		arcStreamSet(&oki, (double) OKI_HERTZ / igsOkiDivider(&board.oki), SOUND_RATE, 0.95 * 16);
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The trackball is mounted at 45 degrees; the game takes the difference between two places.
static void ballMove(void) {
	uint8_t const x = (uint8_t) *hw.ball[0], y = (uint8_t) *hw.ball[1];
	board.ball[0] = board.ball[1];
	if (*hw.turned & 1) {
		uint8_t const dx = x - board.ballLast[0], dy = y - board.ballLast[1];
		board.ball[1] = (uint16_t) ((uint8_t) ((board.ball[1] >> 8) + dy - dx) << 8 | (uint8_t) (board.ball[1] + dx + dy));
	} else {
		board.ball[1] = (uint16_t) (y << 8 | x);
	}
	board.ballLast[0] = x, board.ballLast[1] = y;
}

static void soundFrame(void) {
	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	if (hw.bowling) {
		icsTo(TICKS_FRAME);
		arcStreamMix(&ics, sums, SAMPLES);
		for (unsigned i = 0; i < SAMPLES; i++) {  // (one speaker)
			sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
		}
		ics2115Frame(&board.ics, arcClockFrame(&board.icsClock, TICKS_FRAME));
	} else {
		oplTo(TICKS_FRAME);
		okiTo(TICKS_FRAME);
		arcStreamMix(&opl, sums, SAMPLES);
		arcStreamMix(&oki, sums, SAMPLES);
		ym3812Frame(&board.opl, arcClockFrame(&board.oplClock, TICKS_FRAME));
		board.okiAt -= arcClockFrame(&board.okiClock, TICKS_FRAME);
	}
	arcSoundFinish(sums, SAMPLES);
}

static void cpuTo(uint64_t end) {
	int64_t const until = arcCycles(&board.clock, end);
	if (!icsAsks()) {
		arc68kRun(&board.cpu, &bus, until);
		return;
	}
	while (board.cpu.clock < until) {
		icsSeen = ics2115Next(&board.ics);
		uint64_t const due = icsSeen == INT64_MAX ? end : arcTicks(&board.icsClock, icsSeen);
		int64_t const to = due < end ? arcCycles(&board.clock, due) + 1 : until;
		arc68kRun(&board.cpu, &bus, to < until ? to : until);
		icsTo(arcTicks(&board.clock, board.cpu.clock));
		icsLine();
	}
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		if (hw.bowling) {
			ballMove();
		}
		board.asks |= 1 << BLANK_LEVEL;
	}
	board.late = 0;
	for (uint64_t at = 0; at < TICKS_FRAME; at += TIMER_EACH) {
		if (!icsAsks()) {
			board.asks |= (uint8_t) ((board.running || at) << (hw.bowling ? SOUND_LEVEL : TIMER_LEVEL));  // (the timer's first comes after its first time)
		}
		interrupts();
		cpuTo(at + TIMER_EACH);
	}
	board.running = 1;
	draw();
	soundFrame();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard igs011Board = { "IGS's 011", load, unload, power, frame, mode };
