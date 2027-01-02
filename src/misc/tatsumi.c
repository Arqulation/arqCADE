/* Copyright (c) Bryan McPhail, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/cyclwarr.cpp, tatsumi/apache3.cpp, tatsumi/roundup5.cpp and tatsumi/tatsumi.cpp (BSD-3-Clause). */

// Tatsumi's boards of 1988 to 1992, with objects by its TZB215 or TZB315, a YM2151 and an OKI MSM6295: two with a V30, a 68000 and a processor for the
// sound (a V20, or a Z80), of which the one has a Z80 more that works out a road; and one with two 68000s, a Z80 and four maps.

#include "tatsumi.h"
#include "tzbx15.h"
#include "../adc0808.h"
#include "../cpunec.h"
#include "../cxd1095.h"
#include "../oki6295.h"
#include "../ppi.h"
#include "../ym2151.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	HERTZ = 50000000, SOUND_HERTZ = 4000000, LINE = 400 * 8, FRAME = 272 * LINE,  // ticks: the crystal's
	WIDTH = 320, HEIGHT = 240, BLANK = (272 - HEIGHT) * LINE,
	WORDS = 0x8000, SHARED = 0x2000, LIST = 0x2000, COLORS = 0x2000, SWITCH = 0xE0, SWITCHED = 0x1000, LIST_BANK = 0x1000, CONTROLS = 0x100,
	SOUND_RAM = 0x2000, MAP_TILES = 0x4000, LETTERS = 0x20000, VECTORS = 0x100, V30_VECTOR = 0xC8 / 4, CRT = 40,
};
enum Kind { HELICOPTER, CARS, CYCLES, FIGHT };
enum Crystal { CPU_V30, CPU_68000, CPU_SOUND, CPU_ROAD };
static const struct Machine {
	const char* name;
	uint8_t kind;
	const char* ports[9];
	uint32_t objectSets;         // the bytes at the objects' ROMs' end
	uint16_t objectColors;       // where their 256 colors begin
	uint32_t okiHertz;
	int32_t slice;               // how long each processor runs until the next one's turn
} machines[] = {
	{ "apache3", HELICOPTER, { "DSW", "IN0", "STICK_X", "STICK_Y", "VR1", "THROTTLE" }, 0x800, 0, 2000000, FRAME / 100 },
	{ "roundup5", CARS, { "DSW", "IN0", "IN1", "STICKX" }, 0x800, 512, 2000000, FRAME / 100 },
	{ "cyclwarr", CYCLES, { "SERVICE", "P1", "P2", "DSW3", "DSW1", "DSW2", "P3", "P4" }, 0x1000, 4096, 2000000, 1024 },
	{ "bigfight", FIGHT, { "SERVICE", "P1", "P2", "DSW3", "DSW1", "DSW2", "P3", "P4" }, 0x1000, 4096, 1000000, 1024 },
};

static struct {
	struct ArcNec v30, v20;
	struct Arc68k m68000[2];
	struct ArcZ80 z80, road;
	struct ArcClock clocks[4], okiClock;
	struct Ym2151 fm;
	struct Oki6295 oki;
	struct Adc0808 adc;
	struct ArcPpi ppi;
	struct Cxd1095 io[2];
	uint16_t ram[2][WORDS];      // the 68000s' own; the V30's is in the first
	uint16_t maps[2][WORDS];
	uint16_t shared[SHARED], list[LIST], controls[CONTROLS], colors[COLORS];
	uint16_t ground[WORDS];      // what the road is made of
	uint16_t turns[12], scrolls[2], registers[8];
	uint16_t control, last, banks, mixing, roadLine, roadSwitch;
	uint8_t letters[LETTERS], scenery[LETTERS];
	uint8_t soundRam[SOUND_RAM], roadRam[SOUND_RAM];
	uint8_t crt[CRT], crtAt, turn, latch;
	uint8_t roadReset, roadOff;
	uint8_t asks[2];             // the 68000s' interrupt lines
	uint8_t late;
	uint8_t spare[6];
} board;
static uint8_t kept[0x4000];
static struct {
	const struct Machine* machine;
	const uint32_t* port[9];
	struct Tzbx15 objects;
	struct Oki6295Rom voice;
	const uint8_t *master, *slave, *sound, *letters;
	uint16_t* tiles;             // each dot's color, and 100h for one that covers what is behind
	uint32_t colors[COLORS];
} hw;
static struct Arc68kBus bus68000[2];
static struct ArcNecBus busV30, busV20;
static struct ArcZ80Bus busZ80, busRoad;
static struct ArcStream fm, voice;
static uint8_t shadow[WIDTH * HEIGHT];

static uint8_t port(unsigned n) {
	return (uint8_t) *hw.port[n];
}

static bool twoOf68000(void) {
	return hw.machine->kind >= CYCLES;
}

// --- The sound: in the YM2151's clocks, which are the Z80's and every second one of the V20's ---

static int64_t fmNow(void) {
	return hw.machine->kind == HELICOPTER ? arcNecNow() / 2 : arcZ80Now();
}

