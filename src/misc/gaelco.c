/* Copyright (c) Manuel Abadia, Peter Ferrie, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/gaelco.cpp, gaelco/thoop2.cpp, gaelco/glass.cpp and gaelco/targeth.cpp (BSD-3-Clause). */

// Gaelco's boards of 1990 to 1995: a 68000, two maps of tiles that lie over each other in up to four steps with the objects in between, and an MSM6295.
// The first one's sound comes from a 6809 with a YM3812, and another maker's copy has a Z80 for it. The video memory of two is enciphered, and the later
// ones have a DS5002FP that does a part of the game's work in the RAM.

#include "gaelco.h"
#include "gaelcrpt.h"
#include "../cpu6809.h"
#include "../ds5002.h"
#include "../oki6295.h"
#include "../tiles.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 2000000, TICKS_RATE = TICKS_FRAME / 100,       // so that a second is a whole number of ticks at every rate
	LINES = 256, TOP = 16, WIDEST = 368, TALLEST = 240, COLORS = 0x400, BLACK = COLORS,
	RAM = 0x10000, MAPS = 0x4000, OBJECTS = 0x1000, SOUND_RAM = 0x1800,
	HELPER_HERTZ = 12000000 / ARC_8051_DIVIDER, OKI_HERTZ = 1000000, FM_HERTZ = 4000000, MIX = 6,  // the output's samples to one of the MSM6295's
	BANK = 0x10000, BANKED = 0x30000,
	BLANK = 6,                                                   // the interrupt at its start
	IO = 0x700000, PORTS = 6, TAKEN = 0x80,
	PICTURE_LEFT = 24, PICTURE_TOP = 36, PICTURE_WIDTH = 320, PICTURE_HEIGHT = 200, PICTURE = 0x10000, PICTURE_START = 0x140,
};
enum Words { NEAR, FAR, COLORED, WIDE };                         // what the two words of a tile are
enum Layers { TOGETHER, PARTS, STEPS, FLAT, SOLID };             // how the maps lie
enum Sound { VOICES, SIX, EIGHT };                               // the processor for it
enum Locks { NO_LOCKS, OPEN_BY_ONE, OPEN_BY_ZERO };

