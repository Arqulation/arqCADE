/* Copyright (c) Manuel Abadia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/gaelco2.cpp, gaelco/gaelco2_m.cpp and gaelco/gaelco2_v.cpp (BSD-3-Clause). */

// Gaelco's boards of 1994 to 1999: a 68000, 64 KiB of video memory for two maps and for objects made of many parts, a 32nd color that brightens or
// darkens what is behind it, and the sound in the same chip. Some have a DS5002FP that does a part of the game's work, some a chip that scrambles
// numbers for the program to check, and two have a second monitor.

#include "gaelco2.h"
#include "../ds5002.h"
#include "../eeprom.h"
#include "../gae1.h"
#include "../tiles.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	PICTURES = 5910, TICKS_FRAME = 2000000, BASE_HERTZ = PICTURES * (TICKS_FRAME / 100),  // (in 100 seconds)
	SOUND_HERTZ = 1000000, MIX = 6,                    // the output's samples to one of the chip's
	WIDEST = 480, TOP = 16, HEIGHT = 240,
	RAM = 0x8000, SHARED = 0x4000, VIDEO = 0x8000, COLORS = 0x1000, REGS = 2,              // words; where the registers are in their page
	LINES = 0x1000, SCROLL = 0x1400, SOUND = 0x202890,
	MAPS = 2, SHADES = 12, BRIGHT = 0x80,
};
enum Wires { SWITCHED, FOUR, LATCHED, SLOTS, FITNESS };    // how the ports and the rest of the bus lie

static struct Machine {
	const char* name;
	int32_t hertz, helperHertz;
	enum Wires wires;
	uint32_t latch;                                    // where it is, or 0
	uint32_t bank;                                     // the samples' are so far apart
	uint16_t width;
	uint8_t banks, monitors;
	bool more, guns, guard, answers;                   // memory behind the colors; ... and answers in place of a chip that nobody has read out
	const char* ports[4];
} const machines[] = {
	{ "maniacsq", 12000000, 0, SWITCHED, 0, 0x80000, 320, 2, 1, false, false, false, false, { "IN0", "IN1", "COIN" } },
	{ "maniacsq_d5002fp", 12000000, 12000000, SWITCHED, 0, 0x80000, 320, 2, 1, false, false, false, false, { "IN0", "IN1", "COIN" } },
	{ "alighunt", 12000000, 0, SWITCHED, 0, 0x400000, 320, 4, 1, false, false, false, false, { "IN0", "IN1", "COIN" } },
	{ "alighunt_d5002fp", 12000000, 12000000, SWITCHED, 0, 0x400000, 320, 4, 1, false, false, false, false, { "IN0", "IN1", "COIN" } },
	{ "touchgo", 16000000, 0, FOUR, 0x500000, 0x400000, 480, 2, 2, false, false, false, false, { "IN0", "IN1", "IN2", "IN3" } },
	{ "touchgo_d5002fp", 16000000, 16000000, FOUR, 0x500000, 0x400000, 480, 2, 2, false, false, false, false, { "IN0", "IN1", "IN2", "IN3" } },
	{ "wrally2", 13000000, 13000000, FOUR, 0x400000, 0x200000, 384, 2, 2, true, false, false, false, { "IN0", "IN1", "IN2", "IN3" } },
	{ "snowboar", 15000000, 0, LATCHED, 0x300000, 0x400000, 384, 2, 1, true, false, true, false, { "P1", "P2", "COIN" } },
	{ "maniacsqs", 12000000, 0, LATCHED, 0x300000, 0x80000, 320, 2, 1, true, false, true, false, { "P1", "P2", "COIN" } },
	{ "bang", 15000000, 0, LATCHED, 0x300000, 0x200000, 320, 4, 1, false, true, false, false, { "P1", "P2", "COIN" } },
	{ "play2000", 11059200, 16000000, SLOTS, 0, 0, 384, 1, 1, true, false, false, false, { "IN0", "IN1" } },
	{ "srollnd", 10000000, 0, SLOTS, 0, 0, 384, 1, 1, true, false, false, true, { "IN0", "IN1" } },
	{ "saltcrdi", 12000000, 0, FITNESS, 0, 0x80000, 384, 2, 1, false, false, false, false, { "IN0", "DSW", "COIN" } },
};