static void fmLook(int64_t now) {
	bool const asks = ym2151Irq(&board.fm, now);
	int64_t const next = asks ? INT64_MAX : ym2151Next(&board.fm);  // (once it asks it does until a write to it)
	board.v20.irq = board.z80.irq = asks;
	board.z80.event = next, board.v20.event = next > INT64_MAX / 4 ? INT64_MAX : 2 * next;
}

static void fmEventZ80(int64_t now) {
	fmLook(now);
}

static void fmEventV20(int64_t now) {
	fmLook(now / 2);
}

static uint8_t fmRead(unsigned n) {
	return ym2151Read(&board.fm, n, fmNow());
}

static void fmWrite(unsigned n, uint8_t data) {
	ym2151To(&board.fm, fmNow(), &fm);
	ym2151Write(&board.fm, n, data);
	fmLook(fmNow());
}

static void okiTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voice, arcCycles(&board.okiClock, ticks), &voice);
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.clocks[CPU_SOUND], hw.machine->kind == HELICOPTER ? arcNecNow() : arcZ80Now());
}

static uint8_t okiRead(void) {
	okiTo(soundTicks());
	return oki6295Read(&board.oki);
}

static void okiWrite(uint8_t data) {
	okiTo(soundTicks());
	oki6295Write(&board.oki, &hw.voice, data);
}

static uint8_t z80Read(uint16_t at) {
	if (at < 0xE000) {
		return hw.sound[at];
	} else if (at < 0xFFF0) {
		return board.soundRam[at & 0x1FFF];
	} else if (at < 0xFFF2) {
		return fmRead(at & 1);
	} else if (at == 0xFFF4) {
		return twoOf68000() ? (uint8_t) ~okiRead() : okiRead();
	} else if (twoOf68000()) {
		return at == 0xFFFC ? board.latch : 0;
	} else if (at >= 0xFFF8 && at < 0xFFFC) {
		return arcPpiRead(&board.ppi, at & 3, (at & 3) < 2 ? port(1 + (at & 3)) : 0);
	}
	return at == 0xFFFC ? port(3) : 0;
}

static void z80Write(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xFFF0) {
		board.soundRam[at & 0x1FFF] = data;
	} else if (at == 0xFFF0 || at == 0xFFF1) {
		fmWrite(at & 1, data);
	} else if (at == 0xFFF4) {
		okiWrite(data);
	} else if (at >= 0xFFF8 && at < 0xFFFC && !twoOf68000()) {
		arcPpiWrite(&board.ppi, at & 3, data);
	}
}

static uint8_t noPort(uint16_t at) {
	(void) at;
	return 0;
}

static void noPortWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// Input 4 is a trimmer, the other ones not named are at ground.
static uint8_t adcLevel(unsigned n) {
	return n == 0 ? port(2) : n == 1 ? port(3) : n == 4 ? (uint8_t) (2.55 * (100 - port(4))) : n == 5 ? port(5) : 0;
}

static uint8_t v20Bus(uint32_t at, bool own) {
	if (at < SOUND_RAM) {
		return board.soundRam[at];
	} else if (at >= 0xF0000) {
		return hw.sound[at & 0xFFFF];
	} else if (at >= 0x4000 && at < 0x4004) {
		return arcPpiRead(&board.ppi, at & 3, 0);
	} else if (at == 0x6000 || at == 0x6001) {
		return (uint8_t) (*hw.port[1] >> (at & 1 ? 8 : 0));
	} else if (own && (at == 0x8000 || at == 0x8001)) {
		return fmRead(at & 1);
	} else if (own && at == 0xA000) {
		return okiRead();
	} else if (own && at >= 0xE000 && at < 0xE008) {
		if (board.adc.busy && arcNecNow() >= board.adc.done) {
			adc0808Done(&board.adc, adcLevel(board.adc.input));
		}
		return adc0808Read(&board.adc);
	}
	return 0;
}

static uint16_t v20Read(uint32_t at, uint16_t mask) {
	(void) mask;
	return v20Bus(at, true);
}

static void v20Write(uint32_t at, uint16_t data, uint16_t mask) {
	(void) mask;
	if (at >= 0x4000 && at < 0x4004) {
		arcPpiWrite(&board.ppi, at & 3, (uint8_t) data);
	} else if (at == 0x8000 || at == 0x8001) {
		fmWrite(at & 1, (uint8_t) data);
	} else if (at == 0xA000) {
		okiWrite((uint8_t) data);
	} else if (at >= 0xE000 && at < 0xE008) {
		adc0808Start(&board.adc, at & 7, arcNecNow(), ADC0808_CLOCKS * 8);
	}
}

// --- What the boards' processors share ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void crtWrite(unsigned n, uint8_t data) {
	if (!n) {
		board.crtAt = data & 0x3F;
	} else if (board.crtAt < CRT) {
		board.crt[board.crtAt] = data;
	}
}

static void asksLook(unsigned n) {
	unsigned level = 7;
	while (level && !(board.asks[n] >> level & 1)) {
		level--;
	}
	arc68kIrq(&board.m68000[n], (int) level);
}

