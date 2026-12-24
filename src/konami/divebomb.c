/* Copyright (c) David Haywood, Phil Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/divebomb.cpp (BSD-3-Clause). */

#include "divebomb.h"
#include "k051316.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// Everything comes from 24 MHz: dots of 6 MHz, in the usual 384 to a line and 264 lines (MAME says 60 pictures a second). The three processors give
// each other bytes through four latches, each of which asks for an interrupt while its byte hasn't been read.
enum { MAIN_HERTZ = 6000000, SN_HERTZ = 3000000 };
enum { WIDTH = 256, BLANK = 224, SIDE = 32, DOWN = 16 };  // (the last: how far the front map is moved)
enum { MAIN, SPRITE, TURNING, CPUS };                 // processors: the first has the front map, the sound and the controls
enum { IN0, IN1, DSW1, DSW2, DSW3, DSW4, SYSTEM };    // ports
enum Latch { TO_SPRITE, TO_TURNING, FROM_SPRITE, FROM_TURNING, LATCHES };  // small.registers
enum { WAITING = LATCHES, BANK, HIDDEN, COLORS };     // which of them hold a byte that nobody has read; and others of the registers
enum { FRONT = 0x0000, SPRITES = 0x0800, WORK_1 = 0x1000, WORK_2 = 0x3000, WORK_3 = 0x5000, RAM_ALL = 0x7000 };  // small.ram
enum { BANK_SIZE = 0x4000 };
enum { FIRST_PEN = 0x000, SECOND_PEN = 0x400, FRONT_PEN = 0x800, SPRITE_PEN = 0xC00, BLACK_PEN = 0xD00 };

static struct {
	struct K051316 turned[2];
} board;
static struct {
	struct ArcTiles tiles, sprites;
	struct K051316Wiring turned[2];
	uint16_t tilePens[16][16], spritePens[16][16];
	const uint8_t* banks;
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	k051316Free(&hw.turned[0]);
	k051316Free(&hw.turned[1]);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	k051316Power(&board.turned[0]);
	k051316Power(&board.turned[1]);
}

static void reset(void) {
	board.turned[0].endless = board.turned[1].endless = 0;
	small.registers[HIDDEN] = 3;
}

// --- The latches ---

static void linesSet(void) {
	uint8_t const waits = small.registers[WAITING];
	smallIrq(MAIN, waits & (1 << FROM_SPRITE | 1 << FROM_TURNING));
	smallIrq(SPRITE, waits & 1 << TO_SPRITE);
	smallIrq(TURNING, waits & 1 << TO_TURNING);
}

static void latchWrite(enum Latch n, unsigned reader, uint8_t data) {
	smallTo(reader);
	small.registers[n] = data;
	small.registers[WAITING] = (uint8_t) (small.registers[WAITING] | 1 << n);
	linesSet();
}

static uint8_t latchRead(enum Latch n, unsigned writer) {
	smallTo(writer);
	small.registers[WAITING] = (uint8_t) (small.registers[WAITING] & ~(1 << n));
	linesSet();
	return small.registers[n];
}

// --- The processors ---

static uint8_t mainIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x10: return latchRead(FROM_TURNING, TURNING);
	case 0x20: return latchRead(FROM_SPRITE, SPRITE);
	case 0x30: return smallPort(IN0);
	case 0x31: return smallPort(IN1);
	case 0x32: return smallPort(DSW1);
	case 0x33: return smallPort(DSW2);
	case 0x34: return smallPort(DSW3);
	case 0x35: return smallPort(DSW4);
	case 0x36: return smallPort(SYSTEM);
	case 0x37: {
		smallTo(SPRITE);
		smallTo(TURNING);
		uint8_t const waits = small.registers[WAITING];
		return (uint8_t) ((waits >> FROM_TURNING & 1) | (waits >> FROM_SPRITE & 1) << 1);
	}
	default: return 0;
	}
}

static void mainOut(uint16_t port, uint8_t data) {
	enum { SOUNDS = 6 };
	uint8_t const n = port & 0xFF;
	if (n < SOUNDS) {
		smallSoundWrite(n, 0, data);
	} else if (n == 0x10) {
		latchWrite(TO_TURNING, TURNING, data);
	} else if (n == 0x20) {
		latchWrite(TO_SPRITE, SPRITE, data);
	}
}

static uint8_t spriteIn(uint16_t port) {
	return (port & 0xFF) == 0x80 ? latchRead(TO_SPRITE, MAIN) : 0;
}

static void spriteOut(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 0x80) {
		latchWrite(FROM_SPRITE, MAIN, data);
	}
}

