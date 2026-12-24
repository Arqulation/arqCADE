/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/hexion.cpp (BSD-3-Clause). */

#include "hexion.h"
#include "k053252.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// All of it comes from 24 MHz. The 053252 is told to make lines of 768 dots, of which 512 are seen, and 288 of them, 256 of which are seen: with
// dots of 12 MHz that is a line of 64 us, and 54 pictures a second. (Until it is told, MAME has 60.)
enum { DOT_HERTZ = 12000000, DOTS = 768, LINES = 288, SEEN = 256, MAME_HERTZ = 9 * DOT_HERTZ, MAME_LINE = MAME_HERTZ / 60 / LINES };
enum { MAIN };                                                 // the processor
enum { P1, P2, SYSTEM, DSW1, DSW2, DSW3 };                     // ports
enum { BANK, WINDOW, PLANE, WHOSE, TILE_BANK, LINES_LEFT };    // small.registers
enum { WINDOW_PLANE = 0, WINDOW_MATHS = 2, WINDOW_CHOICE = 3 };  // what is at C000
enum { WORK = 0x0000, PLANES = 0x2000, MATHS = 0x6000, PLANE_SIZE = 0x2000, MATHS_SIZE = 0x800, RAM_ALL = 0x6800 };  // small.ram
enum { TIME = 13 };                                            // the 053252's register for the lines from one second interrupt to the next

static struct {
	struct K053252 timing;
	uint8_t turned, spare[7];
} board;
static struct {
	struct ArcTiles tiles;
	const struct ArcMemory* rom;                               // which the program can read
	uint16_t back[16][16], front[16][16];                      // pens
} hw;

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static void turned(void) {
	smallHw.turnX = smallHw.turnY = board.turned & 1;
}

static void reset(void) {
	power();
	board.timing.registers[K053252_LINES] = 1;
	turned();
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static void map(void) {
	smallMap(MAIN, 0x8000, 0x9FFF, smallRom(MAIN, (small.registers[BANK] & 15) * 0x2000u, 0x2000), NULL);
}

// The 052591 has a program of its own in this window, which nobody has dumped but the main program writes: it fills a plane, or clears 16 bytes in
// one. (MAME's simulation.)
static void mathsRun(void) {
	const uint8_t* const from = small.ram + MATHS;
	if (from[0] < 2) {
		memset(small.ram + PLANES + from[0] * PLANE_SIZE, from[1], PLANE_SIZE);
		return;
	}
	for (unsigned i = 0; i < 16; i++) {
		small.ram[PLANES + (from[4] & 1) * PLANE_SIZE + (((unsigned) (from[2] | from[3] << 8) + i) & (PLANE_SIZE - 1))] = 0;
	}
}

static void bankWrite(uint8_t data) {
	small.registers[BANK] = data;
	if (data & 0x40) {
		mathsRun();
	}
	small.registers[WHOSE] = data >> 7;                        // whose memory the window writes to: the 052591's own, where its program goes, or this
	map();
}

static uint8_t windowRead(unsigned at) {
	const uint8_t* const r = small.registers;
	if (r[TILE_BANK] && at < 0x1000) {
		uint32_t const from = (uint32_t) (r[TILE_BANK] & 0x7F) << 12 | at;
		return from < hw.rom->size ? hw.rom->data[from] : 0;
	}
	return r[WINDOW] == WINDOW_PLANE ? small.ram[PLANES + r[PLANE] * PLANE_SIZE + at] : r[WINDOW] == WINDOW_MATHS && at < MATHS_SIZE ? small.ram[MATHS + at] : 0;
}

static void windowWrite(unsigned at, uint8_t data) {
	uint8_t* const r = small.registers;
	if (r[WINDOW] == WINDOW_CHOICE && !at && data < 2) {
		r[PLANE] = data;
	} else if (r[WINDOW] == WINDOW_PLANE && r[WHOSE]) {
		small.ram[PLANES + r[PLANE] * PLANE_SIZE + at] = data;
	} else if (r[WINDOW] == WINDOW_MATHS && at < MATHS_SIZE && r[WHOSE]) {
		small.ram[MATHS + at] = data;
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0xC000 && at < 0xDFFF) {
		return windowRead(at & 0x1FFF);
	}
	switch (at & 0xFFF0) {
	case 0xF000: return k053252Read(&board.timing, at & 15, smallLine());
	default: break;
	}
	switch (at) {
	case 0xF400: return smallPort(DSW1);
	case 0xF401: return smallPort(DSW2);
	case 0xF402: return smallPort(P1);
	case 0xF403: return smallPort(P2);
	case 0xF440: return smallPort(DSW3);
	case 0xF441: return smallPort(SYSTEM);
	case 0xF540:
		smallWatchdog();
		return 0;
	default: return 0;
	}
}

static void boardWrite(uint16_t at, uint8_t data) {
	if (at >= 0xC000 && at < 0xDFFF) {
		windowWrite(at & 0x1FFF, data);
		return;
	}
	if ((at & 0xFFF0) == 0xF000) {
		k053252Write(&board.timing, at & 15, data);
		if ((at & 15) == K053252_DONE_1) {
			smallIrq(MAIN, false);
		} else if ((at & 15) == K053252_DONE_2) {
			smallNmi(MAIN, false);
		}
		if (k053252Complete(&board.timing)) {
			smallTimed();
		}
		return;
	}
	switch (at) {
	case 0xDFFF:
		small.registers[WINDOW] = data;
		break;
	case 0xF200:
		smallSoundWrite(0, 0, data);
		break;
	case 0xF480:
		bankWrite(data);
		break;
	case 0xF4C0:
		board.turned = data >> 5 & 1;
		turned();
		break;
	case 0xF500:
		small.registers[TILE_BANK] = data;
		break;
	default: break;
	}
}

static uint8_t hexionRead(uint16_t at) {
	return (at & 0xFF00) == 0xE800 ? smallSoundRead(1, at & 0xFF) : mainRead(at);
}

static void hexionWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFF00) == 0xE800) {
		smallSoundWrite(1, at & 0xFF, data);
	} else {
		boardWrite(at, data);
	}
}