static void askSet(unsigned n, unsigned level, bool on) {
	board.asks[n] = (uint8_t) (on ? board.asks[n] | 1u << level : board.asks[n] & ~(1u << level));
	asksLook(n);
}

// The V30 looks into the 68000's RAM, or an eighth of its ROM.
static uint16_t* window(uint32_t at) {
	unsigned const n = at >> 1 & 0x7FFF;
	return (board.control & 0x1F) == 0x18 ? &board.shared[n % SHARED] : (uint16_t*) hw.slave + n + (board.control & 7) * 0x8000;
}

// --- The helicopter's V30 and 68000 ---

static void roadHold(void) {
	board.road.held = board.roadReset || board.roadOff;
}

static uint16_t flyRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0x10000 && at < 0x20000) {
		unsigned const bank = board.control & 0xE0;
		return 0xFF00 | v20Bus((at >> 1 & 0x7FFF) + (bank == 0xE0 ? 0xF8000 : bank == 0xC0 ? 0xF0000 : 0), false);
	} else if (at >= 0x20000 && at < 0x30000) {
		return *window(at);
	}
	return at == 0xF000 ? (uint16_t) *hw.port[0] : at == 0xF800 ? board.control : 0;
}

static void flyWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x10000 && at < 0x20000) {
		if (mask & 0xFF && (at >> 1 & 0x7FFF) < SOUND_RAM) {
			board.soundRam[at >> 1 & 0x1FFF] = (uint8_t) data;
		}
	} else if (at >= 0x20000 && at < 0x30000) {
		put(&board.shared[at >> 1 & (SHARED - 1)], data, mask);
	} else if ((at == 0xE800 || at == 0xE802) && mask & 0xFF) {
		crtWrite(at >> 1 & 1, (uint8_t) data);
	} else if (at == 0xF800) {
		put(&board.control, data, mask);
		board.roadOff = board.control & 0x7F00 ? 0 : board.roadOff;
		roadHold();
		board.m68000[0].held = board.control >> 4 & 1;
		board.v20.held = board.control >> 7 & 1;
	}
}

static uint16_t flyLow(uint32_t at, uint16_t mask) {
	(void) mask;
	return at >= 0x9A000 && at < 0x9A200 ? board.controls[at >> 1 & 0xFF] : at >= 0xE0000 && at < 0xE8000 ? board.roadRam[at >> 1 & 0x1FFF] : 0;
}

static void flyLowWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x9A000 && at < 0x9A200) {
		put(&board.controls[at >> 1 & 0xFF], data, mask);
	} else if (at == 0xA0000) {
		board.turns[board.turn] = data;
		board.turn = (uint8_t) ((board.turn + 1) % 12);
	} else if (at == 0xB0000) {
		board.roadOff = data >> 1 & 1;
		roadHold();
	} else if (at >= 0xE0000 && at < 0xE8000) {
		board.roadRam[at >> 1 & 0x1FFF] = (uint8_t) data;
	}
}

static void roadTaken(void) {
	board.road.irq = 0;
}

static void roadStart(void) {            // the 68000's RESET instruction
	arcZ80Reset(&board.road);
	board.roadReset = 0;
	roadHold();
}

// --- The cars' ---

static uint8_t* picture(uint32_t at) {
	unsigned const n = at >> 1 & 0x7FFF;
	return board.control & 0x200 ? &board.scenery[(n + ((board.control & 0x6000u) << 2)) % LETTERS] : &board.letters[n + (board.control >> 10 & 3) * 0x8000];
}

static uint16_t carsRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0x10000 && at < 0x20000) {
		unsigned const n = (at >> 1 & 0x7FFF) + (board.control & 0x20 ? 0x8000 : 0);
		return 0xFF00 | (n < 0xE000 ? hw.sound[n] : n < 0xFFF0 ? board.soundRam[n & 0x1FFF] : 0);
	} else if (at >= 0x20000 && at < 0x30000) {
		return *window(at);
	} else if (at >= 0x30000 && at < 0x40000) {
		return *picture(at);
	} else if (at >= 0xF000 && at < 0x10000) {
		uint16_t const color = board.colors[at >> 2 & 0x3FF];
		return at & 2 ? color & 0xFF : color >> 8;
	}
	return at == 0xD000 ? (uint16_t) *hw.port[0] : at >= 0xD400 && at < 0xD410 ? board.registers[at >> 1 & 7] : 0;
}