static void map(void) {
	smallMap(TURNING, 0x8000, 0xBFFF, hw.banks + (small.registers[BANK] & 15) * BANK_SIZE, NULL);
}

static uint8_t turningIn(uint16_t port) {
	return (port & 0xFF) == 0x40 ? latchRead(TO_TURNING, MAIN) : 0;
}

static void turningOut(uint16_t port, uint8_t data) {
	uint8_t const n = port & 0xFF;
	switch (n) {
	case 0x00:                                        // the lines of the bank are the other way round
		small.registers[BANK] = (uint8_t) ((data >> 4 & 1) << 3 | (data >> 5 & 1) << 2 | (data >> 6 & 1) << 1 | data >> 7);
		map();
		break;
	case 0x10: board.turned[1].endless = !(data & 1); break;
	case 0x14: board.turned[0].endless = !(data & 1); break;
	case 0x12: case 0x13: {
		uint8_t const bit = (uint8_t) (1 << (n & 1));
		small.registers[HIDDEN] = (uint8_t) ((small.registers[HIDDEN] & ~bit) | (data & 1 ? bit : 0));
		break;
	}
	case 0x40: latchWrite(FROM_TURNING, MAIN, data); break;
	case 0x50: small.registers[COLORS] = data; break;
	default:
		if (n >= 0x20 && n < 0x40) {
			k051316Write(&board.turned[(n >> 4) - 2], n & 15, data);
		}
		break;
	}
}

// --- Loading ---

static void turnedCell(struct K051316Cell* c, unsigned color) {
	c->code |= (c->color & 3) << 8, c->color = color;
}

static void firstCell(struct K051316Cell* c) {
	turnedCell(c, FIRST_PEN / 0x100 + (small.registers[COLORS] >> 4 & 3));
}

static void secondCell(struct K051316Cell* c) {
	turnedCell(c, SECOND_PEN / 0x100 + (small.registers[COLORS] & 3));
}

static bool colorsLoad(const char* tag, unsigned count, unsigned first, bool downwards) {  // three PROMs each: blue, green, red
	static const struct ArcWire wire = { 4, { 2000, 1000, 470, 220 }, 0, 0 };
	uint8_t level[1][256];
	const struct ArcMemory* const proms = arcMemory(tag);
	if (!proms || proms->size < 3 * count) {
		return false;
	}
	arcWires(&wire, 1, level);
	for (unsigned i = 0; i < count; i++) {
		const uint8_t* const from = proms->data + i;
		smallHw.colors[first + (downwards ? i ^ 0xFF : i)] = (uint32_t) level[0][from[2 * count] & 15] << 16 | (uint32_t) level[0][from[count] & 15] << 8
			| level[0][from[0] & 15];
	}
	return true;
}

static bool tilesLoad(void) {
	const struct ArcMemory* const tiles = arcMemory("fgrom"), * const sprites = arcMemory("sprites");
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .step = 128, .plane = { 8, 0 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 24, 16, 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		if (i < 8) {
			tile.x[i] = i, tile.y[i] = i * 16;
		}
		sprite.x[i] = i < 8 ? i : i + 24, sprite.y[i] = i * 64;
	}
	if (!tiles || !sprites) {
		return false;
	}
	tile.count = (uint32_t) tiles->size / 16, sprite.count = (uint32_t) sprites->size / 128;
	for (unsigned color = 0; color < 16; color++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			hw.tilePens[color][dot] = dot ? (uint16_t) (FRONT_PEN + color * 4 + (dot & 3)) : ARC_CLEAR;
			hw.spritePens[color][dot] = dot ? (uint16_t) (SPRITE_PEN + color * 16 + dot) : ARC_CLEAR;
		}
	}
	return arcTilesLoad(&hw.tiles, tiles, &tile) && arcTilesLoad(&hw.sprites, sprites, &sprite);
}

