/* Copyright (c) Nicola Salmoria, Allard van der Bas, Chris Hardy, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/timeplt.cpp, pooyan.cpp, rocnrope.cpp and machine/ticket.cpp (BSD-3-Clause). */

#include "timeplt.h"
#include "layers.h"
#include "small.h"
#include "timeplta.h"

#include <string.h>

// All of it comes from 18.432 MHz, dots of 6.144 MHz too. A map of 32 x 32 tiles, and sprites of 16 x 16 dots out of two lists: where across and which,
// and how and where down. An LS259 holds what the program switches; its flip turns the map only, and the program itself then puts its sprites elsewhere.
enum { MAIN_HERTZ = 1536000, BLANK = 240, FIRST = 16, SPRITES = 64, COLORS = 0x20, TURN = 240 };
enum { MAIN, SOUND };                                 // processors
enum { IN0, IN1, IN2, DSW1, DSW2, DSW3 };             // ports
enum { HOW = 0x0000, NUMBERS = 0x0400, OTHERS = 0x0800, LIST_0 = 0x1000, LIST_1 = 0x1100, SOUND_RAM = 0x1400, PENI_RAM = 0x1800 };  // small.ram
enum { LIST_SIZE = 0x40 };

static struct {                                       // the state of what pays out, on two of the boards
	uint32_t lines;                                   // until its switch turns over
	uint8_t runs;                                     // its motor
	uint8_t out;                                      // its switch: something is on the way out
	uint8_t spare[2];
} hopper;
static struct {
	struct ArcTiles tiles, sprites;
	uint16_t tilePens[32][16], spritePens[SPRITES][16];
	bool above;                                       // which kind of tiles is being drawn
} hw;

static void power(void) {
	memset(&hopper, 0, sizeof(hopper));
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static const uint8_t* prom(size_t size) {
	const struct ArcMemory* const m = arcMemory("proms");
	return m && m->size >= size ? m->data : NULL;
}

static void sprite(struct KonamiPicture* p, uint32_t tile, uint8_t color, bool flipX, bool flipY, int x, int y) {
	bool const turned = smallHw.turnX;                // (the whole picture will be, so that they are where they belong)
	smallSprite(p, &hw.sprites, tile, hw.spritePens[color], flipX != turned, flipY != turned, turned ? TURN - x : x, turned ? TURN - y : y);
}

static void watched(unsigned lists) {
	arcWatched[0] = (struct ArcWork) { small.ram + HOW, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + NUMBERS, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + lists, LIST_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + lists + LIST_1 - LIST_0, LIST_SIZE, 0 };
}

// --- timeplt: a Z80. Its program changes the sprites while the picture is drawn, for more of them than the lists hold ---
// psurge is a conversion of it, bikkuric and chkun are gambling games on boards after it.

enum { ASKS, UPRIGHT, SPEAK, SILENT, PICTURE, MOTOR };  // the switches

static void timepltTurn(void) {
	smallHw.turnX = smallHw.turnY = !smallIsOn(UPRIGHT);
}

static uint8_t timepltRead(uint16_t at) {
	if (at >> 12 != 0xC) {
		return 0xFF;
	}
	unsigned const line = smallLine();
	switch (at >> 8 & 3) {
	case 0: return (uint8_t) (line < 256 ? line : line - 8);  // (its counter begins at F8, for 264 lines)
	case 2: return smallPort(DSW2);
	case 3: return smallPort(at >> 5 & 3);
	default: return 0xFF;
	}
}

static void timepltSwitch(unsigned n, uint8_t data) {
	if (n == UPRIGHT || n == PICTURE) {
		smallDraw();
	}
	if (!smallSwitch(n, data)) {
		return;
	}
	switch (n) {
	case ASKS:
		if (!(data & 1)) {
			smallNmi(MAIN, false);
		}
		break;
	case UPRIGHT: timepltTurn(); break;
	case SPEAK: timepltaTrigger(data & 1); break;
	case SILENT: timepltaMute(data & 1); break;
	default: break;
	}
}

static void timepltWrite(uint16_t at, uint8_t data) {
	if (at >> 12 == 0xA || at >> 12 == 0xB) {          // the map and the sprites
		smallDraw();
		small.ram[at < 0xB000 ? at & 0x7FF : (at & 0x400 ? LIST_1 : LIST_0) + (at & 0xFF)] = data;
	} else if (at >> 12 == 0xC) {
		switch (at >> 8 & 3) {
		case 0: timepltaLatch(data); break;
		case 2: smallWatchdog(); break;
		case 3:
			if (at >= 0xC300 && at < 0xC310) {
				timepltSwitch(at >> 1 & 7, data);
			}
			break;
		default: break;
		}
	}
}

static bool timepltLoad(void) {
	static const uint8_t weights[5] = { 0x19, 0x24, 0x35, 0x40, 0x4D };  // of 1.2 k, 820, 560, 470 and 390 ohms
	const uint8_t* const from = prom(0x240);
	const uint8_t* const rom = smallRom(MAIN, 0, 0x6000);
	if (!from || !rom || !smallTilesFours(&hw.tiles, "tiles", 0, 0, 8, false) || !smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, false)
			|| !timepltaLoad(small.ram + SOUND_RAM)) {
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const wires = (unsigned) (from[i + COLORS] >> 1 | from[i] << 7);  // five for each of red, green and blue
		uint32_t color = 0;
		for (unsigned bit = 0; bit < 15; bit++) {
			color += wires >> bit & 1 ? (uint32_t) weights[bit % 5] << (16 - bit / 5 * 8) : 0;
		}
		smallHw.colors[i] = color;
	}
	smallPens(hw.spritePens, from + 0x40, SPRITES, 4, 0, SMALL_CLEAR_DOT);
	smallPens(hw.tilePens, from + 0x140, 32, 4, 0x10, SMALL_CLEAR_NONE);
	arcStatePart(&hopper, sizeof(hopper), NULL);
	watched(LIST_0);
	smallMap(MAIN, 0x0000, 0x5FFF, rom, NULL);
	smallMap(MAIN, 0xA000, 0xA7FF, small.ram + HOW, NULL);
	smallMap(MAIN, 0xA800, 0xAFFF, small.ram + OTHERS, small.ram + OTHERS);
	for (unsigned at = 0xB000; at < 0xC000; at += 0x100) {
		smallMap(MAIN, at, at + 0xFF, small.ram + (at & 0x400 ? LIST_1 : LIST_0), NULL);
	}
	return true;
}

