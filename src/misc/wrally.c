/* Copyright (c) Manuel Abadia, Mike Coates, Nicola Salmoria, Miguel Angel Horna, Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/wrally.cpp, gaelco/gaelco_wrally_sprites.cpp and gaelco/blmbycar.cpp (BSD-3-Clause). */

// Gaelco's board of 1993, and another maker's that is much like it: a 68000, two maps of 64 by 32 tiles, objects that can also throw a shadow on what
// lies behind them, and an MSM6295. Gaelco's has a DS5002FP that does a part of the game's work in the RAM, and a cipher for the maps.

#include "wrally.h"
#include "gaelcrpt.h"
#include "../ds5002.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 2000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 12000000, HELPER_HERTZ = 12000000 / ARC_8051_DIVIDER,
	OKI_HERTZ = 1000000, MIX = 6, BANK = 0x10000, BANKED = 0x30000,                    // (the output's samples to one of the MSM6295's)
	WIDEST = 384, TALLEST = 256, RAM = 0x4000, MAP = 0x2000, OBJECTS = 0x1000, COLORS = 0x2000,
	ACROSS = 1024, DOWN = 512, STEP = 0x20,                                             // a map's dots; a tile's bit for the step it is in
	IO = 0x700000, THING = 0x200, FRONT = 0x100, SHADOW = 0x200, SHADES = 12, FROM_FRONT = 0x3700,
	TURN = 0x20, TAKE = 0x40, SHIFT = 0x80,                                             // of the latch
};
enum Kind { CIPHERED, WHEELED, PLAIN };
enum Layer { NEAR, FAR };

static struct {
	struct Arc68k cpu;
	struct Ds5002 helper;
	struct ArcClock clock, helperClock, okiClock;
	struct Oki6295 oki;
	struct GaelcoCipher cipher;
	uint16_t ram[RAM / 2], maps[2][MAP / 2], objects[OBJECTS / 2 * 2], shades[COLORS], more[MAP / 2];
	uint16_t regs[4];                              // the maps' places
	uint32_t random;
	uint8_t latch, bank;
	uint8_t wheels[2];                             // as they were when the program last had them taken, shifted as far as it has read them
	uint8_t shiftLast, toggled;
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	enum Kind kind;
	const uint32_t *port[5], *wheel[2];
	struct ArcTiles tiles;
	struct Oki6295Rom samples;
	unsigned left, top, width, height;
} hw;
static struct Arc68kBus bus;
static struct ArcStream said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The DS5002FP ---

static void helperTo(uint64_t ticks) {
	ds5002To(&board.helper, arcCycles(&board.helperClock, ticks));
}

static uint8_t helperRead(uint16_t at) {
	return (uint8_t) (board.ram[(at & (RAM - 1)) / 2] >> (at & 1 ? 0 : 8));
}

static void helperWrite(uint16_t at, uint8_t data) {
	uint16_t* const to = &board.ram[(at & (RAM - 1)) / 2];
	*to = (uint16_t) (at & 1 ? (*to & 0xFF00) | data : (*to & 0x00FF) | data << 8);
}

// --- The 68000's bus ---

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.samples, arcCycles(&board.okiClock, ticks), &said);
}

static void bankSet(void) {
	board.oki.bank = (board.bank * (uint32_t) BANK - BANKED) & (hw.samples.size - 1);
}

static uint16_t inputRead(unsigned n) {            // of the five words
	uint16_t const data = hw.port[n] ? (uint16_t) *hw.port[n] : 0;
	if (hw.kind == CIPHERED) {
		return n == 4 ? (uint16_t) ((data & ~0x000Cu) | (board.wheels[0] >> 7) << 2 | (board.wheels[1] >> 7) << 3) : data;
	} else if (n == 2 && hw.kind == WHEELED) {
		return (uint16_t) (data << 8 | 0xFF);
	} else if (n == 4 && hw.kind == WHEELED) {     // (the program waits for one bit to change: what it is isn't known)
		board.random = 1664525 * board.random + 1013904223;
		return (uint16_t) ((board.wheels[0] >> 7) << 2 | (board.random >> 16 & 8));
	} else if (n == 4) {
		return board.toggled ^= 8;
	}
	return data;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - 0xFEC000 < RAM) {                     // (only where it is shared)
		helperTo(now());
		return board.ram[(at - 0xFEC000) / 2];
	} else if (at - 0x108000 < 8 && hw.kind == CIPHERED) {
		return board.regs[at >> 1 & 3];
	} else if (at - IO < 10) {
		return inputRead((at - IO) / 2);
	} else if (at == IO + 14 && mask & 0xFF) {
		saidTo(now());
		return oki6295Read(&board.oki);
	}
	return 0;
}