static struct {
	struct Arc68k cpu;
	struct Ds5002 helper;
	struct Arc6809 six;
	struct ArcZ80 eight;
	struct ArcClock clock, helperClock, soundClock, fmClock, okiClock;
	struct Ym3812 opl;
	struct Oki6295 oki;
	struct GaelcoCipher cipher;
	uint16_t ram[RAM / 2], maps[MAPS / 2], objects[OBJECTS / 2], shades[OBJECTS / 2];  // (of the last only half is there)
	uint16_t regs[4];                                            // the maps' places
	uint8_t soundRam[SOUND_RAM];
	uint8_t asks;                                                // a bit for each level
	uint8_t latch, waiting;                                      // for the sound's processor
	uint8_t bank;
	uint8_t picture, bits, bitsIn;                               // which one lies behind the maps, and the next one's number as it comes in
	uint8_t late;
} board;
static const struct Machine {
	const char* name;
	uint32_t hertz;
	uint16_t rate;                                               // pictures in 100 seconds
	uint8_t words, layers, sound, locks;
	uint16_t left, width, height;
	uint32_t ram, shared;                                        // where its RAM is, and from where on it shares that with the DS5002FP
	uint32_t regs, answer;                                       // the maps' places, and where the blank's interrupt is answered
	uint8_t cipher;
	const char* ports[PORTS];
} machines[] = {
	{ "bigkarnk", 12000000, 5874, NEAR, STEPS, SIX, OPEN_BY_ONE, 0, 320, 240, 0xFF8000, 0, 0x108000, 0x10800C, 0, { "DSW1", "DSW2", "P1", "P2", "SERVICE", NULL } },
	{ "maniacsq", 12000000, 5742, NEAR, TOGETHER, VOICES, NO_LOCKS, 0, 320, 240, 0xFF0000, 0, 0x108000, 0x10800C, 0, { "DSW2", "DSW1", "P1", "P2", NULL, NULL } },
	{ "squash", 10000000, 5742, NEAR, PARTS, VOICES, OPEN_BY_ONE, 0, 320, 240, 0xFF0000, 0, 0x108000, 0x10800C, 0x0F, { "DSW2", "DSW1", "P1", "P2", NULL, NULL } },
	{ "thoop", 12000000, 5742, NEAR, PARTS, VOICES, OPEN_BY_ZERO, 0, 320, 240, 0xFF0000, 0, 0x108000, 0x10800C, 0x0E, { "DSW2", "DSW1", "P1", "P2", NULL, NULL } },
	{ "xorwflat", 12000000, 5742, NEAR, TOGETHER, EIGHT, NO_LOCKS, 0, 256, 240, 0xFF0000, 0, 0x700010, 0x70001C, 0, { "DSW1", "DSW2", "P1", "P2", NULL, NULL } },
	{ "thoop2", 12000000, 5924, FAR, STEPS, VOICES, OPEN_BY_ONE, 0, 320, 240, 0xFE0000, 0xFE8000, 0x108000, 0, 0, { "DSW2", "DSW1", "P1", "P2", "SYSTEM", NULL } },
	{ "glass", 12000000, 5742, COLORED, FLAT, VOICES, OPEN_BY_ONE, 0, 368, 240, 0xFEC000, 0, 0x108000, 0x108008, 0, { "DSW2", "DSW1", "P1", "P2", NULL, NULL } },
	{ "glass_ds5002fp", 12000000, 5742, COLORED, FLAT, VOICES, OPEN_BY_ONE, 0, 368, 240, 0xFEC000, 0xFEC000, 0x108000, 0x108008, 0, { "DSW2", "DSW1", "P1", "P2", NULL, NULL } },
	{ "targeth", 12000000, 6000, WIDE, SOLID, VOICES, NO_LOCKS, 24, 336, 232, 0xFE0000, 0xFE8000, 0x108000, 0, 0, { "DSW2", "DSW1", NULL, "SYSTEM", "SERVICE", "SERVICE" } },
};
struct Place {
	uint8_t rank, over;                                          // which of the maps' dots is seen, and what objects it can hide
};
static struct {
	const struct Machine* machine;
	const uint32_t *port[PORTS], *guns[4];
	const struct ArcMemory* picture;
	struct ArcTiles large, small;
	struct Oki6295Rom samples;
	struct Place places[2][8];                                   // by a tile's step and whether the dot's number is 8 or more
	uint32_t base;                                               // ticks a second
	int right, down, thingsRight, thingsDown;                    // how the maps and the objects are moved
	uint8_t front;                                               // objects of this color and more lie over everything
} hw;
static struct Arc68kBus bus;
static struct Arc6809Bus sixBus;
static struct ArcZ80Bus eightBus;
static struct ArcStream fm, said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void asksSet(uint8_t asks) {
	board.asks = asks;
	arc68kIrq(&board.cpu, asks ? 31 - __builtin_clz(asks) : 0);
}

// --- The DS5002FP ---

static void helperTo(uint64_t ticks) {
	ds5002To(&board.helper, arcCycles(&board.helperClock, ticks));
}

static bool helperPlace(uint16_t at, unsigned* place) {          // the RAM that it shares is all of its bus on one board, and the upper half on others
	bool const all = hw.machine->shared == hw.machine->ram;
	*place = all ? at & 0x3FFF : at;
	return all || at >= 0x8000;
}

static uint8_t helperRead(uint16_t at) {
	unsigned place;
	return helperPlace(at, &place) ? (uint8_t) (board.ram[place / 2] >> (place & 1 ? 0 : 8)) : 0;
}