static void timepltLine(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		smallNmi(MAIN, true);
	}
}

static struct ArcCell timepltCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = small.ram[HOW + at];
	bool const above = how & 0x10;
	return (struct ArcCell) { small.ram[NUMBERS + at] + ((how & 0x20u) << 3), above == hw.above ? hw.tilePens[how & 0x1F] : smallNothing,
		how & 0x40, how & 0x80 };
}

static struct ArcCell peniCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = small.ram[HOW + at];
	bool const above = how & 0x80;
	return (struct ArcCell) { small.ram[NUMBERS + at] + ((how & 0x60u) << 3), above == hw.above ? hw.tilePens[how & 0x1F] : smallNothing, false, false };
}

static void timepltDraw(struct KonamiPicture* p, struct ArcCell (*cell)(unsigned column, unsigned row)) {
	const struct SmallLayer map = { &hw.tiles, 32, 32, cell };
	hw.above = false;
	smallLayer(p, NULL, &map, 0, 0);
	for (unsigned at = LIST_SIZE - 2; at >= 0x10; at -= 2) {
		const uint8_t* const a = small.ram + LIST_0 + at;
		const uint8_t* const b = small.ram + LIST_1 + at;
		sprite(p, a[1], b[0] & 0x3F, !(b[0] & 0x40), b[0] & 0x80, a[0], 241 - b[1]);
	}
	hw.above = true;
	smallLayer(p, NULL, &map, 0, 0);
}

static void timepltShow(struct KonamiPicture* p) {
	if (smallIsOn(PICTURE)) {
		timepltDraw(p, timepltCell);
	} else {
		konamiPictureFill(p, arcMameLike ? hw.tilePens[0][0] : COLORS);  // (the latter is black)
	}
}

static uint8_t psurgeRead(uint16_t at) {
	return at == 0x6004 ? 0x80 : timepltRead(at);     // a chip that nobody has looked into
}

static void psurgeLine(unsigned n) {                  // the switches for the NMI and for the picture aren't there
	if (n == BLANK || n == FIRST) {
		smallNmi(MAIN, n == BLANK);
	}
}

static void psurgeShow(struct KonamiPicture* p) {
	timepltDraw(p, timepltCell);
}