static struct {
	struct Arc68k cpu;
	struct Ds5002 helper;
	struct Gae1 sound;
	struct ArcClock clock, helperClock, soundClock;
	uint16_t ram[RAM], video[VIDEO], objects[VIDEO];   // (the objects are shown from a copy made at the blank)
	uint16_t shades[2 * COLORS], regs[0x800];
	uint32_t guard;                                    // the last two words that the program gave the scrambling chip
	uint8_t latch, asked;                              // interrupts, a bit for each level
	uint8_t aimed;                                     // the program has told that it wants the guns' interrupts
	uint8_t late;
	uint8_t wheels[2];                                 // as they were when they were last taken, shifted as far as the program has read them
	uint8_t spare[6];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t *port[4], *wheel[2], *gun[2][2];
	struct ArcTiles tiles;
	struct Gae1Rom samples;
	int right;                                         // the objects' place
	unsigned colors;
} hw;
static struct Eeprom66 eeprom;
static struct Arc68kBus bus;
static struct ArcStream voices;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() * 10 / (BASE_HERTZ / 100000));
}

// --- The DS5002FP ---

static void helperTo(uint64_t ticks) {
	if (hw.machine->helperHertz) {
		ds5002To(&board.helper, arcCycles(&board.helperClock, ticks));
	}
}

static uint8_t helperRead(uint16_t at) {
	return at & 0x8000 ? (uint8_t) (board.ram[SHARED + (at & 0x7FFF) / 2] >> (at & 1 ? 0 : 8)) : 0;
}

static void helperWrite(uint16_t at, uint8_t data) {
	if (at & 0x8000) {
		uint16_t* const to = &board.ram[SHARED + (at & 0x7FFF) / 2];
		*to = (uint16_t) (at & 1 ? (*to & 0xFF00) | data : (*to & 0x00FF) | data << 8);
	}
}

// --- The 68000's bus ---

static void irqSet(void) {
	unsigned highest = 0;
	for (unsigned i = 1; i < 8; i++) {
		highest = board.asked >> i & 1 ? i : highest;
	}
	arc68kIrq(&board.cpu, highest);
}

static void ask(unsigned level) {
	board.asked |= (uint8_t) (1u << level);
	irqSet();
}

static void acknowledge(int level) {
	board.asked &= (uint8_t) ~(1u << level);
	irqSet();
}

static void soundTo(uint64_t ticks) {
	gae1To(&board.sound, &hw.samples, arcCycles(&board.soundClock, ticks), &voices);
}

static uint16_t portRead(unsigned n) {
	uint16_t data = hw.port[n] ? (uint16_t) *hw.port[n] : 0;
	if (hw.wheel[0] && !(n & 1)) {
		data = (uint16_t) ((data & ~0x40u) | (board.wheels[n >> 1] >> 7) << 6);
	} else if (hw.machine->wires == LATCHED && n == 2) {
		data = (uint16_t) ((data & ~0x40u) | (unsigned) eepromOut(&eeprom.chip, microseconds()) << 6);
	}
	return data;
}

static uint16_t bits(uint32_t from, const uint8_t* order) {  // which bit each one comes from, the highest first
	unsigned to = 0;
	for (unsigned i = 0; i < 16; i++) {
		to = to << 1 | (from >> order[i] & 1);
	}
	return (uint16_t) to;
}

// What the scrambling chip makes of two words
static uint16_t scrambled(uint32_t x) {
	static uint8_t const one[16] = { 6, 11, 18, 20, 3, 26, 14, 2, 17, 0, 4, 5, 30, 13, 15, 23 };
	static uint8_t const two[16] = { 31, 22, 1, 12, 29, 10, 19, 21, 8, 27, 24, 16, 7, 28, 25, 9 };
	static uint8_t const last[16] = { 13, 6, 2, 12, 5, 10, 8, 9, 15, 14, 0, 4, 11, 1, 7, 3 };
	return bits((uint16_t) (((bits(x, one) ^ 0x10) - (bits(x, two) ^ 0x24)) ^ 0x5496), last);
}