static void carsWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x10000 && at < 0x20000) {
		unsigned const n = (at >> 1 & 0x7FFF) + (board.control & 0x20 ? 0x8000 : 0);
		if (mask & 0xFF && n >= 0xE000 && n < 0xFFF0) {
			board.soundRam[n & 0x1FFF] = (uint8_t) data;
		}
	} else if (at >= 0x20000 && at < 0x30000) {
		put(&board.shared[at >> 1 & (SHARED - 1)], data, mask);
	} else if (at >= 0x30000 && at < 0x40000) {
		if (mask & 0xFF) {
			*picture(at) = (uint8_t) data;
		}
	} else if (at >= 0xF000 && at < 0x10000) {
		if (mask & 0xFF) {
			put(&board.colors[at >> 2 & 0x3FF], (uint16_t) ((data & 0xFF) * 0x101), at & 2 ? 0xFF : 0xFF00);
		}
	} else if (at >= 0xD400 && at < 0xD410) {
		put(&board.registers[at >> 1 & 7], data, mask);
	} else if (at == 0xD800 || at == 0xDC00) {
		put(&board.scrolls[at >> 10 & 1], data, mask);
	} else if ((at == 0xC000 || at == 0xC002) && mask & 0xFF) {
		crtWrite(at >> 1 & 1, (uint8_t) data);
	} else if (at == 0xE000) {
		put(&board.control, data, mask);
		board.m68000[0].held = board.control >> 4 & 1;
		board.z80.held = board.control >> 2 & 1;
		if (!((board.control | board.last) & 8)) {
			askSet(0, 4, true);
		}
		board.last = board.control;
	}
}

// The road: 800h words each of what every line has, of the dots, and of the colors
static uint16_t carsLow(uint32_t at, uint16_t mask) {
	(void) mask;
	return at >= 0x9A000 && at < 0x9A200 ? board.controls[at >> 1 & 0xFF] : at == 0xD0000 ? board.roadLine : at == 0xE0000 ? board.roadSwitch : 0;
}

static void carsLowWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x9A000 && at < 0x9A200) {
		put(&board.controls[at >> 1 & 0xFF], data, mask);
	} else if (at == 0xD0000) {
		put(&board.roadLine, data, mask);
	} else if (at == 0xE0000) {
		put(&board.roadSwitch, data, mask);
		askSet(0, 4, false);
	}
}

static uint8_t v30Vector(void) {
	return V30_VECTOR;
}

static void v30Look(bool blank) {
	board.v30.irq = blank;
}

// --- The two 68000s ---

static uint64_t ticks68000(void) {
	return arcTicks(&board.clocks[CPU_68000], arc68kNow());
}

static uint16_t pairRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >= 0x0B9000 && at < 0x0B9010) {
		unsigned const n = at >> 1 & 7;
		return cxd1095Read(&board.io[0], n, n && n < 5 ? port(n - 1) : 0xFF);
	} else if (at >= 0x0BA000 && at < 0x0BA010) {
		unsigned const n = at >> 1 & 7;
		return cxd1095Read(&board.io[1], n, n < 4 ? port(n + 4) : 0xFF);
	}
	return at >= 0x0CA000 && at < 0x0CA200 ? board.controls[at >> 1 & 0xFF] : 0;
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.clocks[CPU_SOUND], ticks);
	if (hw.machine->kind == HELICOPTER) {
		arcNecRun(&board.v20, &busV20, until);
	} else {
		arcZ80Run(&board.z80, &busZ80, until);
	}
}

static void pairWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x0CA000 && at < 0x0CA200) {
		put(&board.controls[at >> 1 & 0xFF], data, mask);
	} else if (at == 0x0A4000) {
		put(&board.banks, data, mask);
	} else if (at == 0x0A6000) {
		put(&board.mixing, data, mask);
	} else if (at == 0x0B8000 && mask & 0xFF00) {
		soundTo(ticks68000());
		board.latch = (uint8_t) (data >> 8);
		board.z80.nmi |= 1;
	} else if (!(mask & 0xFF)) {
		return;
	} else if (at == 0x0AC000 || at == 0x0AC002) {
		crtWrite(at >> 1 & 1, (uint8_t) data);
	} else if (at >= 0x0B9000 && at < 0x0B9010) {
		cxd1095Write(&board.io[0], at >> 1 & 7, (uint8_t) data);
	} else if (at >= 0x0BA000 && at < 0x0BA010) {
		cxd1095Write(&board.io[1], at >> 1 & 7, (uint8_t) data);
		board.m68000[1].held = cxd1095Pins(&board.io[1], 4) >> 2 & 1;
	}
}

static void taken0(int level) {
	askSet(0, (unsigned) level, twoOf68000() || hw.machine->kind == HELICOPTER ? false : board.asks[0] >> level & 1);
}

static void taken1(int level) {
	askSet(1, (unsigned) level, false);
}

// --- The pictures ---

static struct Tzbx15Screen const* screen(void) {
	static struct Tzbx15Screen s = { .width = WIDTH, .height = HEIGHT, .shadow = shadow };
	s.picture = arcPicture;
	return &s;
}

static void objects(bool shadows, unsigned from) {
	tzbx15Draw(&hw.objects, screen(), board.list + (board.controls[from] & SWITCHED ? LIST_BANK : 0), shadows ? NULL : hw.colors + hw.machine->objectColors);
}

static void fill(uint32_t color) {
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = color;
	}
	memset(shadow, 0, sizeof(shadow));
}