static void latchBit(unsigned n, bool on) {
	uint8_t const before = board.latch;
	board.latch = (uint8_t) ((before & ~(1u << n)) | (unsigned) on << n);
	uint8_t const fell = before & (uint8_t) ~board.latch;
	if (n < 2) {
		arcCoinLocks(1u << n, on ? 0 : 1u << n);
	}
	for (unsigned i = 0; i < 2; i++) {
		board.wheels[i] = fell & TAKE ? (uint8_t) *hw.wheel[i] : fell & SHIFT ? (uint8_t) (board.wheels[i] << 1) : board.wheels[i];
	}
}

static void ioWrite(uint32_t at, uint8_t data) {   // (from IO on; the lower byte)
	if (at == 12) {
		saidTo(now());
		board.bank = data & 15;
		bankSet();
	} else if (at == 14) {
		saidTo(now());
		oki6295Write(&board.oki, &hw.samples, data);
	} else if (hw.kind == CIPHERED && (at & 15) == 10 && at < 0x80) {
		latchBit(at >> 4, data & 1);
	} else if (hw.kind == WHEELED && at == 0x6A) {
		board.wheels[0] = (uint8_t) *hw.wheel[0];
	} else if (hw.kind == WHEELED && at == 0x7A) {
		board.wheels[0] = (uint8_t) (board.wheels[0] << (board.shiftLast == 0xFF && !data));
		board.shiftLast = data;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	uint16_t* to = NULL;
	at &= 0xFFFFFE;
	if (at - 0xFEC000 < RAM) {
		helperTo(now());
		to = &board.ram[(at - 0xFEC000) / 2];
	} else if (at - (hw.kind == CIPHERED ? 0x108000 : 0x10C000) < 8) {
		to = &board.regs[at >> 1 & 3];
	} else if (hw.kind == CIPHERED && at - 0x100000 < 2 * MAP) {
		data = mask == 0xFFFF ? data : mask == 0xFF ? (uint16_t) ((data & 0xFF) * 0x101) : (uint16_t) ((data >> 8) * 0x101);
		data = gaelcoPlain(&board.cipher, 0x1F, 0x522A, at, data, arc68kNow());
		to = &board.maps[at >> 13 & 1][(at & (MAP - 1)) / 2];
	} else if (at - IO < 0x100 && mask & 0xFF) {
		ioWrite(at - IO, (uint8_t) data);
	}
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// A line of a map: a dot is its color's number, with bit 15 where its tile lies in the upper step
static void mapLine(enum Layer n, unsigned line, uint16_t* out) {
	bool const ciphered = hw.kind == CIPHERED, turned = board.latch & TURN;
	const uint16_t* const regs = board.regs + (n == NEAR ? 0 : 2);
	unsigned const x = regs[1] + (n == FAR ? 0u : ciphered ? 4u : 5u) + hw.left;
	unsigned const y = (regs[0] + line + (n == NEAR && !ciphered ? 1 : 0) - (turned ? 248u : 0u)) & (DOWN - 1);
	const uint16_t* const row = board.maps[n] + (turned ? 31 - y / 16 : y / 16) * 128;
	for (unsigned to = 0; to < hw.width;) {
		unsigned const at = (x + to) & (ACROSS - 1);
		const uint16_t* const cell = row + (turned ? 63 - at / 16 : at / 16) * 2;
		unsigned const code = ciphered ? cell[0] & 0x3FFF : cell[0], base = (cell[1] & 31) << 4 | (cell[1] & STEP ? 0x8000 : 0);
		bool const flipX = (cell[1] >> 6 & 1) != turned, flipY = (cell[1] >> 7 & 1) != turned;
		const uint8_t* const dots = hw.tiles.dots + (size_t) (code % hw.tiles.count) * 256 + (flipY ? 15 - (y & 15) : y & 15) * 16;
		for (unsigned i = at & 15; i < 16 && to < hw.width; i++, to++) {
			out[to] = (uint16_t) (base + dots[flipX ? 15 - i : i]);
		}
	}
}

struct Thing {
	unsigned x, y, tile, color, turned;
	bool shadow, front;
};

// False behind the last one. (Whether an object lies in front is a guess of MAME's for the first board.)
static bool thingAt(const uint16_t* o, struct Thing* t) {
	if (hw.kind == CIPHERED) {
		*t = (struct Thing) { o[2] & 0x3FF, (240 - (o[0] & 0xFF)) & 0xFF, o[3] & 0x3FFF, o[2] >> 10 & 15, o[0] >> 14, o[2] >> 14 & 1, false };
		t->front = t->tile >= FROM_FRONT, t->y += board.latch & TURN ? 248 : 0;
		return true;
	}
	*t = (struct Thing) { o[3] & 0x3FF, 0xF0 - (o[0] & 0xFF) + (o[0] & 0x100), o[1] & 0x3FFF, o[2] & 15, o[2] >> 14, o[3] >> 14 & 1, !(o[2] & 8) };
	return !(o[0] & 0x8000);
}

// The objects: a dot is its color's number, whether it lies in front, whether a shadow is on it, and which of eight
static void thingsDraw(uint16_t* dots) {
	memset(dots, 0, sizeof(uint16_t) * WIDEST * TALLEST);
	for (unsigned i = 3; i < OBJECTS / 2 - 3; i += 4) {
		struct Thing t;
		if (!thingAt(board.objects + i, &t)) {
			break;
		}
		const uint8_t* const from = hw.tiles.dots + (size_t) (t.tile % hw.tiles.count) * 256;
		for (unsigned j = 0; j < 16; j++) {
			unsigned const row = ((t.y + j) & (DOWN - 1)) - hw.top;
			const uint8_t* const line = from + (t.turned & 2 ? 15 - j : j) * 16;
			for (unsigned k = 0; k < 16 && row < hw.height; k++) {
				unsigned const pen = line[t.turned & 1 ? 15 - k : k], column = ((t.x + k - 15) & (ACROSS - 1)) - hw.left;
				if (column >= hw.width) {
					continue;
				}
				uint16_t* const dot = &dots[row * WIDEST + column];
				if (!t.shadow) {
					*dot = pen ? (uint16_t) (pen | t.color << 4 | (t.front ? FRONT : 0)) : *dot;
				} else if (pen >= 8) {             // (one that falls on an object lies where that does)
					*dot = (uint16_t) ((*dot ? *dot : t.front ? FRONT : 0) | (pen - 8) << SHADES | SHADOW);
				}
			}
		}
	}
}

static inline unsigned thingOn(unsigned dot, unsigned thing) {
	unsigned const shade = thing & SHADOW ? thing >> SHADES << 10 : 0;
	return (thing & SHADOW && !(thing & 0xFF) ? dot & 0x3FF : (thing & 0xFF) + THING) + shade;
}

static void show(void) {
	static uint16_t things[WIDEST * TALLEST];
	uint32_t colors[COLORS];
	bool const ciphered = hw.kind == CIPHERED;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i];
		colors[i] = ((raw >> 4 & 15) << 16 | (raw & 15) << 8 | (raw >> 8 & 15)) * 0x11;
	}
	thingsDraw(things);
	for (unsigned y = 0; y < hw.height; y++) {
		uint16_t near[WIDEST], far[WIDEST];
		mapLine(NEAR, y + hw.top, near);
		mapLine(FAR, y + hw.top, far);
		for (unsigned x = 0; x < hw.width; x++) {
			bool const edge = arcMameLike && (x == hw.width - 1 || y == hw.height - 1);  // (where MAME forgets the objects)
			unsigned const n = near[x], f = far[x], s = edge ? 0 : things[y * WIDEST + x], pen = n & 15;
			bool const nearUp = n >> 15, farUp = f >> 15;
			unsigned dot = f & 0x1FF;
			if (ciphered) {                        // the upper step's dots from 8 on lie over the objects that aren't in front
				bool const over = pen && nearUp;
				dot = pen && !(farUp && f & 15 && !nearUp) ? n & 0x1FF : dot;
				if (s && !(s & FRONT) && !(over && pen >= 8)) {
					dot = thingOn(dot, s);
				}
				dot = s & FRONT ? thingOn(dot, s) : dot;
			} else {                               // all of the upper step does
				dot = pen && (nearUp || !farUp) ? n & 0x1FF : dot;
				if (s && (s & FRONT || !(farUp || (pen && nearUp)))) {
					dot = thingOn(dot, s);
				}
			}
			arcPicture[y * arcOutput.width + x] = colors[dot];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockRate(&board.helperClock, HELPER_HERTZ, BASE_HERTZ);
	arcClockRate(&board.okiClock, OKI_HERTZ, (uint64_t) BASE_HERTZ * oki6295Clocks(true));
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	ds5002Loaded(&board.helper);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&said);
	board.bank &= 15, board.late &= 1, board.toggled &= 8;
	bankSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	bool const ciphered = !strcmp(machine, "wrally"), wheeled = !strcmp(machine, "blmbycar");
	hw.kind = ciphered ? CIPHERED : wheeled ? WHEELED : PLAIN;
	const struct ArcMemory* const gfx = arcMemory(ciphered ? "gfx" : "sprites");
	uint32_t const half = gfx ? (uint32_t) (gfx->size / 2) * 8 : 0;                     // in bits
	struct ArcLayout tiles = { 16, 16, 4, half / 512, ciphered ? 512 : 256, { half + 8, half, 8, 0 }, { 0 }, { 0 } };
	if (!ciphered) {
		tiles.plane[0] = half / 2 * 3, tiles.plane[1] = half, tiles.plane[2] = half / 2;
	}
	for (unsigned i = 0; i < 16; i++) {
		tiles.x[i] = i < 8 ? i : (ciphered ? 256 : 128) + i - 8, tiles.y[i] = i * (ciphered ? 16 : 8);
	}
	if (!(ciphered || wheeled || !strcmp(machine, "watrball")) || !program || program->size < 0x100000 || !voices || !arcTilesLoad(&hw.tiles, gfx, &tiles)
			|| (ciphered && !ds5002Load("gaelco_ds5002fp:sram", "gaelco_ds5002fp:mcu:internal", helperRead, helperWrite))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.left = ciphered ? 8 : 0, hw.top = wheeled ? 0 : 16, hw.width = ciphered ? 368 : 384, hw.height = ciphered ? 232 : wheeled ? 256 : 240;
	hw.samples = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, BANKED };
	hw.port[0] = arcPort("DSW"), hw.port[1] = arcPort("P1_P2");
	if (ciphered) {
		hw.port[2] = arcPort("WHEEL"), hw.port[4] = arcPort("SYSTEM"), hw.wheel[0] = arcPort("ANALOG0"), hw.wheel[1] = arcPort("ANALOG1");
	} else if (wheeled) {
		hw.port[2] = arcPort("OPT_WHEEL"), hw.port[3] = arcPort("UNK"), hw.wheel[0] = arcPort("POT_WHEEL");
	}
	arcWordsToHost(program->data, program->size);
	if (!strcmp(arcGame.set->init, "init_blmbycar")) {
		uint16_t* const words = (uint16_t*) program->data;
		for (size_t i = 0; i < program->size / 2; i++) {
			words[i] = (uint16_t) ((words[i] & ~0x0606) | (words[i] & 0x0202) << 1 | (words[i] & 0x0404) >> 1);
		}
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x200000, 0x203FFF, board.shades, board.shades);
	if (ciphered) {
		arc68kMap(&bus, 0x100000, 0x103FFF, board.maps, NULL);
		arc68kMap(&bus, 0x440000, 0x440FFF, board.objects, board.objects);
	} else {
		arc68kMap(&bus, 0x104000, 0x107FFF, board.maps, board.maps);
		arc68kMap(&bus, 0x204000, 0x207FFF, board.shades, board.shades);
		arc68kMap(&bus, 0x440000, 0x441FFF, board.more, board.more);
		arc68kMap(&bus, 0x444000, 0x445FFF, NULL, board.objects);
		arc68kMap(&bus, 0xFEC000, 0xFEFFFF, board.ram, board.ram);
	}

	arcOutput.width = hw.width, arcOutput.height = hw.height;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) OKI_HERTZ * MIX / oki6295Clocks(true);
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xFEC000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, 2 * MAP, ciphered ? 0x100000 : 0x104000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, ciphered ? 0x440000 : 0x444000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x200000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	oki6295Power(&board.oki, true);
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(true), arcOutput.soundRate, 16);
	bankSet();
	board.random = 0x9D14ABD7;
	if (hw.kind == CIPHERED) {
		ds5002Power(&board.helper);
		arcCoinLocks(3, 3);
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                      // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc68kIrq(&board.cpu, hw.kind == CIPHERED ? 6 : 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	if (hw.kind == CIPHERED) {
		helperTo(TICKS_FRAME);
		ds5002Frame(&board.helper, arcClockFrame(&board.helperClock, TICKS_FRAME));
	}
	show();
	saidTo(TICKS_FRAME);
	unsigned const n = (said.count - 1) * MIX;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&said, sums, n);
	arcSoundFinish(sums, n);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.cipher.place = 0;
}

static void mode(void) {
}

const struct ArcBoard wrallyBoard = { "Gaelco's board of 1993 with shadows", load, unload, power, frame, mode };