// Where one program waits for a chip that nobody has read out to say that it is done (after MAME)
static bool answered(uint32_t pc) {
	static uint16_t const places[] = { 0x35A4, 0x839C, 0x83CE, 0x83D8, 0x857C, 0x85AE };
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		if (pc == places[i] + 4u) {
			return true;
		}
	}
	return false;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	const struct Machine* const m = hw.machine;
	if (at >= 0xFE8000) {                              // (only where it is shared)
		helperTo(now());
		return m->answers && answered(arc68kPc()) ? 0 : board.ram[(at - 0xFE0000) / 2];
	} else if (at - SOUND < 2 * GAE1_REGS) {
		soundTo(now());
		return board.sound.regs[(at - SOUND) / 2];
	} else if (at >> 12 == 0x202) {
		return board.video[(at & 0xFFFF) / 2];
	} else if (at - 0x218004 < (m->guns ? 4 : 6)) {
		return board.regs[(at & 0xFFF) / 2];
	}
	switch (m->wires) {
	case SWITCHED:
		return at - 0x300000 < 4 ? portRead(at >> 1 & 1) : at == 0x320000 ? portRead(2) : 0;
	case FOUR:
		return at - 0x300000 < 8 ? portRead(at >> 1 & 3) : 0;
	case SLOTS:
		return at == 0x100000 ? portRead(0) : at == 0x110000 ? portRead(1) : 0;
	case FITNESS:
		return at == 0x300000 ? portRead(0) : at == 0x310000 ? portRead(1) : at == 0x320000 ? portRead(2) : 0;
	case LATCHED:
		if (at == 0x300000 || at == 0x300010 || at == 0x300020) {
			return portRead(at >> 4 & 3);
		} else if (m->guard && at >> 16 == 0x31) {
			return scrambled(board.guard);
		} else if (m->guns && at - 0x310000 < 8) {
			unsigned const n = at >> 1 & 1;
			return (uint16_t) (at & 4 ? (*hw.gun[n][1] & 0xFF) * 240 / 256 - 4 : (*hw.gun[n][0] & 0xFF) * 320 / 256 + 1);
		}
	}
	return 0;
}

static void latchBit(unsigned n, bool on) {
	uint8_t const before = board.latch;
	board.latch = (uint8_t) ((before & ~(1u << n)) | (unsigned) on << n);
	uint8_t const fell = before & (uint8_t) ~board.latch;
	if (hw.machine->wires == LATCHED) {
		eepromSet(&eeprom.chip, board.latch & 0x40, board.latch & 0x20, board.latch & 0x10, microseconds());
	}
	for (unsigned i = 0; i < 2 && hw.wheel[i]; i++) {
		board.wheels[i] = fell & 0x40 ? (uint8_t) *hw.wheel[i] : fell & 0x20 ? (uint8_t) (board.wheels[i] << 1) : board.wheels[i];
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	uint16_t* to = NULL;
	at &= 0xFFFFFE;
	const struct Machine* const m = hw.machine;
	if (at >= 0xFE8000) {
		helperTo(now());
		to = &board.ram[(at - 0xFE0000) / 2];
	} else if (at - SOUND < 2 * GAE1_REGS) {
		soundTo(now());
		gae1Write(&board.sound, (at - SOUND) / 2, data, mask);
	} else if (at >> 12 == 0x202) {
		to = &board.video[(at & 0xFFFF) / 2];
	} else if (at - 0x218004 < (m->guns ? 4 : 6)) {
		to = &board.regs[(at & 0xFFF) / 2];
	} else if (m->wires == SWITCHED && at == 0x500000) {
		arcCoinLocks(3, ~data & 3);
	} else if (m->wires == FOUR && (at & ~0x38u) == m->latch) {
		latchBit(at >> 3 & 7, data & 1);
	} else if (m->wires == LATCHED && at - m->latch < 16 && mask & 0xFF) {
		latchBit(at >> 1 & 7, data & 1);
	} else if (m->guard && at >> 16 == 0x31) {
		board.guard = board.guard << 16 | (data & mask);
	} else if (m->guns && at == 0x310000) {
		board.aimed = 1;
	}
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	}
}