static void letters(const uint8_t* shapes, unsigned columns, unsigned scrollY, unsigned colors) {
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++, to++) {
			unsigned const across = x + 24, down = y + scrollY, letter = board.maps[0][(down >> 3 & 63) * columns + (across >> 3 & (columns - 1))];
			const uint8_t* const row = shapes + (letter & 0xFFF) * 8 + (down & 7);
			unsigned const bit = ~across & 7, dot = (row[0x10000] >> bit & 1) << 2 | (row[0x8000] >> bit & 1) << 1 | (row[0] >> bit & 1);
			*to = dot ? hw.colors[colors + (letter >> 12) * 8 + dot] : *to;
		}
	}
}

static void flyShow(void) {
	int const from = -(int16_t) board.turns[1] - 48;
	fill(0);
	objects(true, SWITCH);
	for (int y = 0; y < HEIGHT; y++) {       // the sky
		int const at = y + from;
		uint32_t const color = hw.colors[256 + (at < 0 ? 0 : at > 127 ? 127 : at)];
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[(unsigned) y * WIDTH + x] = color;
		}
	}
	tzbx15Shade(screen(), false);
	objects(false, 0x20);
	letters(hw.letters, 64, 0, 768);
}

static void hills(bool near) {
	unsigned const from = near ? board.scrolls[0] : board.registers[6], lines = near ? 64 : 128;
	int const top = 0x180 - (board.scrolls[1] & 0x1FF) + (near ? 64 : 0);
	for (unsigned y = 0; y < lines; y++) {
		const uint8_t* const row = board.scenery + 0x10000 + (near ? 0x8000 : 0) + y * 256;
		int const line = top + (int) y;
		for (unsigned x = 0; line >= 0 && line < HEIGHT && x < WIDTH; x++) {
			unsigned const at = (from + x) & 0x1FF, dot = row[at >> 1] >> (at & 1 ? 4 : 0) & 15;
			if (dot) {
				arcPicture[(unsigned) line * WIDTH + x] = hw.colors[(near ? 0x100 : 0x110) + dot];
			}
		}
	}
}

// Each line has four words: where the road begins, how far its dots are apart, and where its right half begins. Left of it, between the halves and right
// of it its edges go on.
static void roadDraw(void) {
	const uint16_t *const lines = board.ground + (board.roadSwitch & 0x10 ? 0x400 : 0), *const dots = board.ground + 0x800, *const sets = board.ground + 0x1000;
	int const first = 256 - (board.registers[5] >> 8) - board.roadLine;
	if (!(board.registers[1] & 1)) {
		return;
	}
	for (int y = first, n = 0; y < HEIGHT; y++, n++) {
		if (y < 0) {
			continue;
		}
		const uint16_t* const line = lines + (y * 4 & 0x3FF);
		int const step = (line[1] << 8 | line[1] >> 8) & 0xFFFF, left = -(int16_t) line[0], right = -(int16_t) line[2];
		const uint32_t* const colors = hw.colors + 256 + 16 * (4 + (sets[n / 8 & 0x7FF] >> n % 8 & 1));
		uint32_t* const to = arcPicture + y * WIDTH;
		int const start = step ? (left * 256 + 0x80) / step : 0;
		int x = 0, at = start < 0 ? -step * start : 0;
		for (; x < start && x < WIDTH; x++) {
			to[x] = colors[dots[0] & 15];
		}
		for (x = start < 0 ? 0 : start; x < WIDTH && at >> 11 < 0x80; x++, at += step) {
			to[x] = colors[dots[at >> 11 & 0x7F] & 15];
		}
		int const middle = x, end = middle + (step ? (right * 256 + 0x80) / step : 0) - 128;
		for (; x < WIDTH && x < end; x++) {
			to[x] = colors[32 + (dots[0x80] & 15)];
		}
		at = end < 0 ? -step * middle : end < x ? step * (x - end) : 0;
		for (; x < WIDTH; x++, at += step) {
			to[x] = colors[32 + (dots[0x200 + (at >> 11 > 0x7F ? 0x7F : at >> 11 & 0x7F)] & 15)];
		}
	}
}

static void carsShow(void) {
	unsigned const start = (board.crt[12] << 8 | board.crt[13]) & 0x3FFF, down = start >> 4 | board.crt[29];
	bool const behind = board.control & 0x80;
	fill(hw.colors[384]);
	objects(true, SWITCH);
	hills(false);
	hills(true);
	roadDraw();
	tzbx15Shade(screen(), false);
	if (behind) {
		letters(board.letters, 128, down, 0);
	}
	objects(false, SWITCH);
	if (!behind) {
		letters(board.letters, 128, down, 0);
	}
}

