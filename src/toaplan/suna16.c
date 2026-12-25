/* Copyright (c) Luca Elia
 * Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's suna/suna16.cpp, suna16.h, suna16_v.cpp and go2000.cpp (BSD-3-Clause). */

// SunA's 68000 boards of 1994 to 1996 (sunaq, bestbest, bssoccer, uballoon), and one of 2000 that has their sprites and two maps besides (go2000). All
// that they show are sprites: parts of 32 pages of 256 by 256 dots, whose tiles are written as a map's are. A Z80 has a YM2151, or a YM3526 and an
// AY-3-8910, and sends commands to one or two others, which play samples through DACs.

#include "suna16.h"
#include "pcmz80.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum { HEIGHT = 224, TOP = 16, CHIPS = 2, HALF = 0x8000, COLORS = 0x800, BANK = 0x100, CLEAR_PEN = 15, BEHIND = 0xFF, PAGE = 0x400, WIDEST = 384 };
enum Kind { UBALLOON, SUNAQ, BSSOCCER, BESTBEST, GO2000 };

static const struct Machine {
	const char* name;
	uint32_t hertz, rom;
	uint32_t ram, ramSize, color, colorSize, list, ports;
	uint32_t flip;               // where the picture's turn is written
	uint16_t colors;             // of 16 pens each
	uint16_t least;              // where the list of the sprites begins, in words from a chip's memory on
} machines[] = {
	[UBALLOON] = { "uballoon", 8000000, 0x100000, 0x800000, 0x4000, 0x200000, 0x200, 0x400000, 0x600000, 0x600004, 32, 0x7E00 },
	[SUNAQ] = { "sunaq", 6000000, 0x100000, 0x580000, 0x4000, 0x540000, 0x200, 0x5C0000, 0x500000, 0x500002, 32, 0x7E00 },
	[BSSOCCER] = { "bssoccer", 8000000, 0x200000, 0x200000, 0x4000, 0x400000, 0x200, 0x600000, 0xA00000, 0xA00002, 32, 0x7E00 },
	[BESTBEST] = { "bestbest", 6000000, 0x40000, 0x580000, 0x10000, 0x540000, 0x1000, 0x5C0000, 0x500000, 0x500002, 128, 0x7E00 },
	[GO2000] = { "go2000", 8000000, 0x40000, 0x200000, 0x4000, 0x800000, 0x1000, 0x600000, 0xA00000, 0, 128, 0x7C00 },
};

static struct {
	const struct Machine* m;
	enum Kind kind;
	struct ArcTiles tiles[CHIPS];
	const uint16_t *rom, *more;  // the program, which bestbest's 68000 also sees further up, and a second memory of data
} hw;
static struct {
	uint16_t ram[0x8000], color[COLORS], beside[0x7800];
	uint16_t list[CHIPS][2 * HALF];  // each chip's: the tiles' codes, then their colors
	uint8_t turned, colorBank;
	uint8_t guard;
	uint8_t spare[5];
} board;

// --- The 68000 ---

static uint8_t guardRead(uint32_t address) {
	switch (address) {                       // (uballoon's; what the chip does beyond these two answers isn't known)
	case 0xA00010: return (uint8_t) ((board.guard & 0x03) == 0x03 ? 2 : 0) | ((board.guard & 0x30) == 0x30);
	case 0xA00310: return 3;
	default: return 0;
	}
}

