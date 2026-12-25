/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/mrdo.cpp and mrdo_v.cpp (BSD-3-Clause). */

#include "mrdo.h"
#include "universal.h"

#include <string.h>

// A Z80, two SN76489s and two maps, of which the one in front stands still. A PAL looks at every byte that is written to that one's memory, and
// answers the program when it asks.
enum { HERTZ = 4100000, COPY_HERTZ = 4000000, DOTS_HERTZ = 4900000 };  // crystals of 8.2 and 19.6 MHz, and the copy's of 8
enum { MAIN };                                        // the processor
enum { P1, P2, DSW1, DSW2 };                          // ports
enum { TURNED, SCROLL_X, SCROLL_Y, ANSWER };          // small.registers
enum { BACK = 0, FRONT = 0x800, MAP_SIZE = 0x800, CODES = 0x400, RAM = 0x1000, RAM_SIZE = 0x1000, SPRITES = 0x2000, SPRITES_SIZE = 0x100,
	RAM_ALL = 0x2100 };                               // small.ram
enum { SIDE = 32, SETS = 64, SPRITE_SETS = 16, COLORS = 256, TABLE = 0x40, PROMS = 0x60 };

static struct {
	struct ArcTiles tiles[2], sprites;                // of the front map, and of the one behind it
	uint16_t clear[SETS][4], solid[SETS][4], sprite[SPRITE_SETS][4];
	uint8_t answers[256];                             // the PAL's to each byte
	bool known, guarded;                              // they are; there is a PAL at all
} hw;

// --- What the processor sees ---

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = small.registers[TURNED];
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	// (Other sets' programs compare the PAL's answer with the byte of their ROM that HL points to. By the PAL's dump it can't answer so. MAME gives that byte.)
	case 0x9803: return hw.known ? small.registers[ANSWER] : hw.guarded ? *smallRom(MAIN, arcZ80Hl(), 1) : 0;
	case 0xA000: return smallPort(P1);
	case 0xA001: return smallPort(P2);
	case 0xA002: return smallPort(DSW1);
	case 0xA003: return smallPort(DSW2);
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8800 && at < 0x9000) {
		small.ram[FRONT + (at & 0x7FF)] = data;
		small.registers[ANSWER] = hw.answers[data];
	} else if (at >= 0xF000) {
		if (at < 0xF800) {
			small.registers[SCROLL_X] = data;
		} else {                                      // (the picture that is turned moves the same way)
			small.registers[SCROLL_Y] = (uint8_t) (small.registers[TURNED] ? -data : data);
		}
	} else if (at == 0x9800) {
		small.registers[TURNED] = data & 1;
		turnSet();
	} else if (at == 0x9801 || at == 0x9802) {
		smallSoundWrite(at == 0x9802, 0, data);
	}
}

// --- The picture ---

static void line(unsigned n) {
	if (n == UNIVERSAL_BLANK) {
		smallIrqOnce(MAIN);
	}
}