// A map's 200h first words are, for each line, how far it is scrolled to the left and up; the word after those says which page it starts from.
static void mapDraw(unsigned n, unsigned level) {
	bool const cycles = hw.machine->kind == CYCLES, road = cycles && n == 1, narrow = cycles && !road;
	const uint16_t *const map = board.maps[n >> 1 ^ 1], *const across = map + (n & 1 ? 0 : 0x200), *const down = across + 0x100;
	unsigned const columns = narrow ? 64 : 128, rows = narrow ? 512 : 256;
	int const page = cycles && n == 0 ? 0x100 : 0x200;
	uint32_t* to = arcPicture;
	for (int y = 0; y < HEIGHT; y++) {
		unsigned const word = down[across[0] & 0x1000 ? 0 : y], set = (n ? 4 : 0) | (road && word & 0x8000 ? word >> 13 & 3 : 0);
		unsigned const left = (across[across[0] & 0x2000 ? 0 : y] & 0x7FF) + (n ? 8 : 16);
		int line = (int) (word & 0x7FF) + y;
		line -= line - down[0xFF] >= page && !(word & (road ? 0x8800 : 0x800)) ? page : 0;
		const uint16_t* const row = map + ((unsigned) line >> 3 & (rows - 1)) * columns;
		for (unsigned x = 0; x < WIDTH; x++, to++) {
			unsigned const at = left + x, tile = row[at >> 3 & (columns - 1)];
			if (tile >> 15 != level) {
				continue;
			}
			unsigned const shape = (tile & 0x3FF) | (board.banks >> (tile >> 10 & 3) * 4 & 15u) << 10;
			unsigned const dot = hw.tiles[shape << 6 | ((unsigned) line & 7) << 3 | (at & 7)];
			*to = dot & 0x100 || tile & 0x4000 ? hw.colors[(set | (tile >> 12 & 3)) << 8 | (dot & 0xFF)] : *to;
		}
	}
}