static uint32_t hopperLines(void) {                   // a tenth of a second (MAME's guess)
	return smallHw.hertz / smallHw.dots / 10;
}

static void peniWrite(uint16_t at, uint8_t data) {
	bool const ran = smallIsOn(MOTOR);
	timepltWrite(at, data);
	if (smallIsOn(MOTOR) == ran) {
		return;
	}
	if (!ran) {
		hopper.runs = 1, hopper.out = 0, hopper.lines = hopperLines();
	} else {
		hopper.runs = 0, hopper.lines = hopper.out ? hopper.lines : 0;  // (it doesn't stop halfway)
	}
}

static uint8_t peniRead(uint16_t at) {
	uint8_t const data = timepltRead(at);
	bool const second = at >> 12 == 0xC && (at >> 8 & 3) == 3 && (at >> 5 & 3) == IN1;
	return second ? (uint8_t) ((data & ~2) | (hopper.out ? 0 : 2)) : data;
}

static void peniLine(unsigned n) {
	timepltLine(n);
	if (hopper.lines && !--hopper.lines) {
		hopper.out ^= 1;
		hopper.lines = hopper.runs ? hopperLines() : 0;
	}
}

static bool peniLoad(void) {
	if (!timepltLoad()) {
		return false;
	}
	for (unsigned i = 0; i < SPRITES; i++) {          // the sprites' two bits are the other way round
		uint16_t const one = hw.spritePens[i][1];
		hw.spritePens[i][1] = hw.spritePens[i][2], hw.spritePens[i][2] = one;
	}
	smallMap(MAIN, 0x6000, 0x67FF, small.ram + PENI_RAM, small.ram + PENI_RAM);
	return true;
}

static void peniShow(struct KonamiPicture* p) {
	if (smallIsOn(PICTURE)) {
		timepltDraw(p, peniCell);
	} else {
		konamiPictureFill(p, arcMameLike ? hw.tilePens[0][0] : COLORS);
	}
}

static void chkunSpeech(unsigned port, uint8_t data) {  // on the second AY-3-8910's port A
	if (!port && !(data & 0x40)) {
		smallSoundWrite(TIMEPLTA_CHIPS, 0, data & 15);
	}
	if (!port && !(data & 0x10)) {
		smallSoundWrite(TIMEPLTA_CHIPS, 1, 0);
	}
}

static const struct SmallChip chkunChips[] = {
	{ TIMEPLTA_PSG, .in = timepltaIn }, { TIMEPLTA_PSG, .out = chkunSpeech },
	{ .kind = SMALL_S_ADM, .hertz = 512000, .gain = 0.10, .rom = "tc8830f" }, { .kind = SMALL_S_END },
};

// --- pooyan: a Z80, and tiles of four bits ---

enum { POOYAN_ASKS, POOYAN_SPEAK, POOYAN_SILENT, POOYAN_UPRIGHT = 7 };

static void pooyanTurn(void) {
	smallHw.turnX = smallHw.turnY = !smallIsOn(POOYAN_UPRIGHT);
}

static uint8_t pooyanRead(uint16_t at) {
	if ((at & 0xA000) != 0xA000) {
		return 0;
	}
	switch (at >> 7 & 3) {
	case 0: return smallPort(DSW2);
	case 1: return smallPort(at >> 5 & 3);
	default: return 0;
	}
}

static void pooyanWrite(uint16_t at, uint8_t data) {
	if ((at & 0xA000) != 0xA000) {
		return;
	}
	unsigned const n = at & 7;
	switch (at >> 7 & 3) {
	case 0: smallWatchdog(); break;
	case 2: timepltaLatch(data); break;
	case 3:
		if (smallSwitch(n, data)) {
			if (n == POOYAN_ASKS && !(data & 1)) {
				smallNmi(MAIN, false);
			} else if (n == POOYAN_SPEAK) {
				timepltaTrigger(data & 1);
			} else if (n == POOYAN_SILENT) {
				timepltaMute(data & 1);
			}
			pooyanTurn();
		}
		break;
	default: break;
	}
}

static bool fourBits(const uint8_t* from, unsigned tiles, unsigned first, unsigned spriteTable) {
	if (!from || !smallTilesFours(&hw.tiles, "tiles", 0, 0, 8, true) || !smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, true)) {
		return false;
	}
	smallColors332(from, COLORS, 1000);
	smallPens(hw.tilePens, from + tiles, 16, 16, first, SMALL_CLEAR_NONE);
	smallPens(hw.spritePens, from + spriteTable, 16, 16, 0, SMALL_CLEAR_COLOR);
	return true;
}