static uint16_t* colorAt(uint32_t address) {
	return address - hw.m->color < hw.m->colorSize ? &board.color[(board.colorBank * BANK + (address - hw.m->color) / 2) % COLORS] : NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const uint16_t* const color = colorAt(address);
	(void) mask;
	if (color) {
		return *color;
	}
	switch (hw.kind) {
	case UBALLOON:
		return address >= 0x400000 && address < 0x600000 ? board.list[0][address % 0x20000 / 2] : address >> 16 == 0xA0 ? guardRead(address) : 0;
	case BESTBEST:
		return address < 0x100000 ? hw.rom[address % hw.m->rom / 2] : address - 0x200000 < 0x100000 ? hw.more[(address - 0x200000) / 2]
			: address == 0x500018 ? board.guard : 0;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint16_t* const color = colorAt(address);
	if (color) {
		plainPut(color, data, mask);
	} else if (hw.kind == GO2000 && address == 0x620002 && mask & 0xFF) {
		pcmCommand(plainNow(), 0, (uint8_t) data);
	} else if (hw.kind != GO2000 && address == hw.m->ports && mask & 0xFF) {
		sideCommand(plainNow(), (uint8_t) data);
	} else if (hw.m->flip && address == hw.m->flip && mask & 0xFF) {
		board.turned = hw.kind == BESTBEST ? data >> 4 & 1 : data & 1;
		board.colorBank = hw.kind == BESTBEST ? 0 : data >> 2 & 1;
	} else if (hw.kind == UBALLOON && address >= 0x400000 && address < 0x600000) {
		plainPut(&board.list[0][address % 0x20000 / 2], data, mask);
	} else if (hw.kind == UBALLOON && address == 0xA00000 && mask & 0xFF) {
		board.guard = (uint8_t) data;
	} else if (hw.kind == BESTBEST && address == 0x500008 && mask & 0xFF) {
		switch (data & 0xFF) {
		case 0x00: board.guard ^= 9; break;
		case 0x08: board.guard ^= 2; break;
		case 0x0C: board.guard ^= 3; break;
		default: break;
		}
	}
}

// --- The Z80 of the music ---

static uint8_t soundRead(uint16_t address) {
	switch (address) {
	case 0xF800: return hw.kind == BESTBEST ? sideTake() : sideChipRead(sideNow(), 0, 0);
	case 0xF801: return hw.kind == BESTBEST ? 0 : sideChipRead(sideNow(), 0, 1);
	case 0xFC00: return hw.kind == BESTBEST ? 0 : sideTake();
	default: return 0;
	}
}

static void soundWrite(uint16_t address, uint8_t data) {
	uint64_t const now = sideNow();
	if (hw.kind == BESTBEST) {
		switch (address) {
		case 0xC000: case 0xC001: sideChipWrite(now, 0, address & 1, data); break;
		case 0xC002: case 0xC003: sidePsgWrite(now, 0, !(address & 1), data); break;
		case 0xF000: pcmCommand(now, 0, data); break;
		default: break;
		}
	} else if (address == 0xF800 || address == 0xF801) {
		sideChipWrite(now, 0, address & 1, data);
	} else if (address == (hw.kind == BSSOCCER ? 0xFD00 : 0xFC00)) {
		pcmCommand(now, 0, data);
	} else if (address == 0xFE00 && hw.kind == BSSOCCER) {
		pcmCommand(now, 1, data);
	}
}

// --- The picture ---

static uint16_t pens[128][16];

static void spritesDraw(struct ArcCanvas* c, unsigned chip) {
	const uint16_t *const codes = board.list[chip], *const kinds = codes + HALF;
	int const right = hw.kind == GO2000 ? 504 : 248;
	uint32_t const mask = hw.kind == GO2000 ? 0x1FFF : 0x3FFF;
	for (unsigned at = hw.m->least; at < HALF; at += 2) {
		unsigned const y = codes[at], x = codes[at + 1], size = kinds[at], tall = size & 0x80 ? 32 : size & 0x40 ? 4 : 2, wide = size & 0x40 ? 4 : 2;
		unsigned const page = y >> 12 | (x & 0x200) >> 5, left = wide == 4 ? (y >> 8 & 0xE) * 2 : (y >> 8 & 0xF) * 2, low = (size & 0xF) * 2;
		bool const flip = wide == 4 && y >> 8 & 1;
		int const from = (int) (x & 0xFF) - (int) (x & 0x100), top = (tall < 32 ? 0x100 : wide == 4 ? 0x120 : 0x130) - (int) (y & 0xFF) - (int) tall * 8;
		for (unsigned row = 0; row < tall; row++) {
			for (unsigned column = 0; column < wide; column++) {
				unsigned const cell = page * PAGE + (left + (flip ? wide - 1 - column : column)) % 32 * 32 + (low + row) % 32;
				uint16_t const tile = codes[cell % HALF];
				bool const flipX = (tile >> 14 & 1) != (unsigned) flip, flipY = tile >> 15 & 1;
				int const sx = from + (int) column * 8, sy = (top + (int) row * 8) & 0xFF;
				arcDraw(c, &hw.tiles[chip], (tile & mask) + (x >> 12) * 0x4000, pens[(kinds[cell % HALF] + board.colorBank * 16u) % hw.m->colors],
					flipX != board.turned, flipY != board.turned, board.turned ? right - sx : sx, (board.turned ? 248 - sy : sy) - TOP);
			}
		}
	}
}

// go2000's two maps, which lie before the sprites' pages
static void mapsDraw(struct ArcCanvas* c) {
	for (unsigned at = 0; at < 0x1000; at++) {
		uint16_t solid[16];
		const uint16_t* const own = pens[board.list[0][HALF + at] % hw.m->colors];
		memcpy(solid, own, sizeof(solid));
		solid[CLEAR_PEN] = (uint16_t) (solid[0] + CLEAR_PEN);
		arcDraw(c, &hw.tiles[0], board.list[0][at], at < 0x800 ? solid : own, false, false, (int) (at / 32 % 64) * 8, (int) (at % 32) * 8 - TOP);
	}
}

static void draw(void) {
	static uint16_t dots[WIDEST * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = arcOutput.width, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t const red = board.color[i] & 31, green = board.color[i] >> 5 & 31, blue = board.color[i] >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
		pens[i >> 4][i & 15] = (i & 15) == CLEAR_PEN ? ARC_CLEAR : (uint16_t) i;
	}
	arcCanvasStart(&canvas, BEHIND);
	if (hw.kind == GO2000) {
		mapsDraw(&canvas);
	}
	spritesDraw(&canvas, 0);
	if (hw.kind == BESTBEST) {
		spritesDraw(&canvas, 1);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static bool tilesLoad(unsigned n, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = from ? (uint32_t) from->size / 32 : 0, .step = 256, .plane = { 8, 12, 0, 4 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i / 4 * 16 + 3 - i % 4, l.y[i] = i * 32;
	}
	return arcTilesLoad(&hw.tiles[n], from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	pcmLoaded();
	board.turned &= 1, board.colorBank &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool soundLoad(void) {
	const struct ArcMemory* const rom = arcMemory("audiocpu");
	if (hw.kind == GO2000) {
		return true;
	}
	if (!rom || rom->size < 0x10000) {
		return false;
	}
	if (hw.kind == BESTBEST) {
		arcZ80Map(&sideBus, 0x0000, 0xBFFF, rom->data, NULL);
		arcZ80Map(&sideBus, 0xE000, 0xE7FF, sideRam, sideRam);
	} else {
		arcZ80Map(&sideBus, 0x0000, hw.kind == BSSOCCER ? 0x7FFF : 0xEFFF, rom->data, NULL);
		arcZ80Map(&sideBus, 0xF000, 0xF7FF, sideRam + 0x800, sideRam + 0x800);
		if (hw.kind == SUNAQ) {              // (its RAM begins at E830; the program writes to EFxx too, and never reads what the ROM has there)
			arcZ80Map(&sideBus, 0xE900, 0xEFFF, sideRam + 0x100, sideRam + 0x100);
		}
	}
	sideBus.readOther = soundRead, sideBus.writeOther = soundWrite;
	return true;
}

static bool partsLoad(void) {
	static const struct PsgWiring wiring = { .steps = 8 };
	struct ArcMemory* const more = arcMemory("user1");
	const struct Machine* const m = hw.m;
	bool const twice = hw.kind == BSSOCCER || hw.kind == BESTBEST;
	double const loud = hw.kind == BSSOCCER || hw.kind == BESTBEST ? 0.2 : 0.25;
	struct Plain with = {                    // 15,625 lines a second, 264 to a frame, as they were measured on bestbest's board. MAME gives the others 60 frames
		.hertz = m->hertz, .ticks = 15625 * 512, .line = 512, .lines = 264, .bottom = 240, .width = hw.kind == GO2000 ? WIDEST : 256, .height = HEIGHT,
		.rom = m->rom,
		.ram = { { m->ram, m->ramSize, board.ram }, { m->list, 0x20000, board.list[0] } },
		.ports = { { m->ports, "P1" }, { m->ports + 2, "P2" }, { m->ports + 4, "DSW1" }, { m->ports + 6, "DSW2" } },
		.asks = { { 240, 1 }, { 0, twice ? 2 : 0 } },
		.side = { .hertz = 3579545, .chip = SIDE_2151, .chips = 1, .chipHertz = 3579545, .gain = hw.kind == BSSOCCER ? 0.2 : 0.5, .stereo = true },
		.read = readOther, .write = writeOther, .draw = draw, .mix = pcmMix,
	};
	struct PcmZ80 const pcm[2] = {
		{ "pcm1", hw.kind == SUNAQ || hw.kind == BESTBEST ? 6000000 : 5333333, .fixed = hw.kind == UBALLOON ? 0x400 : hw.kind == BESTBEST ? 0 : 0x1000,
			.banks = hw.kind == UBALLOON ? 2 : hw.kind == BESTBEST ? 0 : 8, .bits = 4, .dacs = hw.kind == BESTBEST ? 4 : 2, .gain = loud },
		{ "pcm2", 5333333, .fixed = 0x1000, .banks = 8, .bits = 4, .dacs = 2, .gain = loud },
	};
	struct PcmZ80 const alone = { "soundcpu", 4000000, .fixed = 0x400, .banks = 8, .bits = 8, .dacs = 1, .asks = true, .gain = 0.25 };
	if (arcMameLike) {
		with.ticks = hw.kind == BESTBEST ? 591734 * 256 : 60 * 256 * 1000, with.line = hw.kind == BESTBEST ? 10000 : 1000, with.lines = 256;
	}
	if (m->colorSize < 0x1000) {
		with.ram[2] = (struct PlainRam) { m->color + m->colorSize, 0x1000 - m->colorSize, board.beside };
	}
	if (hw.kind == BSSOCCER) {
		static const char* const tags[6] = { "P1", "P2", "P3", "P4", "DSW1", "DSW2" };
		for (unsigned i = 0; i < 6; i++) {
			with.ports[i].at = m->ports + 2 * i, with.ports[i].tag = tags[i];
		}
	} else if (hw.kind == BESTBEST) {
		with.ram[2] = (struct PlainRam) { 0x541000, 0xF000, board.beside }, with.ram[3] = (struct PlainRam) { 0x5E0000, 0x20000, board.list[1] };
		with.ports[2].tag = "DSW", with.ports[3].tag = NULL;
		with.side = (struct Side) { .hertz = 6000000, .chip = SIDE_3526, .chips = 1, .asks = 1, .chipHertz = 3000000, .gain = 1.0,
			.psgs = 1, .psgHertz = 1500000, .psg = &wiring, .psgGain = 0.5 };
	} else if (hw.kind == GO2000) {
		with.ports[0].tag = "INPUTS", with.ports[1].tag = "DSW", with.ports[2].tag = NULL;
		with.side = (struct Side) { .hertz = 0 };
	}
	if (!tilesLoad(0, hw.kind == GO2000 ? "tiles" : "gfx1") || (hw.kind == BESTBEST && (!tilesLoad(1, "gfx2") || !more || more->size < 0x100000))) {
		return false;
	}
	if (!plainLoad(&with) || !soundLoad() || !(hw.kind == GO2000 ? pcmLoad(&alone, 1, with.ticks) : pcmLoad(pcm, hw.kind == BSSOCCER ? 2 : 1, with.ticks))) {
		return false;
	}
	if (hw.kind == BESTBEST) {
		arcWordsToHost(more->data, more->size);
		hw.more = (const uint16_t*) (const void*) more->data;
	}
	hw.rom = (const uint16_t*) (const void*) arcMemory("maincpu")->data;
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(arcGame.set->machine, machines[i].name)) {
			hw.m = &machines[i], hw.kind = (enum Kind) i;
		}
	}
	if (!hw.m || !partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), hw.m->ram };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.list[0], sizeof(board.list[0]), hw.m->list };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.list[1], sizeof(board.list[1]), 0x5E0000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), hw.m->color };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
	pcmPower();
}

static void mode(void) {
}

const struct ArcBoard suna16Board = { "SunA's 68000 boards", load, unload, power, plainFrame, mode };
