/* Copyright (c) Pierpaolo Prazzoli, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's edevices/edevices.cpp, stlforce.cpp and mwarr.cpp (BSD-3-Clause). */

// Electronic Devices' boards of the middle of the nineties: a 68000, three maps of large tiles whose every line may scroll by itself, one of characters,
// 256 objects, which are up to sixteen tiles high, and one or two MSM6295s.

#include "edevices.h"
#include "../eeprom.h"
#include "../oki6295.h"
#include "../simd.h"
#include "../tiles.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	TICKS = 1000000, BLANK_US = 2500,              // of a frame, whatever its rate is
	SPAN = 384, HEIGHT = 240, RAM = 0x30000, LISTED = 0x400, COLORS = 0x800, CHIPS = 2, OBJECT_COLORS = 1024, MIX_HERTZ = 48000,
	BACK_MAP = 0x0000, LOW_MAP = 0x0800, HIGH_MAP = 0x1000, TEXT = 0x1800, SCROLLS = 0x3000, CONTROL = 0x3C00, COLOR_RAM = 0x4000, OBJECTS = 0x8000,
	PORTS_AT = 0x10000,                            // on the board that has its ports among its RAM
};
enum Port { FIRST, SYSTEM, SWITCHES, PORTS };
enum Layer { BACK, LOW, HIGH, LETTERS, LAYERS };

static const struct Machine {
	char name[12];
	bool wide;                                     // six bits to an object's dot, a level for the whole picture, its ports at 110000
	uint8_t rate;                                  // frames a second
	int8_t shift;                                  // how far the objects are off
	uint16_t left, right;                          // what is seen
	uint32_t hertz, okiHertz;
	uint32_t ram;                                  // its end
	bool banked;                                   // the (last) MSM6295's upper half
} machines[] = {
	{ "stlforce", false, 58, 7, 8, 374, 15000000, 1000000, 0x20000, false },
	{ "mortalr", false, 58, 7, 8, 374, 15000000, 1006875, 0x30000, false },
	{ "twinbrat", false, 58, -2, 24, 352, 14745600, 937500, 0x20000, true },
	{ "mwarr", true, 54, 9, 9, 375, 12000000, 937500, 0x20000, true },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Oki6295 oki[CHIPS];
	uint16_t ram[RAM / 2];
	uint16_t objects[LISTED];                      // the list that is shown
	uint8_t second;                                // the next word for the objects' copier is one that does something
	uint8_t light;                                 // of the whole picture
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const struct Machine* is;
	const uint32_t* port[PORTS];
	uint32_t blank, ready;                         // bits of the second port: the picture's blank, and the save chip's output
	bool blankLow;
	uint64_t base;
	unsigned mix;                                  // samples a second: a whole number of them to a frame
	struct ArcTiles tiles[LAYERS], objects;
	struct Oki6295Rom voice[CHIPS];
	uint32_t shades[COLORS];
	uint16_t* dots;
	uint8_t* depth;                                // of each dot: which layers have been drawn there, a bit each
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus;
static struct ArcStream said[CHIPS];

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() / hw.is->rate);
}

// --- The sound ---

static void saidTo(unsigned n, uint64_t ticks) {
	oki6295To(&board.oki[n], &hw.voice[n], arcCycles(&board.okiClock, ticks), &said[n]);
}

static void voiceWrite(unsigned n, uint8_t data) {
	saidTo(n, now());
	oki6295Write(&board.oki[n], &hw.voice[n], data);
}

static uint8_t voiceRead(unsigned n) {
	saidTo(n, now());
	return oki6295Read(&board.oki[n]);
}

static void voiceBank(uint8_t data) {
	unsigned const n = hw.is->wide;
	saidTo(n, now());
	board.oki[n].bank = ((data & 3u) * 0x20000 - 0x20000) & 0x7FFFF;
}

// --- The 68000's bus ---

static uint16_t systemRead(void) {
	bool const blank = now() < (uint64_t) BLANK_US * hw.is->rate;
	return (uint16_t) ((*hw.port[SYSTEM] & ~(hw.blank | hw.ready)) | (blank != hw.blankLow ? hw.blank : 0) | (hw.ready && eepromOut(&eeprom, microseconds()) ? hw.ready : 0));
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (hw.is->wide) {
		switch (at) {
		case 0x110000: return (uint16_t) *hw.port[FIRST];
		case 0x110002: return systemRead();
		case 0x110004: return (uint16_t) *hw.port[SWITCHES];
		case 0x180000: return voiceRead(0);
		case 0x190000: return voiceRead(1);
		default: return at >= 0x110000 && at < 0x120000 ? board.ram[(at - 0x100000) / 2] : 0;
		}
	}
	switch (at) {
	case 0x400000: return (uint16_t) *hw.port[FIRST];
	case 0x400002: return systemRead();
	case 0x410000: return voiceRead(0);
	default: return 0;
	}
}