static void helperWrite(uint16_t at, uint8_t data) {
	unsigned place;
	if (helperPlace(at, &place)) {
		uint16_t* const to = &board.ram[place / 2];
		*to = (uint16_t) (place & 1 ? (*to & 0xFF00) | data : (*to & 0x00FF) | data << 8);
	}
}

// --- The sound ---

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	if (hw.machine->sound == SIX) {
		arc6809Run(&board.six, &sixBus, until);
	} else if (hw.machine->sound == EIGHT) {
		arcZ80Run(&board.eight, &eightBus, until);
	}
}

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.samples, arcCycles(&board.okiClock, ticks), &said);
}

static void waitingSet(uint8_t waiting) {
	board.waiting = waiting;
	board.six.firq = hw.machine->sound == SIX ? waiting : 0;
	board.eight.irq = hw.machine->sound == EIGHT ? waiting : 0;
}

static uint8_t latchRead(void) {
	waitingSet(0);
	return board.latch;
}

static void bankSet(void) {
	board.oki.bank = hw.samples.size > BANKED && hw.samples.fixed ? (board.bank * (uint32_t) BANK - BANKED) & (hw.samples.size - 1) : 0;
}

static uint64_t sixNow(void) {
	return arcTicks(&board.soundClock, board.six.clock);
}

static void fmTo(uint64_t ticks) {
	ym3812To(&board.opl, arcCycles(&board.fmClock, ticks), &fm);
}

static uint8_t sixRead(uint16_t at) {
	if (at >> 1 == 0x800 >> 1) {
		saidTo(sixNow());
		return oki6295Read(&board.oki);
	} else if (at >> 1 == 0xA00 >> 1) {
		fmTo(sixNow());
		return ym3812Read(&board.opl, at & 1);
	}
	return at == 0xB00 ? latchRead() : 0;
}

static void sixWrite(uint16_t at, uint8_t data) {
	if (at >> 1 == 0x800 >> 1) {
		saidTo(sixNow());
		oki6295Write(&board.oki, &hw.samples, data);
	} else if (at >> 1 == 0xA00 >> 1) {
		fmTo(sixNow());
		ym3812Write(&board.opl, at & 1, data);
	}
}

static uint8_t eightNothing(uint16_t at) {
	(void) at;
	return 0;
}

static uint8_t eightIn(uint16_t port) {
	if ((port & 0xFE) == 0x88) {
		fmTo(arcTicks(&board.soundClock, arcZ80Now()));
		return ym3812Read(&board.opl, port & 1);
	}
	return (port & 0xFF) == 0xC0 ? latchRead() : 0;
}