static bool pooyanLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x8000);
	watched(LIST_0);
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0x8000, 0x8FFF, small.ram, small.ram);
	for (unsigned at = 0x9000; at < 0xA000; at += 0x100) {
		uint8_t* const list = small.ram + (at & 0x400 ? LIST_1 : LIST_0);
		smallMap(MAIN, at, at + 0xFF, list, list);
	}
	return rom && fourBits(prom(0x220), 0x20, 0x10, 0x120) && timepltaLoad(small.ram + SOUND_RAM);
}

static void pooyanLine(unsigned n) {
	if (n == BLANK && smallIsOn(POOYAN_ASKS)) {
		smallNmi(MAIN, true);
	}
}

static struct ArcCell pooyanCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[NUMBERS + at], hw.tilePens[how & 15], how & 0x40, how & 0x80 };
}

static void pooyanShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, 32, 32, pooyanCell };
	smallLayer(p, NULL, &map, 0, 0);
	for (unsigned at = 0x10; at < LIST_SIZE; at += 2) {
		const uint8_t* const a = small.ram + LIST_0 + at;
		const uint8_t* const b = small.ram + LIST_1 + at;
		sprite(p, a[1], b[0] & 15, !(b[0] & 0x40), b[0] & 0x80, a[0], TURN - b[1]);
	}
}

// --- rocnrope: a KONAMI-1. Its interrupts' vectors are RAM ---
// The original program has a byte that was encrypted for another address, at 703D, and runs as an ANDCC instead of the SBCA that rocnropek has there.
// MAME puts the latter in its place.

enum { ROPE_UPRIGHT, ROPE_SPEAK, ROPE_SILENT, ROPE_ASKS = 7 };
enum { ROPE_LISTS = 0x0000, ROPE_MAP = 0x0800, ROPE_LAST = 0x2000, ROPE_SOUND = 0x2100, ROPE_ALL = 0x2500, ROPE_SPRITES = 0x30, ODD_BYTE = 0x703D };

static void ropeTurn(void) {
	smallHw.turnX = smallHw.turnY = !smallIsOn(ROPE_UPRIGHT);
}

static uint8_t ropeRead(uint16_t at) {
	switch (at) {
	case 0x3000: return smallPort(DSW2);
	case 0x3080: case 0x3081: case 0x3082: return smallPort(at & 3);
	case 0x3083: return smallPort(DSW1);
	case 0x3100: return smallPort(DSW3);
	default: return 0;
	}
}

static void ropeWrite(uint16_t at, uint8_t data) {
	unsigned const n = at & 7;
	if (at == 0x8000) {
		smallWatchdog();
	} else if (at >= 0x8080 && at < 0x8088) {
		if (smallSwitch(n, data)) {
			if (n == ROPE_ASKS && !(data & 1)) {
				smallIrq(MAIN, false);
			} else if (n == ROPE_SPEAK) {
				timepltaTrigger(data & 1);
			} else if (n == ROPE_SILENT) {
				timepltaMute(data & 1);
			}
			ropeTurn();
		}
	} else if (at == 0x8100) {
		timepltaLatch(data);
	} else if (at >= 0x8182 && at <= 0x818D) {
		small.ram[ROPE_LAST + 0xF0 + at - 0x8180] = data;
	}
}

static void ropePower(void) {
	memcpy(small.ram + ROPE_LAST, smallRom(MAIN, 0xFF00, 0x100), 0x100);
	memset(small.ram + ROPE_LAST + 0xF2, 0, 12);
}

static bool ropeLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0x6000, 0xA000);
	arcWatched[0] = (struct ArcWork) { small.ram + ROPE_MAP + HOW, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + ROPE_MAP + NUMBERS, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + ROPE_LISTS + 0x400, LIST_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + ROPE_LISTS, LIST_SIZE, 0 };
	if (!rom || !fourBits(prom(0x220), 0x120, 0, 0x20) || !timepltaLoad(small.ram + ROPE_SOUND)) {
		return false;
	}
	if (arcMameLike && !strcmp(arcGame.set->init, "rocnrope")) {
		smallHw.decoded[MAIN][ODD_BYTE] = 0x92;
	}
	smallMap(MAIN, 0x4000, 0x5FFF, small.ram, small.ram);
	smallMap(MAIN, 0x6000, 0xFFFF, rom, NULL);
	const uint8_t* const opcodes = smallHw.bus6809[MAIN].opcodes[0xFF];
	smallMap(MAIN, 0xFF00, 0xFFFF, small.ram + ROPE_LAST, NULL);
	smallHw.bus6809[MAIN].opcodes[0xFF] = opcodes;
	return true;
}