// --- The picture ---

// Where the lines' own places are used, one entry of the table has a bit more, and by which one it is the whole map lies that much further down. The
// order is MAME's, out of what one game writes; what the bit is for the chip isn't known.
static unsigned deeper(unsigned n) {
	static uint8_t const order[32] = { 0x02, 0x0E, 0x0A, 0x1B, 0x15, 0x13, 0x04, 0x19, 0x0C, 0x1F, 0x08, 0x1D, 0x11, 0x06, 0x17, 0x10,
			0x01, 0x0D, 0x16, 0x09, 0x1A, 0x05, 0x1E, 0x00, 0x12, 0x0B, 0x14, 0x03, 0x1C, 0x18, 0x07, 0x0F };
	const uint16_t* const lines = board.video + LINES + n * 0x200 + 0x41;
	for (unsigned i = 0; i < 32; i++) {
		if (lines[order[i] * 3] & 0x1000) {
			return 31 - i;
		}
	}
	return 0;
}

static void mapDraw(unsigned n, uint16_t* dots) {
	bool const two = hw.machine->monitors > 1;
	uint16_t const how = board.regs[REGS + n];
	const uint16_t* const scroll = board.video + SCROLL + 2 * n;
	unsigned const down = scroll[0] + 1u + TOP + (two && how >> 15 ? deeper(n) : 0);
	for (unsigned line = 0; line < HEIGHT; line++, dots += WIDEST) {
		unsigned const y = (down + line) & 511, x = (how >> 15 ? board.video[LINES + n * 0x200 + y] : scroll[1]) + (n ? 0x10u : 0x14u);
		const uint16_t* const row = board.video + (how >> 9 & 7) * 0x1000 + y / 16 * 128;
		for (unsigned to = 0; to < hw.machine->width;) {
			unsigned const at = (x + to) & 1023;
			const uint16_t* const cell = row + at / 16 * 2;
			uint32_t const tile = ((cell[0] & 7u) << 16 | cell[1]) % hw.tiles.count;
			unsigned const base = (two ? n << 6 | (cell[0] >> 9 & 63) : cell[0] >> 9) << 5;
			const uint8_t* const from = hw.tiles.dots + (size_t) tile * 256 + (cell[0] & 0x40 ? 15 - (y & 15) : y & 15) * 16;
			for (unsigned i = at & 15; i < 16 && to < hw.machine->width; i++, to++) {
				unsigned const pen = from[cell[0] & 0x80 ? 15 - i : i];
				dots[to] = pen ? (uint16_t) (base + pen) : dots[to];
			}
		}
	}
}

// A part of an object. The last color makes what is behind it darker (pens 1 to 7) or brighter (8 to 15, the least last)
static void partDraw(uint16_t* dots, uint32_t tile, unsigned color, bool shade, int x, int y, bool flipX, bool flipY) {
	const uint8_t* const from = hw.tiles.dots + (size_t) (tile % hw.tiles.count) * 256;
	int const width = hw.machine->width;
	for (int j = y < 0 ? -y : 0; j < 16 && y + j < HEIGHT; j++) {
		const uint8_t* const line = from + (flipY ? 15 - j : j) * 16;
		uint16_t* const row = dots + (y + j) * WIDEST;
		for (int i = x < 0 ? -x : 0; i < 16 && x + i < width; i++) {
			unsigned const pen = line[flipX ? 15 - i : i];
			if (pen && !shade) {
				row[x + i] = (uint16_t) ((color & 127) << 5 | pen);
			} else if (pen && pen < 16) {
				row[x + i] = (uint16_t) ((row[x + i] & (COLORS - 1)) | pen << SHADES);
			}
		}
	}
}