static void eightOut(uint16_t port, uint8_t data) {
	if ((port & 0xFE) == 0x88) {
		fmTo(arcTicks(&board.soundClock, arcZ80Now()));
		ym3812Write(&board.opl, port & 1, data);
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	at &= 0xFFFFFE;
	if (at >= m->ram && at < 0xFF0000) {                         // (only what is shared comes here)
		helperTo(now());
		return board.ram[(at - m->ram) / 2];
	} else if (at - m->regs < 8) {
		return m->words == WIDE ? (uint16_t) *hw.guns[(at >> 1) & 3] : m->regs >= IO ? board.regs[(at >> 1) & 3] : 0;
	} else if (at - IO < 2 * PORTS && hw.port[(at - IO) / 2]) {
		uint16_t const data = (uint16_t) *hw.port[(at - IO) / 2];
		return at - IO == 10 ? (uint16_t) (data << 8) : data;    // (one set reads the service switches there)
	} else if (at == IO + 14 && mask & 0xFF && m->sound == VOICES) {
		saidTo(now());
		return oki6295Read(&board.oki);
	}
	return 0;
}

static void latchWrite(uint8_t data) {
	soundTo(now());
	board.latch = data;
	waitingSet(1);
}

// A picture's number comes in a bit at a time
static void pictureBit(unsigned bit) {
	board.bitsIn = (uint8_t) ((board.bitsIn << 1 | bit) & 31);
	if (++board.bits == 5) {
		board.bits = 0, board.picture = board.bitsIn;
	}
}

static void ioWrite(uint32_t at, uint16_t data) {                // (from IO on; the lower byte)
	const struct Machine* const m = hw.machine;
	if ((at & 15) == 10 && at < 0x80 && m->locks) {
		unsigned const slot = at >> 4;
		if (slot < 2) {
			arcCoinLocks(1u << slot, (data & 1) == (m->locks == OPEN_BY_ZERO) ? 1u << slot : 0);
		}
	} else if (at == 0x1A && m->sound == EIGHT) {
		latchWrite((uint8_t) data);
	} else if (at == 14 && m->sound == SIX) {
		latchWrite((uint8_t) data);
	} else if (at == 14 && m->sound == VOICES) {
		saidTo(now());
		oki6295Write(&board.oki, &hw.samples, (uint8_t) data);
	} else if (at == 12 && m->sound == VOICES) {
		saidTo(now());
		board.bank = data & 15;
		bankSet();
	} else if (at == 8 && m->words == COLORED) {
		pictureBit(data & 1);
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	at &= 0xFFFFFE;
	uint16_t* to = NULL;
	if (at >= m->ram && at < 0xFF0000) {
		helperTo(now());
		to = &board.ram[(at - m->ram) / 2];
	} else if (at - m->regs < 8) {
		to = &board.regs[(at >> 1) & 3];
	} else if (at - 0x100000 < MAPS) {                           // (only where it is enciphered)
		data = mask == 0xFFFF ? data : mask == 0xFF ? (uint16_t) ((data & 0xFF) * 0x101) : (uint16_t) ((data >> 8) * 0x101);
		data = gaelcoPlain(&board.cipher, m->cipher, 0x4228, at, data, arc68kNow());
		to = &board.maps[(at - 0x100000) / 2];
	} else if (m->answer && at == m->answer) {
		asksSet(board.asks & (uint8_t) ~(1 << BLANK));
	} else if (at - IO < 0x100 && mask & 0xFF) {
		ioWrite(at - IO, data);
	}
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

static void acknowledge(int level) {                             // (where nothing else answers the blank's)
	if (!hw.machine->answer) {
		asksSet(board.asks & (uint8_t) ~(1 << level));
	}
}

// --- The picture ---

// A line of a map: a dot is its color's number, with its tile's step from bit 10 on
static void mapLine(unsigned layer, unsigned line, uint16_t* out) {
	const struct Machine* const m = hw.machine;
	bool const wide = m->words == WIDE, solid = layer && m->layers == SOLID;
	const uint16_t* const map = board.maps + layer * (wide ? 0x1000 : 0x800);
	unsigned const columns = wide ? 64 : 32, x = board.regs[2 * layer + 1] + (layer ? 0u : 4u) + m->left + (unsigned) hw.right;
	unsigned const y = (board.regs[2 * layer] + line + (unsigned) hw.down) & 511;
	for (unsigned to = 0; to < m->width;) {
		unsigned const at = (x + to) & (columns * 16 - 1);
		const uint16_t* const cell = map + (y / 16 * columns + at / 16) * 2;
		unsigned const one = cell[0], two = cell[1];
		uint32_t tile = one >> 2 | (one & 3) << 14;
		unsigned base = (two & 0xFF) << 4, turned = two >> 14;   // (six bits of a color and two of a step; bit 0: left to right)
		if (m->words == NEAR) {
			tile = 0x4000 + (one >> 2), turned = one & 3;
		} else if (m->words == COLORED) {
			base = 0x200 + ((two & 31) << 4), turned = two >> 6 & 3;
		} else if (wide) {
			tile = one & 0x3FFF, base = (two & 31) << 4, turned = (two >> 6 & 1) | (two >> 4 & 2);
		}
		const uint8_t* const dots = hw.large.dots + (size_t) (tile % hw.large.count) * 256 + (turned & 2 ? 15 - (y & 15) : y & 15) * 16;
		for (unsigned i = at & 15; i < 16 && to < m->width; i++, to++) {
			unsigned const pen = dots[turned & 1 ? 15 - i : i];
			out[to] = pen || solid ? (uint16_t) (base + pen) : (uint16_t) ARC_CLEAR;
		}
	}
}

// Both maps, and what is behind them; overs: which of the objects a dot can hide
static void mapsDraw(uint16_t* dots, uint8_t* overs) {
	const struct Machine* const m = hw.machine;
	for (unsigned y = 0; y < m->height; y++, dots += WIDEST, overs += WIDEST) {
		uint16_t maps[2][WIDEST];
		mapLine(0, y + TOP, maps[0]);
		mapLine(1, y + TOP, maps[1]);
		for (unsigned x = 0; x < m->width; x++) {
			unsigned dot = 0, rank = 0, over = 0;
			for (unsigned layer = 2; layer--;) {
				unsigned const d = maps[layer][x];
				if (d != ARC_CLEAR) {
					struct Place const p = hw.places[layer][(d >> 9 & 6) | (d >> 3 & 1)];
					dot = p.rank > rank ? d & (COLORS - 1) : dot, rank = p.rank > rank ? p.rank : rank;
					over |= p.over;
				}
			}
			if (!rank && hw.picture) {
				unsigned const across = x - PICTURE_LEFT, down = y + TOP - PICTURE_TOP;
				dot = across >= PICTURE_WIDTH || down >= PICTURE_HEIGHT ? BLACK
					: board.picture & 0x18 ? hw.picture->data[(board.picture & 15) * PICTURE + PICTURE_START + down * PICTURE_WIDTH + across] : 0;
			}
			dots[x] = (uint16_t) dot, overs[x] = (uint8_t) over;
		}
	}
}

// An object's part of 8 by 8 dots, which hides those after it even where a map hides it
static void partDraw(uint16_t* dots, uint8_t* overs, uint32_t tile, unsigned base, unsigned turned, int x, int y, unsigned behind) {
	const uint8_t* const from = hw.small.dots + (size_t) (tile % hw.small.count) * 64;
	int const width = hw.machine->width, height = hw.machine->height;
	for (int j = 0; j < 8; j++) {
		const uint8_t* const line = from + (turned & 2 ? 7 - j : j) * 8;
		int const row = y + j - TOP;
		if (row < 0 || row >= height) {
			continue;
		}
		for (int i = 0; i < 8; i++) {
			unsigned const pen = line[turned & 1 ? 7 - i : i];
			int const column = x + i;
			if (pen && column >= 0 && column < width) {
				size_t const at = (size_t) row * WIDEST + (size_t) column;
				if (!(overs[at] & behind)) {
					dots[at] = (uint16_t) (base + pen);
				}
				overs[at] = TAKEN;
			}
		}
	}
}

static void partsDraw(uint16_t* dots, uint8_t* overs) {
	for (int i = OBJECTS / 2 - 5; i >= 3; i -= 4) {
		const uint16_t* const o = board.objects + i;
		unsigned const color = o[2] >> 9 & 63, turned = o[0] >> 14, step = o[0] >> 12 & 3, size = o[0] & 0x800 ? 1 : 2;
		unsigned const behind = TAKEN | (color >= hw.front ? 0 : 15u << (3 - step) & 15);
		int const x = (o[2] & 0x1FF) - 15 + hw.thingsRight, y = ((240 - (o[0] & 0xFF)) & 0xFF) + hw.thingsDown;
		uint32_t tile = o[3] | (hw.machine->words == FAR ? (o[3] & 3u) << 16 : 0);
		tile = size == 2 ? tile & ~3u : tile;
		for (unsigned part = 0; part < size * size; part++) {
			unsigned const across = part & 1, down = part >> 1;
			unsigned const place = size == 1 ? 0 : (turned & 1 ? 1 - across : across) * 2 + (turned & 2 ? 1 - down : down);
			partDraw(dots, overs, tile + place, color * 16, turned, x + (int) across * 8, y + (int) down * 8, behind);
		}
	}
}

// The later boards' objects have 16 by 16 dots and lie over the maps
static void thingsDraw(uint16_t* dots) {
	bool const wide = hw.machine->words == WIDE;
	struct ArcCanvas canvas = { dots, WIDEST, TALLEST, 0, 0, hw.machine->width, hw.machine->height };
	for (unsigned i = 3; i < OBJECTS / 2 - 3; i += 4) {
		const uint16_t* const o = board.objects + i;
		unsigned const color = wide ? 32 + (o[2] >> 10 & 31) : 16 + (o[2] >> 9 & 15);
		uint32_t const tile = wide ? o[3] & 0x3FFF : (uint32_t) (o[3] >> 2 | (o[3] & 3) << 14);
		uint16_t pens[16] = { ARC_CLEAR };
		for (unsigned pen = 1; pen < 16; pen++) {
			pens[pen] = (uint16_t) (color * 16 + pen);
		}
		arcDraw(&canvas, &hw.large, tile, pens, o[0] >> 14 & 1, o[0] >> 15, (o[2] & (wide ? 0x3FF : 0x1FF)) - 15 - hw.machine->left,
			((240 - (o[0] & 0xFF)) & 0xFF) - TOP);
	}
}

static void show(void) {
	static uint16_t dots[TALLEST * WIDEST];
	static uint8_t overs[TALLEST * WIDEST];
	uint32_t colors[COLORS + 1] = { 0 };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw & 31, g = raw >> 5 & 31, b = raw >> 10 & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	mapsDraw(dots, overs);
	if (hw.small.dots) {
		partsDraw(dots, overs);
	} else {
		thingsDraw(dots);
	}
	for (unsigned y = 0; y < hw.machine->height; y++) {
		for (unsigned x = 0; x < hw.machine->width; x++) {
			arcPicture[y * arcOutput.width + x] = colors[dots[y * WIDEST + x]];
		}
	}
}

// What is seen of the maps: from the last step to the first, and in each the second map before the first
static void placesSet(enum Layers layers) {
	unsigned rank = 0;
	memset(hw.places, 0, sizeof(hw.places));
	for (unsigned step = 4; step--;) {
		unsigned const before = 4 >> step, after = 8 >> step;    // 4, 2, 1, 0; 8, 4, 2, 1
		bool const apart = layers == STEPS || (layers == PARTS && step == 1);  // the dots from 8 on of both lie behind the others of both
		for (unsigned half = 2; half--;) {
			unsigned const over = layers == TOGETHER ? before : layers == FLAT || layers == SOLID ? 0 : apart ? half ? before : after : step ? before : 8;
			for (unsigned layer = 2; layer--;) {
				unsigned const place = apart ? rank + 2 - layer : rank + 3 - 2 * layer;
				hw.places[layer][step * 2 + half] = (struct Place) { (uint8_t) place, (uint8_t) over };
			}
			rank += apart ? 2 : 0;
		}
		rank += apart ? 0 : 4;
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, hw.machine->hertz, hw.base);
	arcClockRate(&board.helperClock, HELPER_HERTZ, hw.base);
	arcClockRate(&board.soundClock, hw.machine->sound == SIX ? 2000000 : 4000000, hw.base);
	arcClockRate(&board.fmClock, FM_HERTZ, hw.base);
	arcClockRate(&board.okiClock, OKI_HERTZ, (uint64_t) hw.base * oki6295Clocks(true));
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	ds5002Loaded(&board.helper);
	arc6809Loaded(&board.six);
	arcZ80Loaded(&board.eight);
	ym3812Loaded(&board.opl);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&said);
	board.bank &= 15, board.waiting &= 1, board.picture &= 31, board.bitsIn &= 31, board.bits %= 5, board.late &= 1;
	board.asks &= 1 << 2 | 1 << 4 | 1 << 6;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.large);
	arcTilesFree(&hw.small);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory* const gfx = arcMemory("gfx");
	const struct Machine* const m = hw.machine;
	uint32_t const part = gfx ? (uint32_t) (gfx->size / 4) * 8 : 0;  // in bits
	struct ArcLayout large = { 16, 16, 4, part / 256, 256, { 0, part, 2 * part, 3 * part }, { 0 }, { 0 } }, small;
	bool const pairs = m->words == FAR || m->words == COLORED;   // two planes to a ROM's word
	if (m->words == FAR) {
		large.plane[0] = 8, large.plane[1] = 0, large.plane[2] = 2 * part + 8, large.plane[3] = 2 * part;
	} else if (m->words == COLORED) {
		large.plane[0] = 2 * part + 8, large.plane[1] = 2 * part, large.plane[2] = 8, large.plane[3] = 0;
	} else if (m->words == WIDE) {
		large.plane[0] = 3 * part, large.plane[1] = 2 * part, large.plane[2] = part, large.plane[3] = 0;
	}
	large.step = pairs ? 512 : 256;
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i < 8 ? i : (pairs ? 256 : 128) + i - 8, large.y[i] = i * (pairs ? 16 : 8);
	}
	small = large;
	small.width = small.height = 8, small.count = large.count * 4, small.step = large.step / 4;
	return arcTilesLoad(&hw.large, gfx, &large) && (m->words == COLORED || m->words == WIDE || arcTilesLoad(&hw.small, gfx, &small));
}