static void ropeLine(unsigned n) {
	if (n == BLANK && smallIsOn(ROPE_ASKS)) {
		smallIrq(MAIN, true);
	}
}

static struct ArcCell ropeCell(unsigned column, unsigned row) {
	const uint8_t* const map = small.ram + ROPE_MAP + row * 32 + column;
	uint8_t const how = map[HOW];
	return (struct ArcCell) { map[NUMBERS] + ((how & 0x80u) << 1), hw.tilePens[how & 15], how & 0x40, how & 0x20 };
}

static void ropeShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, 32, 32, ropeCell };
	smallLayer(p, NULL, &map, 0, 0);
	for (unsigned at = ROPE_SPRITES; at >= 2; at -= 2) {
		const uint8_t* const a = small.ram + ROPE_LISTS + 0x400 + at - 2;
		const uint8_t* const b = small.ram + ROPE_LISTS + at - 2;
		sprite(p, a[1], b[0] & 15, b[0] & 0x40, !(b[0] & 0x80), TURN - a[0], b[1]);
	}
}

// --- The machines ---

#define MACHINE .hertz = SMALL_HERTZ_18, .width = 256, .first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, .unload = unload
#define SIXTY .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES
#define TIMEPLT MACHINE, SIXTY, .ram = 0x2000, .ramAt = 0xA000, .ports = { "IN0", "IN1", "IN2", "DSW0", "DSW1" }, .power = power, .reset = timepltTurn, \
	.loaded = timepltTurn

static const struct SmallMachine machines[] = {
	{ TIMEPLT, .name = "timeplt", .cpus = { { SMALL_Z80, 2 * MAIN_HERTZ, "maincpu", timepltRead, timepltWrite, NULL, NULL, false }, TIMEPLTA_SOUND },
		.chips = timepltaChips, .load = timepltLoad, .line = timepltLine, .show = timepltShow },
	{ TIMEPLT, .name = "psurge", .cpus = { { SMALL_Z80, 2 * MAIN_HERTZ, "maincpu", psurgeRead, timepltWrite, NULL, NULL, false }, TIMEPLTA_SOUND },
		.chips = timepltaChips, .load = timepltLoad, .line = psurgeLine, .show = psurgeShow },
	{ TIMEPLT, .name = "bikkuric", .cpus = { { SMALL_Z80, 2 * MAIN_HERTZ, "maincpu", peniRead, peniWrite, NULL, NULL, false }, TIMEPLTA_SOUND },
		.chips = timepltaChips, .load = peniLoad, .line = peniLine, .show = peniShow },
	{ TIMEPLT, .name = "chkun", .cpus = { { SMALL_Z80, 2 * MAIN_HERTZ, "maincpu", peniRead, peniWrite, NULL, NULL, false }, TIMEPLTA_SOUND },
		.chips = chkunChips, .load = peniLoad, .line = peniLine, .show = peniShow },
	{ MACHINE, .name = "pooyan", .cpus = { { SMALL_Z80, 2 * MAIN_HERTZ, "maincpu", pooyanRead, pooyanWrite, NULL, NULL, false }, TIMEPLTA_SOUND },
		.chips = timepltaChips, .ram = 0x1800, .ramAt = 0x8000, .ports = { "IN0", "IN1", "IN2", "DSW0", "DSW1" },
		.reset = pooyanTurn, .loaded = pooyanTurn, .load = pooyanLoad, .line = pooyanLine, .show = pooyanShow },
	{ MACHINE, SIXTY, .name = "rocnrope", .cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", ropeRead, ropeWrite, NULL, NULL, false }, TIMEPLTA_SOUND },
		.chips = timepltaChips, .ram = ROPE_ALL, .ramAt = 0x4000, .ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2", "DSW3" },
		.power = ropePower, .reset = ropeTurn, .loaded = ropeTurn, .load = ropeLoad, .line = ropeLine, .show = ropeShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard timepltBoard = { "Konami timeplt", load, smallUnload, smallPower, smallFrame, smallMode };