static void hexionbWrite(uint16_t at, uint8_t data) {
	if (at == 0xF5C0) {
		smallSoundWrite(1, 0, data);
	} else {
		boardWrite(at, data);
	}
}

static uint32_t level(uint8_t bits) {                 // the usual resistors: 2.2 K, 1 K, 470 and 220 ohms, as MAME rounds them
	return (bits & 1u) * 0x0E + (bits >> 1 & 1u) * 0x1F + (bits >> 2 & 1u) * 0x43 + (bits >> 3 & 1u) * 0x8F;
}

static bool boardLoad(void) {
	const struct ArcMemory* const colors = arcMemory("proms");
	hw.rom = arcMemory("tiles");
	if (!colors || colors->size < 0x300 || !hw.rom) {
		return false;
	}
	uint32_t const half = (uint32_t) (hw.rom->size / 2) * 8;
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = (i & 2 ? 0 : half) + (i & 1) * 4 + (i & 4) * 2, layout.y[i] = 16 * i;
	}
	for (unsigned i = 0; i < 256; i++) {
		const uint8_t* const c = colors->data + i;
		smallHw.colors[i] = level(c[0]) << 16 | level(c[0x100]) << 8 | level(c[0x200]);
		hw.back[i / 16][i % 16] = (uint16_t) i, hw.front[i / 16][i % 16] = i % 16 ? (uint16_t) i : ARC_CLEAR;
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcWatched[0] = (struct ArcWork) { small.ram + WORK, 0x2000, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + PLANES, PLANE_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + PLANES + PLANE_SIZE, PLANE_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + WORK, 0x2000, 0xA000 };
	smallMap(MAIN, 0x0000, 0x7FFF, smallRom(MAIN, 0, 0x8000), NULL);
	smallMap(MAIN, 0xA000, 0xBFFF, small.ram + WORK, small.ram + WORK);
	return smallRom(MAIN, 0, 0x20000) && arcTilesLoad(&hw.tiles, hw.rom, &layout);
}

static void line(unsigned n) {
	if (n == SEEN) {
		smallIrq(MAIN, true);
	} else if (small.late && n > SEEN) {
		return;
	}
	// (A number that has not been written yet counts as 0: every line.)
	uint8_t* const left = &small.registers[LINES_LEFT];
	*left = (uint8_t) (*left ? *left - 1 : 0);
	if (!*left) {
		smallNmi(MAIN, true);
		*left = board.timing.registers[TIME];
	}
}

static struct ArcCell cellOf(unsigned plane, unsigned column, unsigned row) {
	const uint8_t* const from = small.ram + PLANES + plane * PLANE_SIZE + (row * 64 + column) * 4;
	return (struct ArcCell) { from[0] | (from[1] & 0x3Fu) << 8, (plane ? hw.back : hw.front)[from[2] & 15], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(0, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(1, column, row);
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer back = { &hw.tiles, 64, 32, backCell }, front = { &hw.tiles, 64, 32, frontCell };
	smallLayer(p, NULL, &back, -4, 4);
	smallLayer(p, NULL, &front, 0, 0);
}

static const struct SmallChip hexionChips[] = {
	{ .kind = SMALL_S_OKI, .hertz = 1056000, .gain = 0.5, .rom = "oki", .pin7 = true }, { .kind = SMALL_S_SCC, .hertz = 3000000, .gain = 0.5 },
	{ .kind = SMALL_S_END },
};
static const struct SmallChip hexionbChips[] = {
	{ .kind = SMALL_S_OKI, .hertz = 1056000, .gain = 0.5, .rom = "oki", .pin7 = true },
	{ .kind = SMALL_S_OKI, .hertz = 1056000, .gain = 0.5, .rom = "oki2" }, { .kind = SMALL_S_END },
};

#define MACHINE .hertz = DOT_HERTZ, .dots = DOTS, .lines = LINES, .width = 512, .seen = SEEN, .mameHertz = MAME_HERTZ, .mameLines = LINES, \
	.mameLine = MAME_LINE, .ram = RAM_ALL, .soundRate = 48000, .unload = unload, .power = power, .reset = reset, .loaded = turned, \
	.load = boardLoad, .map = map, .line = line, .show = show, \
	.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "hexion", .cpus = { { SMALL_Z80, 6000000, "maincpu", hexionRead, hexionWrite, NULL, NULL, false } }, .chips = hexionChips },
	{ MACHINE, .name = "hexionb", .cpus = { { SMALL_Z80, 6000000, "maincpu", mainRead, hexionbWrite, NULL, NULL, false } }, .chips = hexionbChips },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard hexionBoard = { "Konami hexion", load, smallUnload, smallPower, smallFrame, smallMode };