static void pairShow(void) {
	fill(hw.colors[0]);
	objects(true, SWITCH);
	for (unsigned n = 4; n--;) {
		mapDraw(n, 0);
	}
	tzbx15Shade(screen(), board.mixing & 1);
	objects(false, SWITCH);
	for (unsigned n = 4; n--;) {
		mapDraw(n, 1);
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const color = board.colors[i], r = color >> 10 & 31, g = color >> 5 & 31, b = color & 31;
		hw.colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	switch (hw.machine->kind) {
	case HELICOPTER: flyShow(); break;
	case CARS: carsShow(); break;
	default: pairShow(); break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const percent = (uint64_t) arcCpuPercent;
	arcClockRate(&board.clocks[CPU_V30], 8000000 / 100 * percent, HERTZ);
	arcClockRate(&board.clocks[CPU_68000], percent, 4 * 100);
	arcClockRate(&board.clocks[CPU_SOUND], hw.machine->kind == HELICOPTER ? 2 * SOUND_HERTZ : SOUND_HERTZ, HERTZ);
	arcClockRate(&board.clocks[CPU_ROAD], percent, 8 * 100);
	arcClockRate(&board.okiClock, hw.machine->okiHertz, (uint64_t) HERTZ * oki6295Clocks(true));
}

static void stateLoaded(void) {
	clocksSet();
	arcNecLoaded(&board.v30, &busV30);
	arcNecLoaded(&board.v20, &busV20);
	for (unsigned i = 0; i < 2; i++) {
		arc68kLoaded(&board.m68000[i]);
	}
	arcZ80Loaded(&board.z80);
	arcZ80Loaded(&board.road);
	ym2151Loaded(&board.fm);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&voice);
	board.turn %= 12, board.roadReset &= 1, board.roadOff &= 1, board.late &= 1;
}

static void unload(void) {
	free(hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesMake(const struct ArcMemory* shapes, const struct ArcMemory* sets) {
	if (!shapes || shapes->size < 3 * MAP_TILES * 8 || !sets || sets->size < MAP_TILES * 8 || !(hw.tiles = malloc(MAP_TILES * 64 * sizeof(*hw.tiles)))) {
		return false;
	}
	for (unsigned i = 0; i < MAP_TILES * 64; i++) {
		const uint8_t* const row = shapes->data + i / 8;
		unsigned const bit = ~i & 7, dot = (row[2 * MAP_TILES * 8] >> bit & 1) << 2 | (row[MAP_TILES * 8] >> bit & 1) << 1 | (row[0] >> bit & 1);
		unsigned const color = sets->data[i / 64 * 8 | dot];
		hw.tiles[i] = (uint16_t) (color | (dot || color & 7 ? 0x100 : 0));
	}
	return true;
}

static void mapPair(void) {
	for (unsigned i = 0; i < 2; i++) {
		struct Arc68kBus* const b = &bus68000[i];
		b->readOther = pairRead, b->writeOther = pairWrite;
		arc68kMap(b, 0x000000, 0x00FFFF, board.ram[i], board.ram[i]);
		arc68kMap(b, 0x080000, 0x08FFFF, board.maps[0], board.maps[0]);
		arc68kMap(b, 0x090000, 0x09FFFF, board.maps[1], board.maps[1]);
		arc68kMap(b, 0x0C0000, 0x0C3FFF, board.list, board.list);
		arc68kMap(b, 0x0D0000, 0x0D3FFF, board.colors, board.colors);
		arc68kMap(b, 0x100000, 0x1FFFFF, hw.slave, NULL);
		arc68kMap(b, 0x200000, 0x3FFFFF, hw.master, NULL);
	}
	arc68kMap(&bus68000[0], 0x03E000, 0x03EFFF, board.ground, board.ground);
	arc68kMap(&bus68000[0], 0x040000, 0x04FFFF, board.ram[1], board.ram[1]);
	bus68000[0].acknowledge = taken0, bus68000[1].acknowledge = taken1;
}

static void mapV30(void) {
	bool const fly = hw.machine->kind == HELICOPTER;
	struct Arc68kBus* const b = &bus68000[0];
	busV30.kind = ARC_V30, busV30.readOther = fly ? flyRead : carsRead, busV30.writeOther = fly ? flyWrite : carsWrite, busV30.vector = v30Vector;
	arcNecMap(&busV30, 0x80000, 0xFFFFF, hw.master, NULL);
	if (fly) {
		arcNecMap(&busV30, 0x00000, 0x03FFF, board.ram[0], board.ram[0]);
		arcNecMap(&busV30, 0x04000, 0x07FFF, kept, kept);
		arcNecMap(&busV30, 0x08000, 0x08FFF, board.colors, board.colors);
		arcNecMap(&busV30, 0x0C000, 0x0DFFF, board.maps[0], board.maps[0]);
		busV20.kind = ARC_V20, busV20.readOther = v20Read, busV20.writeOther = v20Write, busV20.event = fmEventV20;
		arcNecMap(&busV20, 0x00000, 0x01FFF, board.soundRam, board.soundRam);
		arcNecMap(&busV20, 0xF0000, 0xFFFFF, hw.sound, NULL);
	} else {
		arcNecMap(&busV30, 0x00000, 0x07FFF, board.ram[0], board.ram[0]);
		arcNecMap(&busV30, 0x08000, 0x0BFFF, board.maps[0], board.maps[0]);
	}
	b->readOther = fly ? flyLow : carsLow, b->writeOther = fly ? flyLowWrite : carsLowWrite, b->acknowledge = taken0, b->resets = fly ? roadStart : NULL;
	arc68kMap(b, 0x00000, 0x7FFFF, hw.slave, NULL);
	arc68kMap(b, 0x80000, 0x83FFF, board.shared, board.shared);
	arc68kMap(b, 0x90000, 0x93FFF, board.list, board.list);
	if (fly) {
		arc68kMap(b, 0xD0000, 0xDFFFF, board.ground, board.ground);
	}
	for (unsigned i = 0; !fly && i < 3; i++) {
		arc68kMap(b, 0xA0000 + i * 0x10000, 0xA0FFF + i * 0x10000, board.ground + i * 0x800, board.ground + i * 0x800);
	}
}

static void watch(void) {
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram[0], hw.machine->kind == CARS ? 0x8000 : 0x4000, 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, 2 * SHARED, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.list, 2 * LIST, 0 };
	arcWatched[3] = (struct ArcWork) { board.soundRam, SOUND_RAM - 16, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.maps[0], hw.machine->kind == HELICOPTER ? 0x2000 : hw.machine->kind == CARS ? 0x4000 : 0x10000, 0 };
	if (twoOf68000()) {
		arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram[0]), 0x10000, 0 };
		arcWatched[1] = (struct ArcWork) { ARC_BIG(board.ram[1]), 0x10000, 0 };
		arcWatched[5] = (struct ArcWork) { (uint8_t*) board.maps[1], 0x10000, 0 };
		arcWatched[6] = (struct ArcWork) { (uint8_t*) board.colors, 0x4000, 0 };
	}
	arcWork = arcWatched[0];
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const master = arcMemory("master_rom"), *const slave = arcMemory("slave_rom"), *sound = arcMemory("audiocpu");
	const struct ArcMemory *const low = arcMemory("sprites:sprites_l"), *const high = arcMemory("sprites:sprites_h"), *const words = arcMemory("oki");
	const struct ArcMemory* const text = arcMemory("text");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	sound = sound ? sound : arcMemory("sound_rom");
	uint32_t const least = hw.machine && twoOf68000() ? 0x100000 : 0x80000;
	bool good = hw.machine && master && master->size >= (least == 0x80000 ? least : 2 * least) && slave && slave->size >= least && sound && sound->size >= 0x10000
		&& low && high && low->size == high->size && low->size >= 0xC0000 && words && words->size >= 0x40000;
	good = good && (!twoOf68000() || tilesMake(arcMemory("tilerom"), arcMemory("cw_tileclut")))
		&& (hw.machine->kind != HELICOPTER || (text && text->size >= 0x18000));
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 9; i++) {
		hw.port[i] = hw.machine->ports[i] ? arcPort(hw.machine->ports[i]) : NULL;
	}
	hw.master = master->data, hw.slave = slave->data, hw.sound = sound->data, hw.letters = text ? text->data : NULL;
	hw.objects = (struct Tzbx15) { { low->data, high->data }, low->size, hw.machine->objectSets };
	hw.voice = (struct Oki6295Rom) { .data = words->data, .size = 0x40000 };
	arcWordsToHost(slave->data, slave->size);

	memset(bus68000, 0, sizeof(bus68000));
	memset(&busV30, 0, sizeof(busV30)), memset(&busV20, 0, sizeof(busV20)), memset(&busZ80, 0, sizeof(busZ80)), memset(&busRoad, 0, sizeof(busRoad));
	busZ80.readOther = z80Read, busZ80.writeOther = z80Write, busZ80.in = noPort, busZ80.out = noPortWrite, busZ80.event = fmEventZ80;
	arcZ80Map(&busZ80, 0x0000, 0xDFFF, hw.sound, NULL);
	arcZ80Map(&busZ80, 0xE000, 0xFEFF, board.soundRam, board.soundRam);
	busRoad.readOther = noPort, busRoad.writeOther = noPortWrite, busRoad.in = noPort, busRoad.out = noPortWrite, busRoad.acknowledge = roadTaken;
	arcZ80Map(&busRoad, 0x0000, 0x1FFF, board.roadRam, board.roadRam);
	if (twoOf68000()) {
		arcWordsToHost(master->data, master->size);
		mapPair();
	} else {
		mapV30();
	}
	if (hw.machine->kind == HELICOPTER) {
		memset(kept, 0, sizeof(kept));
		arcKept = (struct ArcKept) { kept, sizeof(kept) };
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME;
	arcOutput.soundRate = (double) SOUND_HERTZ / YM2151_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	watch();
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	if (twoOf68000()) {
		memcpy(board.ram[0], hw.master, VECTORS);
		memcpy(board.ram[1], hw.slave, VECTORS);
		arc68kPower(&board.m68000[1], &bus68000[1]);
	} else {
		arcNecPower(&board.v30, &busV30);
	}
	arc68kPower(&board.m68000[0], &bus68000[0]);
	if (hw.machine->kind == HELICOPTER) {
		arcNecPower(&board.v20, &busV20);
		board.v20.vector = 0xFF;
	}
	arcZ80Power(&board.z80);
	arcZ80Power(&board.road);
	board.z80.vector = board.road.vector = 0xFF;
	board.roadReset = 1;
	roadHold();
	arcPpiReset(&board.ppi);
	ym2151Power(&board.fm);
	oki6295Power(&board.oki, true);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 0.45);
	arcStreamSet(&voice, (double) hw.machine->okiHertz / oki6295Clocks(true), arcOutput.soundRate, 0.75 * 16);
	fmLook(0);
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