static void objectsDraw(unsigned monitor, uint16_t* dots) {
	bool const two = hw.machine->monitors > 1;
	int const right = hw.machine->width - 510 - (board.regs[REGS] >> 4 & 1) + hw.right;
	const uint16_t* o = board.objects + (board.regs[REGS + 1] & 0x10 ? 0x800 : 0);
	for (const uint16_t* const end = o + 0x800; o < end; o += 4) {
		if (!(o[1] & 0x200) || (two && o[0] >> 15 != monitor)) {
			continue;
		}
		unsigned const across = (o[2] >> 12) + 1u, down = (o[1] >> 12) + 1u;
		bool const flipX = o[1] & 0x800, flipY = o[1] & 0x400;
		for (unsigned i = 0; i < across * down; i++) {
			unsigned const column = i % across, line = i / across;
			uint16_t const part = board.objects[(o[3] / 2u + i) & (VIDEO - 1)];
			unsigned const color = (o[0] >> 9) + (part >> 12);
			int const x = (int) ((o[2] + (flipX ? across - 1 - column : column) * 16) & 0x3FF) + right;
			int const y = (int) ((o[1] + (flipY ? down - 1 - line : line) * 16) & 0x1FF) - TOP;
			partDraw(dots, ((o[0] & 0x1FFu) << 10) + (part & 0xFFF), color, two ? (color & 63) == 63 : color == 127, x, y, flipX, flipY);
		}
	}
}

static unsigned moved(unsigned level, int by) {
	int const sum = (int) level + by;
	return sum < 0 ? 0 : sum > 255 ? 255 : (unsigned) sum;
}

// Which monitors are in the picture
static void shown(unsigned* first, unsigned* end) {
	bool const one = hw.machine->monitors > 1 && arcScreens != ARC_SCREENS_ALL && !arcMameLike;
	*first = one && arcScreens == ARC_SCREENS_SECOND;
	*end = one ? *first + 1 : hw.machine->monitors;
}