static bool boardLoad(void) {
	static const char* const tags[2] = { "k051316_1", "k051316_2" };
	static void (*const cells[2])(struct K051316Cell* c) = { firstCell, secondCell };
	static const unsigned work[CPUS] = { WORK_1, WORK_2, WORK_3 };
	const struct ArcMemory* const banks = arcMemory("rozcpudata");
	uint8_t* const ram = small.ram;
	if (!banks || banks->size < 16 * BANK_SIZE || !tilesLoad() || !colorsLoad("k051316_1_pr", 0x400, FIRST_PEN, true)
			|| !colorsLoad("k051316_2_pr", 0x400, SECOND_PEN, true) || !colorsLoad("fg_proms", 0x400, FRONT_PEN, false)
			|| !colorsLoad("spr_proms", 0x100, SPRITE_PEN, false)) {
		return false;
	}
	hw.banks = banks->data;
	for (unsigned i = 0; i < 2; i++) {
		hw.turned[i].bits = 8, hw.turned[i].right = 8, hw.turned[i].down = -DOWN, hw.turned[i].cell = cells[i];
		if (!k051316Load(&hw.turned[i], tags[i])) {
			return false;
		}
	}
	for (unsigned i = 0; i < CPUS; i++) {
		const uint8_t* const rom = smallRom(i, 0, 0x8000);
		if (!rom) {
			return false;
		}
		smallMap(i, 0x0000, 0x7FFF, rom, NULL);
		smallMap(i, 0xE000, 0xFFFF, ram + work[i], ram + work[i]);
	}
	smallMap(MAIN, 0xC000, 0xC7FF, ram + FRONT, ram + FRONT);
	smallMap(SPRITE, 0xC000, 0xC7FF, ram + SPRITES, ram + SPRITES);
	for (unsigned i = 0; i < 2; i++) {
		smallMap(TURNING, 0xC000 + i * 0x1000, 0xC7FF + i * 0x1000, board.turned[i].ram, board.turned[i].ram);
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcWatched[0] = (struct ArcWork) { ram + FRONT, 0x800, 0 };
	arcWatched[1] = (struct ArcWork) { ram + SPRITES, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { board.turned[0].ram, K051316_RAM, 0 };
	arcWatched[3] = (struct ArcWork) { board.turned[1].ram, K051316_RAM, 0 };
	arcWatched[4] = (struct ArcWork) { ram + WORK_1, 0x2000, 0 };
	arcWork = (struct ArcWork) { ram + WORK_1, 0x2000, 0xE000 };
	return true;
}

static void loaded(void) {
	small.registers[WAITING] &= (1 << LATCHES) - 1;
	board.turned[0].endless &= 1, board.turned[1].endless &= 1;
}

// --- The picture ---

static void line(unsigned n) {
	for (unsigned i = 0; n == BLANK && i < CPUS; i++) {
		smallNmi(i, true);
		smallNmi(i, false);
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = small.ram[FRONT + 0x400 + at];
	return (struct ArcCell) { small.ram[FRONT + at] | (how & 3u) << 8, hw.tilePens[how >> 4], false, false };
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer front = { &hw.tiles, SIDE, SIDE, cell };
	size_t const from = (size_t) p->from * (size_t) p->width, count = (size_t) (p->to - p->from) * (size_t) p->width;
	for (size_t i = from; i < from + count; i++) {
		p->dots[i] = BLACK_PEN;
	}
	for (int i = 1; i >= 0; i--) {
		if (!(small.registers[HIDDEN] >> i & 1)) {
			k051316Draw(&board.turned[i], &hw.turned[i], p, K051316_SEEN, 0);
		}
	}
	for (const uint8_t* s = small.ram + SPRITES; s < small.ram + SPRITES + 0x800; s += 4) {
		uint32_t const tile = s[2] | (s[1] & 15u) << 8;
		smallSprite(p, &hw.sprites, tile, hw.spritePens[s[1] >> 4], false, false, s[0], s[3]);
		smallSprite(p, &hw.sprites, tile, hw.spritePens[s[1] >> 4], false, false, s[0], s[3] - 256);
	}
	smallLayer(p, NULL, &front, 0, DOWN);
}

// --- The machine ---

#define SOUND { .kind = SMALL_S_SN, .hertz = SN_HERTZ, .gain = 0.15 }
static const struct SmallChip chips[] = { SOUND, SOUND, SOUND, SOUND, SOUND, SOUND, { .kind = SMALL_S_END } };

static const struct SmallMachine machines[] = {
	{ .name = "divebomb", .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES, .width = WIDTH, .first = 0, .seen = BLANK, .ram = RAM_ALL,
		.ports = { "IN0", "IN1", "DSW1", "DSW2", "DSW3", "DSW4", "SYSTEM" }, .chips = chips, .turns = 4,
		.cpus = { { SMALL_Z80, MAIN_HERTZ, "fgcpu", NULL, NULL, mainIn, mainOut, false },
			{ SMALL_Z80, MAIN_HERTZ, "spritecpu", NULL, NULL, spriteIn, spriteOut, false },
			{ SMALL_Z80, MAIN_HERTZ, "rozcpu", NULL, NULL, turningIn, turningOut, false } },
		.load = boardLoad, .unload = unload, .power = power, .reset = reset, .map = map, .line = line, .show = show, .loaded = loaded },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard divebombBoard = { "Konami divebomb", load, smallUnload, smallPower, smallFrame, smallMode };