static struct ArcCell cellOf(const uint8_t* map, unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = map[at];
	return (struct ArcCell) { map[CODES + at] | (how & 0x80u) << 1, how & 0x40 ? hw.solid[how & 63] : hw.clear[how & 63], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cellOf(small.ram + FRONT, column, row);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(small.ram + BACK, column, row);
}

static void show(struct KonamiPicture* p) {
	static const struct SmallLayer front = { &hw.tiles[0], SIDE, SIDE, frontCell }, back = { &hw.tiles[1], SIDE, SIDE, backCell };
	bool const turned = smallHw.turnX;
	konamiPictureFill(p, 0);
	smallLayer(p, NULL, &back, small.registers[SCROLL_X], small.registers[SCROLL_Y]);
	smallLayer(p, NULL, &front, 0, 0);
	for (unsigned i = SPRITES_SIZE / 4; i-- > 0;) {
		const uint8_t* const s = small.ram + SPRITES + 4 * i;
		if (s[1]) {
			int const x = s[3], y = 256 - s[1];
			smallSprite(p, &hw.sprites, s[0] % hw.sprites.count, hw.sprite[s[2] & 15], !(s[2] & 0x10) == turned, !(s[2] & 0x20) == turned,
				turned ? 240 - x : x, turned ? 240 - y : y);
		}
	}
}

// --- Loading ---

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

// A color's bits come from two PROMs, two from each, through resistors of 150, 120, 100 and 75 ohms to a wire with 220 ohms to ground, and a diode
// that takes 0.7 V of 1.
static bool colorsLoad(void) {
	static const double ohms[4] = { 150, 120, 100, 75 };
	const struct ArcMemory* const proms = arcMemory("proms");
	uint32_t level[16];
	double volts[16];
	if (!proms || proms->size < PROMS) {
		return false;
	}
	for (unsigned i = 16; i-- > 0;) {
		double through = 0;
		for (unsigned bit = 0; bit < 4; bit++) {
			through += i >> bit & 1 ? 1 / ohms[bit] : 0;
		}
		volts[i] = through > 0 ? 220 / (220 + 1 / through) - 0.7 : 0;
		double const share = volts[i] / volts[15] * 255;  // (the highest one is 255 so)
		level[i] = share > 0 ? (uint32_t) share : 0;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const low = proms->data[0x20 + (i >> 3 & 0x1C) + (i & 3)], high = proms->data[(i & 0x1C) + (i & 3)];
		uint32_t color = 0;
		for (unsigned part = 0; part < 6; part += 2) {
			color = color << 8 | level[(low >> part & 3) | (high >> part & 3) << 2];
		}
		smallHw.colors[i] = color;
		hw.solid[i >> 2][i & 3] = (uint16_t) i, hw.clear[i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 4 * SPRITE_SETS; i++) {
		unsigned const both = proms->data[TABLE + (i & 0x1F)], color = i & 0x20 ? both >> 4 : both & 15;
		hw.sprite[i >> 2][i & 3] = i & 3 ? (uint16_t) (color | (color & 0x0C) << 3) : ARC_CLEAR;
	}
	return true;
}

// Where a GAL16V8 has taken the PAL's place its fuses are all there. It has eight outputs, each a register behind the sum of eight products. Each
// product has a line of 32 fuses, for the pins and the outputs by turns, as they are and turned over; a 0 joins one of them to it. Nothing depends on the
// outputs here, so that there is one answer to each byte.
static bool answersMake(void) {
	enum { HEAD = 4, FUSES = 2194, OUTPUTS = 8, PRODUCTS = 8, LINE = 4 };
	const struct ArcMemory* const m = arcMemory("pal16r6");
	if (!m || m->size < HEAD + OUTPUTS * PRODUCTS * LINE || ((uint32_t) m->data[2] << 8 | m->data[3]) != FUSES) {
		return false;
	}
	for (unsigned byte = 0; byte < 256; byte++) {
		uint32_t on = 0;                              // the lines' levels: 1 where one would hold a product down
		for (unsigned pin = 0; pin < 8; pin++) {
			on |= (byte >> (7 - pin) & 1 ? 2u : 1u) << 4 * pin;
		}
		uint8_t sums = 0;
		for (unsigned n = 0; n < OUTPUTS * PRODUCTS; n++) {
			const uint8_t* const f = m->data + HEAD + n * LINE;
			uint32_t const joined = ~(f[0] | (uint32_t) f[1] << 8 | (uint32_t) f[2] << 16 | (uint32_t) f[3] << 24);
			if (joined != UINT32_MAX && !(joined & on)) {
				sums |= (uint8_t) (0x80 >> n / PRODUCTS);
			}
		}
		hw.answers[byte] = (uint8_t) ~sums;
	}
	return true;
}

static bool boardLoad(void) {
	static const struct ArcLayout letters = { 8, 8, 2, 512, 64, { 0, 0x8000 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout shapes = { 16, 16, 2, 128, 512, { 4, 0 }, { 3, 2, 1, 0, 11, 10, 9, 8, 19, 18, 17, 16, 27, 26, 25, 24 },
		{ 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 480 } };
	const uint8_t* const rom = smallRom(MAIN, 0, 0x10000);
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + BACK, MAP_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + FRONT, MAP_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0xE000 };
	hw.known = answersMake(), hw.guarded = arcMemory("pal16r6") != NULL;
	if (!rom || !colorsLoad() || !arcTilesLoad(&hw.tiles[0], arcMemory("gfx1"), &letters) || !arcTilesLoad(&hw.tiles[1], arcMemory("gfx2"), &letters)
			|| !arcTilesLoad(&hw.sprites, arcMemory("gfx3"), &shapes)) {
		return false;
	}
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0x8000, 0x87FF, small.ram + BACK, small.ram + BACK);
	smallMap(MAIN, 0x8800, 0x8FFF, small.ram + FRONT, hw.known ? NULL : small.ram + FRONT);
	smallMap(MAIN, 0x9000, 0x90FF, NULL, small.ram + SPRITES);
	smallMap(MAIN, 0xE000, 0xEFFF, small.ram + RAM, small.ram + RAM);
	return true;
}

static void reset(void) {
	small.registers[ANSWER] = 0xFF;
}

#define SN(speed) { .kind = SMALL_S_SN, .hertz = speed, .gain = 0.5 }
static const struct SmallChip chips[] = { SN(HERTZ), SN(HERTZ), { .kind = SMALL_S_END } };

#define MACHINE(set, speed) { .name = set, .hertz = DOTS_HERTZ, .dots = UNIVERSAL_DOTS, .lines = UNIVERSAL_LINES, .left = UNIVERSAL_LEFT, \
	.width = UNIVERSAL_WIDTH, .first = UNIVERSAL_FIRST, .seen = UNIVERSAL_SEEN, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .reset = reset, \
	.map = turnSet, .line = line, .show = show, .chips = chips, .ports = { "P1", "P2", "DSW1", "DSW2" }, .ramAt = 0xE000, \
	.cpus = { { SMALL_Z80, speed, "maincpu", mainRead, mainWrite, NULL, NULL, false } } }
static const struct SmallMachine machines[] = { MACHINE("mrdo", HERTZ), MACHINE("mrdobl", COPY_HERTZ) };

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard mrdoBoard = { "Universal mrdo", load, smallUnload, smallPower, smallFrame, smallMode };