static void show(void) {
	static uint16_t dots[HEIGHT * WIDEST];
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = i < hw.colors ? board.shades[i] : 0, r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	unsigned first, end;
	shown(&first, &end);
	unsigned const width = hw.machine->width;
	arcOutput.width = (int) ((end - first) * width);
	for (unsigned n = first; n < end; n++) {
		memset(dots, 0, sizeof(dots));
		if (hw.machine->monitors > 1) {
			mapDraw(n, dots);
		} else {
			mapDraw(1, dots);
			mapDraw(0, dots);
		}
		objectsDraw(n, dots);
		for (unsigned y = 0; y < HEIGHT; y++) {
			uint32_t* const to = arcPicture + y * (unsigned) arcOutput.width + (n - first) * width;
			for (unsigned x = 0; x < width; x++) {
				unsigned const dot = dots[y * WIDEST + x], shade = dot >> SHADES;
				uint32_t const color = colors[dot & (COLORS - 1)];
				if (!shade) {
					to[x] = color;
				} else {
					int const by = shade < 8 ? -8 * (int) shade : 8 * (16 - (int) shade);
					to[x] = moved(color >> 16, by) << 16 | moved(color >> 8 & 0xFF, by) << 8 | moved(color & 0xFF, by);
				}
			}
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) hw.machine->hertz, BASE_HERTZ);
	arcClockRate(&board.helperClock, (uint64_t) hw.machine->helperHertz, (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER);
	// (MAME's stream has whole samples in a second)
	arcClockRate(&board.soundClock, arcMameLike ? SOUND_HERTZ / GAE1_SAMPLE * GAE1_SAMPLE : SOUND_HERTZ, (uint64_t) BASE_HERTZ * GAE1_SAMPLE);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	ds5002Loaded(&board.helper);
	gae1Loaded(&board.sound);
	arcStreamLoaded(&voices);
	board.late &= 1, board.aimed &= 1, board.asked &= 0xFE;
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom.chip);
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

// The mask ROMs hold two planes each, one in the even bytes and one in the odd ones
static bool planesPart(const char* init, const struct ArcMemory* to) {
	static struct Part {
		const char* init;
		uint32_t from, size, even, odd;
	} const parts[] = {
		{ "init_alighunt", 0x000000, 0x400000, 0x000000, 0x400000 }, { "init_alighunt", 0x400000, 0x400000, 0x200000, 0x600000 },
		{ "init_alighunt", 0x800000, 0x400000, 0x800000, 0xC00000 }, { "init_alighunt", 0xC00000, 0x400000, 0xA00000, 0xE00000 },
		{ "init_touchgo", 0x000000, 0x400000, 0x000000, 0x400000 }, { "init_touchgo", 0x400000, 0x200000, 0x200000, 0x600000 },
		{ "init_touchgo", 0x800000, 0x400000, 0x800000, 0xC00000 },
		{ "init_snowboara", 0x000000, 0x400000, 0x000000, 0x400000 }, { "init_snowboara", 0x400000, 0x400000, 0x200000, 0x600000 },
		{ "init_snowboara", 0x800000, 0x400000, 0x800000, 0xC00000 },
		{ "init_wrally2", 0x000000, 0x400000, 0x000000, 0x200000 }, { "init_wrally2", 0x400000, 0x200000, 0x400000, 0x600000 },
	};
	const struct ArcMemory* const from = arcMemory("gfx_temp");
	for (unsigned n = 0; n < sizeof(parts) / sizeof(parts[0]); n++) {
		const struct Part* const p = &parts[n];
		if (strcmp(init, p->init)) {
			continue;
		} else if (!from || from->size < p->from + p->size || to->size < p->odd + p->size / 2) {
			return false;
		}
		for (uint32_t i = 0; i < p->size / 2; i++) {
			to->data[p->even + i] = from->data[p->from + 2 * i], to->data[p->odd + i] = from->data[p->from + 2 * i + 1];
		}
	}
	return true;
}

static void memoriesMap(const struct ArcMemory* program) {
	const struct Machine* const m = hw.machine;
	uint32_t const rom = m->wires == FITNESS || m->wires == SLOTS || !strncmp(m->name, "maniacsq", 8) ? 0x40000 : 0x100000;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0, (program->size < rom ? (uint32_t) program->size : rom) - 1, program->data, NULL);
	arc68kMap(&bus, 0x200000, 0x201FFF, board.video, board.video);
	arc68kMap(&bus, 0x203000, 0x20FFFF, board.video + 0x1800, board.video + 0x1800);        // (the page between them also has the sound)
	if (m->wires == SLOTS) {
		arc68kMap(&bus, 0x214000, 0x217FFF, board.shades, board.shades);
		arc68kMap(&bus, 0x218000, 0x218FFF, board.regs, board.regs);
	} else {
		arc68kMap(&bus, 0x210000, m->more ? 0x213FFF : 0x211FFF, board.shades, board.shades);
	}
	arc68kMap(&bus, 0xFE0000, m->helperHertz || m->answers ? 0xFE7FFF : 0xFEFFFF, board.ram, board.ram);
}