static bool load(char* problem, size_t size) {
	static const char* const guns[4] = { "GUNX1", "GUNY1", "GUNX2", "GUNY2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(arcGame.set->machine, machines[i].name)) {
			hw.machine = &machines[i];
		}
	}
	const struct Machine* const m = hw.machine;
	if (!m || !program || program->size < 0x80000 || (m->sound != VOICES && (!sound || sound->size < 0x10000)) || (m->sound != EIGHT && !voices) || !tilesLoad()
			|| (m->shared && !ds5002Load("gaelco_ds5002fp:sram", "gaelco_ds5002fp:mcu:internal", helperRead, helperWrite))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = m->ports[i] ? arcPort(m->ports[i]) : NULL;
	}
	for (unsigned i = 0; i < 4 && m->words == WIDE; i++) {
		hw.guns[i] = arcPort(guns[i]);
	}
	hw.base = m->rate * (uint32_t) TICKS_RATE;
	hw.picture = m->words == COLORED ? arcMemory("bmap") : NULL;
	hw.picture = hw.picture && hw.picture->size >= 16 * PICTURE ? hw.picture : NULL;
	hw.front = m->layers == PARTS && m->locks == OPEN_BY_ONE ? 0x3C : 0x38;
	if (m->sound == EIGHT) {
		hw.right = 208, hw.down = -8, hw.thingsRight = -80, hw.thingsDown = 9;
	}
	if (voices) {
		hw.samples = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, m->sound == VOICES ? BANKED : 0 };
	}
	placesSet((enum Layers) m->layers);
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, (program->size < 0x100000 ? (uint32_t) program->size : 0x100000) - 1, program->data, NULL);
	uint32_t const mapsEnd = m->words == FAR ? 0x101FFF : m->words == COLORED ? 0x102FFF : 0x103FFF;
	arc68kMap(&bus, 0x100000, mapsEnd, board.maps, m->cipher ? NULL : board.maps);
	arc68kMap(&bus, 0x200000, 0x200FFF, board.shades, board.shades);
	arc68kMap(&bus, 0x440000, 0x440FFF, board.objects, board.objects);
	uint32_t const ramEnd = m->shared ? m->shared : m->words == COLORED ? 0xFF0000 : m->ram < 0xFF0000 ? 0xFF0000 : 0x1000000;
	if (ramEnd > m->ram) {
		arc68kMap(&bus, m->ram, ramEnd - 1, board.ram, board.ram);
	}
	if (m->sound == SIX) {
		memset(&sixBus, 0, sizeof(sixBus));
		sixBus.readOther = sixRead, sixBus.writeOther = sixWrite;
		arc6809Map(&sixBus, 0x0000, 0x07FF, board.soundRam, board.soundRam);
		arc6809Map(&sixBus, 0x0C00, 0xFFFF, sound->data + 0xC00, NULL);
	} else if (m->sound == EIGHT) {
		memset(&eightBus, 0, sizeof(eightBus));
		eightBus.readOther = eightNothing, eightBus.in = eightIn, eightBus.out = eightOut;
		arcZ80Map(&eightBus, 0x0000, 0x7FFF, sound->data, NULL);
		arcZ80Map(&eightBus, 0xC000, 0xCFFF, board.soundRam, board.soundRam);
		arcZ80Map(&eightBus, 0xF800, 0xFFFF, board.soundRam + 0x1000, board.soundRam + 0x1000);
	}

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.frameRate = m->rate / 100.0;
	arcOutput.soundRate = m->sound == VOICES ? (double) OKI_HERTZ * MIX / oki6295Clocks(true) : (double) FM_HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, m->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, MAPS, 0x100000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x440000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x200000 };
	arcWatched[4] = (struct ArcWork) { board.soundRam, 0x1000, 0 };
	arcWatched[5] = (struct ArcWork) { board.soundRam + 0x1000, 0x800, 0xF800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	if (m->shared) {
		ds5002Power(&board.helper);
	}
	if (m->sound == SIX) {
		arc6809Power(&board.six, &sixBus);
	}
	arcZ80Power(&board.eight);
	board.eight.vector = 0xFF, board.eight.event = INT64_MAX;
	ym3812Power(&board.opl);
	oki6295Power(&board.oki, true);
	arcStreamSet(&fm, (double) FM_HERTZ / YM3812_SAMPLE, arcOutput.soundRate, 1);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(true), arcOutput.soundRate, 16);
	bankSet();
	if (m->locks) {
		arcCoinLocks(3, m->locks == OPEN_BY_ONE ? 3 : 0);
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                                    // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	const struct Machine* const m = hw.machine;
	if (!board.late) {
		asksSet(board.asks | (uint8_t) (1 << (m->words == WIDE ? 2 : BLANK)));
	}
	board.late = 0;
	for (unsigned gun = 0; gun < 2 && m->words == WIDE; gun++) {  // at lines 128 and 160 (the blank starts at 248)
		arc68kRun(&board.cpu, &bus, arcCycleFrom(&board.clock, (gun ? 168 : 136) * (int64_t) TICKS_FRAME / LINES));
		asksSet(board.asks | (uint8_t) (1 << (gun ? 6 : 4)));
	}
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	if (m->shared) {
		helperTo(TICKS_FRAME);
		ds5002Frame(&board.helper, arcClockFrame(&board.helperClock, TICKS_FRAME));
	}
	soundTo(TICKS_FRAME);
	show();
	unsigned n;
	if (m->sound != VOICES) {
		fmTo(TICKS_FRAME);
		n = fm.count - 1;
		ym3812Frame(&board.opl, arcClockFrame(&board.fmClock, TICKS_FRAME));
		int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME);
		if (m->sound == SIX) {
			board.six.clock -= cycles;
		} else {
			arcZ80Frame(&board.eight, cycles);
			board.eight.event = INT64_MAX;
		}
	}
	if (m->sound != EIGHT) {
		saidTo(TICKS_FRAME);
		n = m->sound == VOICES ? (said.count - 1) * MIX : fm.count - 1;
		oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (m->sound != EIGHT) {
		arcStreamMix(&said, sums, n);
	}
	if (m->sound != VOICES) {
		arcStreamMix(&fm, sums, n);
	}
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.cipher.place = 0;
}

static void mode(void) {
}

const struct ArcBoard gaelcoBoard = { "Gaelco's boards up to 1995", load, unload, power, frame, mode };