// Every second word that is written here does something with the objects' list: 0 takes them all away, D leaves them, any other copies the RAM's.
static void copier(uint16_t data) {
	if (board.second) {
		if (!(data & 15)) {
			memset(board.objects, 0, sizeof(board.objects));
			board.second = 0;
		} else if ((data & 15) != 13) {
			memcpy(board.objects, board.ram + OBJECTS / 2, sizeof(board.objects));
		}
	}
	board.second ^= 1;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (hw.is->wide) {
		if (at == 0x110010) {
			voiceBank((uint8_t) data);
		} else if (at == 0x110016) {
			copier(data);
		} else if (at >= 0x110000 && at < 0x120000) {
			uint16_t* const to = &board.ram[(at - 0x100000) / 2];
			*to = (uint16_t) ((*to & ~mask) | data);
			board.light = at == 0x110014 ? (uint8_t) data : board.light;
		} else if ((at == 0x180000 || at == 0x190000) && mask & 0xFF) {
			voiceWrite(at == 0x190000, (uint8_t) data);
		}
		return;
	}
	if (at == 0x400010 && mask & 0xFF) {
		eepromSet(&eeprom, data & 2, eeprom.clock, data & 1, microseconds());
		eepromSet(&eeprom, data & 2, data & 4, data & 1, microseconds());
	} else if (at == 0x400012 && mask & 0xFF00 && hw.is->banked) {
		voiceBank((uint8_t) (data >> 8));
	} else if (at == 0x40001E) {
		copier(data);
	} else if (at == 0x410000 && mask & 0xFF) {
		voiceWrite(0, (uint8_t) data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static void layer(enum Layer n) {
	static uint16_t const maps[LAYERS] = { BACK_MAP, LOW_MAP, HIGH_MAP, TEXT };
	static uint8_t const lines[LAYERS] = { 1, 4, 16, 0 }, marks[LAYERS] = { 1, 2, 4, 16 };
	const uint16_t *const map = board.ram + maps[n] / 2, *const control = board.ram + CONTROL / 2, *const scroll = board.ram + (SCROLLS + n * 0x400) / 2;
	const struct ArcTiles* const tiles = &hw.tiles[n];
	bool const letters = n == LETTERS;
	unsigned const shift = letters ? 3 : 4, columns = 64, rows = letters ? 32 : 16, dotMask = (1u << shift) - 1, width = hw.is->right - hw.is->left;
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = (y + control[1 + n] + 1) & 0xFF, row = line >> shift & (rows - 1);
		unsigned x = hw.is->left + (letters ? control[0] + 15u : scroll[control[6] & lines[n] ? line : 0] + 18u - n);
		uint16_t* const to = hw.dots + y * width;
		uint8_t* const depth = hw.depth + y * width;
		uint16_t room[SPAN + 2 * 16];              // whole tiles, 0 for a clear dot
		unsigned const inside = x & dotMask;
		for (unsigned at = 0; at < inside + width; at += dotMask + 1) {
			unsigned const column = (x + at) >> shift & (columns - 1), code = map[letters ? row * columns + column : column * rows + row];
			const uint8_t* const from = tiles->dots + (((code & 0x1FFF) % tiles->count) << 2 * shift) + ((line & dotMask) << shift);
			uint16_t const color = (uint16_t) (n * 128 + (code >> 13) * 16);
			for (unsigned i = 0; i <= dotMask; i += 8) {
				Dots const dots = dotsWide(from + i);
				dotsStore(room + at + i, n == BACK ? dots + color : (Dots) (dots != 0) & (dots + color));
			}
		}
		dotsTake(to, depth, room + inside, (int) width, n == BACK, marks[n]);
	}
}

// An object is seen where nothing deeper than its number has been drawn. Later ones in the list are in front of the others, and what is behind a layer
// still hides those behind itself.
enum { TAKEN = 0x80 };

static inline void objectEight(const uint8_t* from, bool flip, uint16_t color, uint16_t deepest, uint16_t* to, uint8_t* depth) {
	uint64_t any;
	memcpy(&any, from, sizeof(any));
	if (any) {
		Dots const dots = dotsTurned(from, flip), seen = (Dots) (dots != 0);
		dotsStore(to, dotsPick(seen & (Dots) (dotsWide(depth) <= deepest), dots + color, dotsLoad(to)));
		dotsMark(depth, seen & TAKEN);
	}
}

static void object(const uint16_t* o) {
	static uint8_t const depths[4] = { 2, 4, 12, 14 };
	unsigned const deepest = hw.is->wide ? o[1] >> 10 & 15 : depths[o[1] >> 4 & 3], width = hw.is->right - hw.is->left;
	unsigned const color = OBJECT_COLORS + (o[1] & 15u) * (hw.is->wide ? 64 : 16);
	bool const flip = o[1] >> 9 & 1;
	int const left = (o[3] & 0x3FF) - hw.is->shift - hw.is->left, top = 0x1FF - (o[0] & 0x1FF);
	for (unsigned line = 0; line < ((o[0] >> 12) + 1u) * 16; line++) {
		const uint8_t* const from = hw.objects.dots + (((o[2] + (line >> 4)) % hw.objects.count) << 8) + ((line & 15) << 4);
		for (int y = top + (int) line - 512; y <= top + (int) line; y += 512) {
			for (int i = 0; y >= 0 && y < HEIGHT && i < 32; i++) {
				int const x = left + (i & 15) - (i & 16 ? 1024 : 0);
				if (!(i & 7) && x >= 0 && x + 8 <= (int) width) {
					unsigned const place = (unsigned) y * width + (unsigned) x;
					objectEight(from + ((i & 8) ^ (flip ? 8 : 0)), flip, (uint16_t) color, (uint16_t) deepest, hw.dots + place, hw.depth + place);
					i += 7;
					continue;
				}
				unsigned const dot = from[(i & 15) ^ (flip ? 15 : 0)];
				if (dot && x >= 0 && x < (int) width) {
					uint8_t* const depth = &hw.depth[(unsigned) y * width + (unsigned) x];
					if (*depth <= deepest) {
						hw.dots[(unsigned) y * width + (unsigned) x] = (uint16_t) (color + dot);
					}
					*depth |= TAKEN;
				}
			}
		}
	}
}

static void show(void) {
	unsigned const width = hw.is->right - hw.is->left, on = board.ram[CONTROL / 2 + 5];
	memset(hw.dots, 0, width * HEIGHT * sizeof(*hw.dots));
	memset(hw.depth, 0, width * HEIGHT);
	for (unsigned n = 0; n < LAYERS; n++) {
		if (on >> n & 1) {
			layer(n);
		}
	}
	for (unsigned i = LISTED; i && on & 16; i -= 4) {
		if (board.objects[i - 4] >> 11 & 1) {
			object(board.objects + i - 4);
		}
	}
	float const light = (float) (board.light / 255.0);
	uint8_t levels[32];
	for (unsigned five = 0; five < 32; five++) {
		unsigned const level = five << 3 | five >> 2;
		levels[five] = (uint8_t) (hw.is->wide ? (unsigned) ((float) level * light) : level);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const color = board.ram[COLOR_RAM / 2 + i];
		hw.shades[i] = (uint32_t) levels[color & 31] << 16 | (uint32_t) levels[color >> 5 & 31] << 8 | levels[color >> 10 & 31];
	}
	for (unsigned i = 0; i < width * HEIGHT; i++) {
		arcPicture[i] = hw.shades[hw.dots[i] & (COLORS - 1)];
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[2] = { board.clock.rest, board.okiClock.rest };
	arcClockSet(&board.clock, (uint64_t) hw.is->hertz * arcCpuPercent / 100, hw.base);
	arcClockSet(&board.okiClock, hw.is->okiHertz, hw.base * oki6295Clocks(true));
	board.clock.rest = rests[0] % board.clock.base, board.okiClock.rest = rests[1] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Loaded(&board.oki[n]);
		arcStreamLoaded(&said[n]);
	}
	eepromLoaded(&eeprom);
	board.second &= 1, board.late &= 1;
}

static void unload(void) {
	for (unsigned n = 0; n < LAYERS; n++) {
		arcTilesFree(&hw.tiles[n]);
	}
	arcTilesFree(&hw.objects);
	free(hw.dots);
	free(hw.depth);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	static const char* const names[LAYERS][2] = { { "bgtile", "bgtiles" }, { "midlowtile", "midlowtiles" }, { "midhightile", "midhightiles" }, { "txtile", "txtiles" } };
	struct ArcLayout layout = { .planes = 4, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		layout.x[i] = (i & 8) * 64 + ((i & 7) ^ 1) * 4, layout.y[i] = i * 32;
	}
	for (unsigned n = 0; n < LAYERS; n++) {
		const struct ArcMemory* const from = arcMemory(names[n][hw.is->wide]);
		layout.width = layout.height = n == LETTERS ? 8 : 16, layout.step = layout.width * layout.width * 4u;
		layout.count = from ? from->size * 8 / layout.step : 0;
		if (!layout.count || !arcTilesLoad(&hw.tiles[n], from, &layout)) {
			return false;
		}
	}
	const struct ArcMemory* const from = arcMemory("sprites");
	unsigned const planes = hw.is->wide ? 6 : 4;
	if (!from) {
		return false;
	}
	struct ArcLayout wide = { .width = 16, .height = 16, .planes = (uint8_t) planes, .count = from->size / planes / 32, .step = 256 };
	for (unsigned i = 0; i < planes; i++) {
		wide.plane[i] = (planes - 1 - i) * (from->size / planes) * 8;
	}
	for (unsigned i = 0; i < 16; i++) {
		wide.x[i] = (i & 8 ? 7 : 135) - (i & 7), wide.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.objects, from, &wide);
}

static bool voicesFind(void) {
	const struct ArcMemory *const one = arcMemory(hw.is->wide ? "oki1" : "oki"), *const two = hw.is->wide ? arcMemory("oki2") : one;
	if (!one || one->size < 0x40000 || !two || (hw.is->banked && two->size < 0x80000)) {
		return false;
	}
	hw.voice[0] = (struct Oki6295Rom) { one->data, 0x40000, 0x40000 };
	hw.voice[hw.is->wide] = hw.is->banked ? (struct Oki6295Rom) { two->data, 0x80000, 0x20000 } : hw.voice[hw.is->wide];
	hw.voice[1] = hw.is->wide ? hw.voice[1] : hw.voice[0];
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.is = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.is;
	}
	hw.dots = calloc(SPAN * HEIGHT, sizeof(*hw.dots)), hw.depth = calloc(SPAN, HEIGHT);
	if (!hw.is || !hw.dots || !hw.depth || !program || program->size < 0x100000 || !voicesFind() || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[FIRST] = arcPort(hw.is->wide ? "P1_P2" : "INPUT"), hw.port[SYSTEM] = arcPort("SYSTEM"), hw.port[SWITCHES] = arcPort("DSW");
	struct ArcPortLine lines[4];
	unsigned const count = arcPortLines("SYSTEM", lines, 4);
	for (unsigned i = 0; i < count && i < 4; i++) {
		if (strstr(lines[i].name, "vblank")) {
			hw.blank = lines[i].mask, hw.blankLow = lines[i].low;
		} else if (strstr(lines[i].name, "do_read")) {
			hw.ready = lines[i].mask;
		}
	}
	hw.base = (uint64_t) TICKS * hw.is->rate, hw.mix = MIX_HERTZ / hw.is->rate * hw.is->rate;
	if (!hw.is->wide) {
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		if (first && first->size >= sizeof(eeprom.data)) {
			memcpy(eeprom.data, first->data, sizeof(eeprom.data));
		}
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x100000 + hw.is->ram - 1, board.ram, board.ram);
	if (hw.is->wide) {
		arc68kMap(&bus, 0x110000, 0x110FFF, NULL, NULL);
	}

	arcOutput.width = hw.is->right - hw.is->left, arcOutput.height = HEIGHT;
	arcOutput.frameRate = hw.is->rate;
	arcOutput.soundRate = hw.mix;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG((board.ram + PORTS_AT / 2)), RAM - PORTS_AT, 0x110000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.ram, SCROLLS, 0x100000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (board.ram + SCROLLS / 2), 0x1000, 0x103000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (board.ram + COLOR_RAM / 2), 2 * COLORS, 0x104000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) (board.ram + OBJECTS / 2), 2 * LISTED, 0x108000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) (board.ram + 0x9000 / 2), PORTS_AT - 0x9000, 0x109000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStreamPart(&said[0]);
	arcStreamPart(&said[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	eepromPower(&eeprom, true);
	for (unsigned n = 0; n < CHIPS; n++) {
		oki6295Power(&board.oki[n], true);
		arcStreamSet(&said[n], (double) hw.is->okiHertz / oki6295Clocks(true), hw.mix, n && !hw.is->wide ? 0 : 16);
	}
	board.light = 0xFF;
	board.oki[hw.is->wide].bank = hw.is->banked ? 0x60000 : 0;  // the first
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS));
	show();
	saidTo(0, TICKS);
	saidTo(1, TICKS);
	unsigned const n = hw.mix / hw.is->rate;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&said[0], sums, n);
	arcStreamMix(&said[1], sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS));
	int64_t const samples = arcClockFrame(&board.okiClock, TICKS);
	oki6295Frame(&board.oki[0], samples);
	oki6295Frame(&board.oki[1], samples);
	eepromFrame(&eeprom, TICKS / hw.is->rate);
}

static void mode(void) {
}

const struct ArcBoard edevicesBoard = { "Electronic Devices' boards", load, unload, power, frame, mode };