static bool load(char* problem, size_t size) {
	const char *const machine = arcGame.set->machine, *const init = arcGame.set->init;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const gfx = arcMemory("gfx"), *const kept = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool good = m && program && program->size >= 0x40000 && gfx && gfx->size >= 0x280000 && planesPart(init, gfx);
	if (good) {
		uint32_t const plane = (uint32_t) (gfx->size / 5) * 8;                          // in bits
		struct ArcLayout tiles = { 16, 16, 5, plane / 256, 256, { 4 * plane, 3 * plane, 2 * plane, plane, 0 }, { 0 }, { 0 } };
		for (unsigned i = 0; i < 16; i++) {
			tiles.x[i] = i < 8 ? i : 120 + i, tiles.y[i] = i * 8;
		}
		good = arcTilesLoad(&hw.tiles, gfx, &tiles)
			&& (!m->helperHertz || ds5002Load("gaelco_ds5002fp:sram", "gaelco_ds5002fp:mcu:internal", helperRead, helperWrite));
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	hw.samples = (struct Gae1Rom) { gfx->data, (uint32_t) gfx->size, { 0 } };
	for (unsigned i = 0; i < 4; i++) {
		hw.samples.bank[i] = i < m->banks ? i * m->bank : 0;
		hw.port[i] = m->ports[i] ? arcPort(m->ports[i]) : NULL;
	}
	if (!strcmp(machine, "wrally2")) {
		hw.wheel[0] = arcPort("ANALOG0"), hw.wheel[1] = arcPort("ANALOG1");
	}
	if (m->guns) {
		hw.gun[0][0] = arcPort("LIGHT0_X"), hw.gun[0][1] = arcPort("LIGHT0_Y"), hw.gun[1][0] = arcPort("LIGHT1_X"), hw.gun[1][1] = arcPort("LIGHT1_Y");
	}
	hw.right = !strcmp(init, "init_play2000"), hw.colors = m->wires == SLOTS ? COLORS / 2 : COLORS;
	arcWordsToHost(program->data, program->size);
	if (!strcmp(init, "init_luckyclrs")) {              // (nobody has read out its DS5002FP: MAME leaves out the tests of what that says)
		static uint32_t const tests[] = { 0x0081A, 0x01D92, 0x08106, 0x17654, 0x1768E };
		for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
			((uint16_t*) program->data)[tests[i] / 2] = 0x4E71;
		}
	}
	memoriesMap(program);

	arcOutput.width = m->width * m->monitors, arcOutput.height = HEIGHT;
	arcOutput.screens = m->monitors;
	arcOutput.frameRate = PICTURES / 100.0;
	arcOutput.soundRate = (double) SOUND_HERTZ * MIX / GAE1_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;                      // (mode() has it for two monitors)
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 2 * RAM, 0xFE0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video, 2 * VIDEO, 0x200000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, m->wires == SLOTS ? 0x214000 : 0x210000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (board.regs + REGS), 4, 0x218004 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&voices);
	if (m->wires == LATCHED) {
		uint8_t* const data = (uint8_t*) &eeprom + offsetof(struct Eeprom, data);
		memset(data, 0xFF, EEPROM66_SIZE);
		if (kept && kept->size >= EEPROM66_SIZE) {
			memcpy(data, kept->data, EEPROM66_SIZE);
		}
		arcKept = (struct ArcKept) { data, EEPROM66_SIZE };
		arcStatePart(&eeprom, sizeof(eeprom), eepromStateLoaded);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	gae1Power(&board.sound);
	arcStreamSet(&voices, (double) SOUND_HERTZ / GAE1_SAMPLE, arcOutput.soundRate, 1);
	if (hw.machine->helperHertz) {
		ds5002Power(&board.helper);
	}
	if (hw.machine->wires == LATCHED) {
		eepromPower(&eeprom.chip, EEPROM_66_WORDS);
	}
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                          // (MAME's screens start at a blank that nobody is told of)
}

static void soundMix(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned first, end;
	unsigned const n = (voices.count - 1) * MIX;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&voices, sums, n);
	shown(&first, &end);
	for (unsigned i = 0; i < n && hw.machine->monitors > 1; i++) {  // each side of the sound is one cabinet's, the right one the first's
		int32_t const one = sums[2 * i + 1], two = sums[2 * i];
		sums[2 * i] = first ? two : one, sums[2 * i + 1] = end > 1 ? two : one;
	}
	arcSoundFinish(sums, n);
}

// From one blank's start to the next
static void frame(void) {
	if (!board.late) {
		ask(hw.machine->guns ? 2 : 6);
		board.aimed = 0;
	}
	board.late = 0;
	for (unsigned i = 1; i <= 8; i++) {                // (the guns' interrupt is asked for every 64 lines of 512)
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, i * (TICKS_FRAME / 8)));
		if (hw.machine->guns && board.aimed && i < 8) {
			ask(4);
		}
	}
	helperTo(TICKS_FRAME);
	soundTo(TICKS_FRAME);
	show();
	memcpy(board.objects, board.video, sizeof(board.objects));
	soundMix();
	gae1Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const cycles = arcClockFrame(&board.helperClock, TICKS_FRAME);
	if (hw.machine->helperHertz) {
		ds5002Frame(&board.helper, cycles);
	}
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	eepromFrame(&eeprom.chip, (int32_t) (100000000 / PICTURES));
}

static void mode(void) {
	if (hw.machine) {
		unsigned first, end;
		shown(&first, &end);
		arcOutput.aspect = (end - first) * 4.0 / 3.0;
	}
}

const struct ArcBoard gaelco2Board = { "Gaelco's boards from 1994 on", load, unload, power, frame, mode };