static void blankStarts(void) {
	if (hw.machine->kind == HELICOPTER) {
		askSet(0, 4, true);
		board.road.irq = 1;
	} else if (twoOf68000()) {
		askSet(0, 5, true);
		askSet(1, 5, true);
	}
}

static void soundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const cycles = arcClockFrame(&board.clocks[CPU_SOUND], FRAME), clocks = hw.machine->kind == HELICOPTER ? cycles / 2 : cycles;
	ym2151To(&board.fm, clocks, &fm);
	okiTo(FRAME);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	ym2151Frame(&board.fm, clocks);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, FRAME));
	if (hw.machine->kind == HELICOPTER) {
		arcNecFrame(&board.v20, &busV20, 2 * clocks);
		board.adc.done -= board.adc.busy ? 2 * clocks : 0;
	} else {
		arcZ80Frame(&board.z80, clocks);
	}
	fmLook(0);
}

// From one blank's start to the next
static void frame(void) {
	bool const fly = hw.machine->kind == HELICOPTER, blank = !board.late;
	clocksSet();
	if (blank) {
		blankStarts();
	}
	board.late = 0;
	v30Look(blank);
	for (int32_t at = 0; at < FRAME;) {
		int32_t const end = at < BLANK && at + hw.machine->slice > BLANK ? BLANK : at + hw.machine->slice;
		at = end > FRAME ? FRAME : end;
		if (twoOf68000()) {
			arc68kRun(&board.m68000[0], &bus68000[0], arcCycles(&board.clocks[CPU_68000], (uint64_t) at));
			arc68kRun(&board.m68000[1], &bus68000[1], arcCycles(&board.clocks[CPU_68000], (uint64_t) at));
		} else {
			arcNecRun(&board.v30, &busV30, arcCycles(&board.clocks[CPU_V30], (uint64_t) at));
			arc68kRun(&board.m68000[0], &bus68000[0], arcCycles(&board.clocks[CPU_68000], (uint64_t) at));
		}
		soundTo((uint64_t) at);
		if (fly) {
			arcZ80Run(&board.road, &busRoad, arcCycles(&board.clocks[CPU_ROAD], (uint64_t) at));
		}
		if (at == BLANK) {
			v30Look(false);
		}
	}
	show();
	soundFrame();
	int64_t const cycles = arcClockFrame(&board.clocks[CPU_68000], FRAME);
	arc68kFrame(&board.m68000[0], cycles);
	if (twoOf68000()) {
		arc68kFrame(&board.m68000[1], cycles);
	} else {
		arcNecFrame(&board.v30, &busV30, arcClockFrame(&board.clocks[CPU_V30], FRAME));
	}
	if (fly) {
		arcZ80Frame(&board.road, arcClockFrame(&board.clocks[CPU_ROAD], FRAME));
	}
}

static void mode(void) {
}

const struct ArcBoard tatsumiBoard = { "Tatsumi's boards of 1988 to 1992", load, unload, power, frame, mode };
