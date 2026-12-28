/* Copyright (c) Bryan McPhail, David Graves
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/superchs.cpp, superchs_v.cpp, gunbustr.cpp, groundfx.cpp, undrfire.cpp and undrfire_v.cpp
 * (BSD-3-Clause). */

// Taito's SZ boards, 1992 to 1994: a 68EC020, on two of them with a 68000 beside it; the Z boards' sprites, which a ROM puts
// together from small pieces; the TC0480SCP's backgrounds, and on the later three the TC0620SCC's behind them; and the F3's sound
// side (en.h). Each game has them at addresses of its own.

#include "sz.h"
#include "../adc0808.h"
#include "../eeprom.h"
#include "../simd.h"
#include "en.h"
#include "tc0100scn.h"
#include "tc0480scp.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// (Three ticks to a clock of the crystal: that makes MAME's frame a whole number of them as well.)
enum { BASE_HERTZ = 3 * 26686000, DOT_TICKS = 3 * 4, LINE_TICKS = 424 * DOT_TICKS, LINES_ALL = 262, TICKS_FRAME = LINES_ALL * LINE_TICKS };
enum { TICKS_FRAME_MAME = BASE_HERTZ / 60, DOG_FRAMES = 180, ADC_HERTZ = 500000 };  // (its authors' guesses)
enum { RAM = 0x20000, SHARED_RAM = 0x10000, SPRITE_RAM = 0x4000, COLORS = 0x4000, SPARE = 0x400, LINK_RAM = 0x800, SECOND_SPARE = 0x1000 };
enum { WIDTH = 320, LINES = 256, AREAS = 18, INPUTS = 8, PRIORITIES = 4 };
enum Kind {
	END, WORK, SHARED, SPRITES, PALETTE,
	BIG, BIG_REGS, TILES, TILES_REGS,  // the TC0480SCP, and the TC0620SCC
	SOUND, IO, ADC, GUNS, PRIORITY,
	CONTROL,                           // lamps and motors, and what holds the 68000 in reset
	LINK,                              // a RAM of bytes that another cabinet would see
	MIXES,                             // the RAM that says what is over what
	OTHER,                             // one for nothing that is known
};
struct Place {
	uint8_t kind;
	uint32_t first, last;
};
enum Mix { MIX_ONE_CHIP, MIX_MIRROR, MIX_ROADS, MIX_CHOSEN };  // what is over what: always the same; as a RAM says (one with a mirror, one with roads); or as the TC0360PRI is told
static const struct Machine {
	const char* name;
	uint32_t hertz, secondHertz;       // the 68EC020's; and the 68000's, or 0
	uint8_t blank, adc, secondBlank;   // the interrupts' levels
	uint8_t top;                       // the first line that is seen, of 256
	uint32_t release;                  // what lets the 68000 run
	uint8_t mix;
	bool deep;                         // the sprites have five bits to a dot, not four
	bool narrow;                       // colors of five bits each, not eight
	bool halves;                       // the game counts its pictures by the I/O chip's bit
	bool mirrored;                     // the picture is seen in a mirror
	bool ones;                         // nothing reads as ones
	bool locks;                        // the coin slots have them
	int8_t x, textY;                   // where the TC0480SCP's picture starts
	int8_t y;
	int16_t spritesX, spritesY;
	uint16_t colorBits;                // in every sprite's color
	const char* in[INPUTS];            // the I/O chip's
	const char* levels[INPUTS];        // the converter's
	struct Place places[AREAS];
} machines[] = {
#define SUPERCHS 20000000, 16000000, 2, 3, 4, 16, 0x200, MIX_ONE_CHIP, false, false, false
#define SUPERCHS_MORE false, true, 0x20, 0, 8, 48, -116, 0x100, { NULL, "COINS", "SWITCHES" }, { "WHEEL", "ACCEL" }, { \
	{ WORK, 0x100000, 0x11FFFF }, { SPRITES, 0x140000, 0x141FFF }, { BIG, 0x180000, 0x18FFFF }, { BIG_REGS, 0x1B0000, 0x1B002F }, { SHARED, 0x200000, 0x20FFFF }, \
	{ CONTROL, 0x240000, 0x240003 }, { PALETTE, 0x280000, 0x287FFF }, { SOUND, 0x2C0000, 0x2C07FF }, { IO, 0x300000, 0x300007 }, { ADC, 0x340000, 0x340007 } }
	{ "superchs", SUPERCHS, false, SUPERCHS_MORE },
	{ "chase3", SUPERCHS, true, SUPERCHS_MORE },
#define GUNBUSTR 16000000, 0, 4, 5, 0, 16, 0, MIX_ONE_CHIP, false, true, false, true, true
#define GUNBUSTR_MORE 0x20, -1, 8, 48, -116, 0x80, { "EXTRA", NULL, "INPUTS", "SPECIAL", NULL, NULL, NULL, "SYSTEM" }, { "1P_VRH", "1P_VRV", "2P_VRH", "2P_VRV" }, { \
	{ WORK, 0x200000, 0x21FFFF }, { SPRITES, 0x300000, 0x301FFF }, { CONTROL, 0x380000, 0x380003 }, { SOUND, 0x390000, 0x3907FF }, { IO, 0x400000, 0x400007 }, { ADC, 0x500000, 0x500007 }, \
	{ BIG, 0x800000, 0x80FFFF }, { BIG_REGS, 0x830000, 0x83002F }, { PALETTE, 0x900000, 0x901FFF }, { LINK, 0xC00000, 0xC03FFF } }
	{ "gunbustr", GUNBUSTR, true, GUNBUSTR_MORE },
	{ "gunbustrj", GUNBUSTR, false, GUNBUSTR_MORE },
#define PLACES_LATER { WORK, 0x200000, 0x21FFFF }, { SPRITES, 0x300000, 0x303FFF }, { CONTROL, 0x400000, 0x400003 }, { IO, 0x500000, 0x500007 }, { SOUND, 0x700000, 0x7007FF }, \
	{ BIG, 0x800000, 0x80FFFF }, { BIG_REGS, 0x830000, 0x83002F }, { TILES, 0x900000, 0x90FFFF }, { TILES_REGS, 0x920000, 0x92000F }, { PALETTE, 0xA00000, 0xA0FFFF }
	{ "groundfx", 20000000, 0, 4, 5, 0, 24, 0, MIX_MIRROR, true, false, true, false, false, true, 0x24, 0, 0, 44, -574, 0x100, { NULL, NULL, "BUTTONS", NULL, NULL, NULL, NULL, "SYSTEM" },
		{ "", "", "WHEEL", "ACCEL" }, { PLACES_LATER, { ADC, 0x600000, 0x600007 }, { MIXES, 0xB00000, 0xB003FF } } },
	{ "undrfire", 20000000, 0, 4, 0, 0, 24, 0, MIX_ROADS, true, false, true, false, false, true, 0x24, 0, 0, 44, -574, 0x100, { "INPUTS0", "INPUTS1", "INPUTS2", NULL, NULL, NULL, NULL, "SYSTEM" },
		{ "GUNX1", "GUNY1", "GUNX2", "GUNY2" }, { PLACES_LATER, { MIXES, 0xB00000, 0xB003FF }, { GUNS, 0xF00000, 0xF00007 } } },
	{ "cbombers", 20000000, 16000000, 4, 5, 4, 24, 0x1000, MIX_CHOSEN, true, false, false, false, false, true, 0x24, 0, 0, 80, -208, 0, { "INPUTS0", "INPUTS1", "INPUTS2", NULL, NULL, NULL, NULL, "SYSTEM" },
		{ "STEER" }, { PLACES_LATER, { ADC, 0x600000, 0x600007 }, { PRIORITY, 0xB00000, 0xB0000F }, { OTHER, 0xC00000, 0xC00007 }, { SHARED, 0xE00000, 0xE0FFFF } } },
};

static struct {
	const struct Machine* machine;
	const uint32_t* in[INPUTS];        // NULL for nothing, which reads as zeros
	const uint32_t* level[INPUTS];     // or as ones
	uint32_t frame;                    // how long one is
	const uint8_t* pieces;             // the sprites' 16 x 16 dots, a byte each
	uint32_t pieceCount;
	const uint16_t* lists;             // which pieces a sprite has
	const uint8_t* listsHigh;          // and the upper bits of their numbers, or NULL
	uint32_t listMask;
	uint32_t spriteWords;
	struct Tc0480Rom big;
	struct Tc0100Rom tiles;
	bool cut;                          // the main processor has done something that the rest has to see before it goes on
	bool hold;                         // the 68000's reset, from then on
} hw;

static struct {
	struct Arc68020 cpu;
	struct Arc68k second;
	struct ArcClock clock, secondClock;
	struct Adc0808 adc;
	uint16_t ram[RAM / 2], shared[SHARED_RAM / 2], sprites[SPRITE_RAM / 2], color[2 * COLORS], other[SPARE / 2];
	uint16_t secondRam[2][SHARED_RAM / 2], secondOther[SECOND_SPARE / 2];
	uint8_t link[LINK_RAM];
	uint8_t priority[16];
	uint8_t asks, secondAsks;          // for the blank's interrupt
	uint8_t odd;                       // which half of the game's picture this is
	uint8_t late;                      // it was switched on between two blanks
	uint8_t dog;                       // frames since the program last said that it is well, 0xFF before it ever has
	uint8_t coins;
	uint8_t spare[2];
} board;
static struct Tc0480 big;
static struct Tc0100 tiles;
static struct Eeprom eeprom;
static struct Arc68020Bus bus;
static struct Arc68kBus secondBus;

// --- The main processor's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68020Now());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * 1000000 / BASE_HERTZ);
}

static void interrupts(void) {
	const struct Machine* const m = hw.machine;
	int const blank = board.asks ? m->blank : 0, adc = board.adc.asks ? m->adc : 0;
	board.cpu.irq = blank > adc ? blank : adc;
	arc68kIrq(&board.second, board.secondAsks ? m->secondBlank : 0);
}

static void acknowledge(int level) {
	board.asks = level == hw.machine->blank ? 0 : board.asks;
	interrupts();
}

static void secondAcknowledge(int level) {
	(void) level;
	board.secondAsks = 0;
	interrupts();
}

static uint8_t ioRead(unsigned n) {
	uint8_t const value = hw.in[n] ? (uint8_t) *hw.in[n] : 0;
	switch (n) {
	case 3:
		return (value & 0x7F) | (uint8_t) (eepromOut(&eeprom, microseconds(nowTicks())) << 7) | (hw.machine->halves ? board.odd : 0);
	case 4:
		return board.coins;
	case 5: case 6:
		return 0xFF;
	default:
		return value;
	}
}

static void ioWrite(unsigned n, uint8_t data) {
	if (n == 0) {
		board.dog = 0;
	} else if (n == 3) {
		eepromSet(&eeprom, data & 0x10, data & 0x20, data & 0x40, microseconds(nowTicks()));
	} else if (n == 4) {
		board.coins = data;
		if (hw.machine->locks) {  // (the others are two coin counters)
			arcCoinLocks(3, ~data & 3);
		}
	}
}

static uint8_t gunRead(unsigned n) {
	unsigned const at = *hw.level[n >> 1 & 3] << 6;  // (more than the switches between two of them move it)
	return (uint8_t) (at >> (n & 1 ? 8 : 0));
}

static const struct Place* placeAt(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

static uint8_t byteRead(const struct Place* p, unsigned n) {
	switch (p->kind) {
	case SOUND:
		return enSharedRead(n);
	case IO:
		return ioRead(n);
	case ADC: {
		uint8_t const asks = board.adc.asks, data = adc0808Read(&board.adc);
		if (asks) {
			interrupts();
		}
		return data;
	}
	case GUNS:
		return gunRead(n);
	case PRIORITY:
		return board.priority[n];
	case LINK:
		return board.link[n & (LINK_RAM - 1)];
	default:
		return hw.machine->ones ? 0xFF : 0;
	}
}

static uint16_t* wordsOf(const struct Place* p) {
	switch (p->kind) {
	case BIG_REGS:
		return big.control;
	case TILES_REGS:
		return tiles.control;
	case MIXES: case OTHER:
		return board.other;
	default:
		return NULL;
	}
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return hw.machine->ones ? 0xFFFFFFFF : 0;
	}
	unsigned const n = address - p->first;
	const uint16_t* const words = wordsOf(p);
	if (words) {
		return (uint32_t) words[n / 2] << 16 | words[n / 2 + 1];
	} else if (p->kind == SOUND) {
		enTo(nowTicks());
	}
	uint32_t data = 0;
	for (unsigned i = 0; i < 4; i++) {
		data = data << 8 | (mask >> (24 - 8 * i) & 0xFF ? byteRead(p, n + i) : 0);
	}
	return data;
}

static void byteWrite(const struct Place* p, unsigned n, uint8_t data) {
	switch (p->kind) {
	case SOUND:
		enSharedWrite(n, data);
		break;
	case IO:
		ioWrite(n, data);
		break;
	case ADC:
		adc0808Start(&board.adc, n, (int64_t) nowTicks(), (int64_t) ADC0808_CLOCKS * BASE_HERTZ / ADC_HERTZ);
		hw.cut = true;
		arc68020Stop();
		break;
	case PRIORITY:
		board.priority[n] = data;
		break;
	case LINK:
		board.link[n & (LINK_RAM - 1)] = data;
		break;
	default:
		break;
	}
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return;
	}
	unsigned const n = address - p->first;
	if (p->kind == BIG_REGS) {
		tc0480Write(&big, n / 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		tc0480Write(&big, n / 2 + 1, (uint16_t) data, (uint16_t) mask);
	} else if (p->kind == TILES_REGS) {
		tc0100Write(&tiles, n / 2, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		tc0100Write(&tiles, n / 2 + 1, (uint16_t) data, (uint16_t) mask);
	} else if (p->kind == MIXES || p->kind == OTHER) {
		uint16_t* const two = board.other + n / 2;
		two[0] = (uint16_t) ((two[0] & ~(mask >> 16)) | (data & mask) >> 16);
		two[1] = (uint16_t) ((two[1] & ~mask) | (data & mask));
	} else if (p->kind == CONTROL) {
		if (mask & hw.machine->release) {
			bool const hold = !(data & hw.machine->release);
			if (hold != hw.hold) {
				hw.hold = hold, hw.cut = true;
				arc68020Stop();
			}
		}
	} else {
		if (p->kind == SOUND) {
			enTo(nowTicks());
		}
		for (unsigned i = 0; i < 4; i++) {
			if (mask >> (24 - 8 * i) & 0xFF) {
				byteWrite(p, n + i, (uint8_t) (data >> (24 - 8 * i)));
			}
		}
	}
}

static uint16_t secondReadOther(uint32_t address, uint16_t mask) {
	(void) address, (void) mask;
	return 0;
}

static void secondWriteOther(uint32_t address, uint16_t data, uint16_t mask) {
	(void) address, (void) data, (void) mask;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.secondClock.hertz = hw.machine->secondHertz, board.secondClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc68020Loaded(&board.cpu);
	arc68kLoaded(&board.second);
	board.cpu.held = 0;
	clockSet();
	board.clock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ;
	board.asks &= 1, board.secondAsks &= 1, board.odd &= 1, board.late &= 1;
	board.adc.done = board.adc.done < -TICKS_FRAME_MAME || board.adc.done > 2 * TICKS_FRAME_MAME ? 0 : board.adc.done;
	hw.hold = board.second.held;
	interrupts();
	eepromLoaded(&eeprom);
	enLoaded();
}

// The bits of a dot are in the four words of its line, the highest first; or in the five parts of the ROMs, in one order or the other
static uint8_t* straighten(const uint8_t* rom, size_t size) {
	bool const deep = hw.machine->deep, highFirst = hw.machine->mix == MIX_MIRROR;
	unsigned const planes = deep ? 5 : 4;
	size_t const part = size / 5, words = size / (2 * planes);
	uint8_t* const to = calloc(words ? words : 1, 16);
	for (size_t w = 0; to && w < words; w++) {
		for (unsigned i = 0; i < planes; i++) {
			const uint8_t* const two = deep ? rom + i * part + 2 * w : rom + 8 * w + 2 * i;
			unsigned const bits = (unsigned) two[0] << 8 | two[1], weight = deep && !highFirst ? i : planes - 1 - i;
			for (unsigned x = 0; x < 16; x++) {
				to[16 * w + x] |= (uint8_t) ((bits >> (15 - x) & 1) << weight);
			}
		}
	}
	return to;
}

enum { SIDE = 16, WIDEST = 64 };  // dots of a piece, and the most it is drawn with
static uint8_t places[2][WIDEST + 1][WIDEST + SIDE];  // which dot of its line each of a piece's is, for each width it is drawn with; and turned round

static void placesSet(void) {
	for (int w = 1; w <= WIDEST; w++) {
		for (int i = 0; i < w; i++) {
			places[0][w][i] = places[1][w][w - 1 - i] = (uint8_t) (i * ((SIDE << 16) / w) >> 16);
		}
	}
}

enum { ROWS_KNOWN = 1 << 17 };
static uint16_t rows[ROWS_KNOWN];  // a bit for each line of a piece that has a dot

static void rowsLook(void) {
	memset(rows, 0, sizeof(rows));
	for (uint32_t i = 0; i < hw.pieceCount && i < ROWS_KNOWN; i++) {
		for (unsigned y = 0; y < SIDE; y++) {
			uint64_t some[2];
			memcpy(some, hw.pieces + ((size_t) i * SIDE + y) * SIDE, sizeof(some));
			rows[i] |= (uint16_t) ((some[0] | some[1] ? 1 : 0) << y);
		}
	}
}

static bool pictures(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const pieces = arcMemory("sprites");
	const struct ArcMemory* const lists = arcMemory("spritemap");
	const struct ArcMemory* const listsHigh = arcMemory("spritemaphi");
	const struct ArcMemory* const back = arcMemory("tc0480scp");
	struct ArcMemory* const more = arcMemory("tc0620scc");
	const struct ArcMemory* const moreHigh = arcMemory("tc0620scc:hi_gfx");
	bool const two = m->mix != MIX_ONE_CHIP;
	if (!pieces || pieces->size < 0x1000 || !lists || lists->size < 0x80000 || !back || !tc0480RomSet(&hw.big, back->data, (uint32_t) back->size)
			|| (two && (!more || !tc0100RomSet(&hw.tiles, more->data, (uint32_t) more->size, false) || !moreHigh || moreHigh->size < more->size / 2))) {
		snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
		return false;
	}
	uint8_t* const dots = straighten(pieces->data, pieces->size);
	if (!dots) {
		snprintf(problem, size, "There isn't enough memory for this set");
		return false;
	}
	hw.pieceCount = (uint32_t) (pieces->size / (m->deep ? 160 : 128));
	free(pieces->data);  // (these take their place)
	hw.pieces = pieces->data = dots, pieces->size = (size_t) hw.pieceCount * 256;
	placesSet();
	rowsLook();
	hw.lists = (const uint16_t*) (const void*) lists->data, hw.listMask = 0x3FFFF;
	hw.listsHigh = listsHigh && listsHigh->size >= 0x40000 ? listsHigh->data : NULL;
	hw.big.x = m->x, hw.big.y = m->y, hw.big.textX = -1, hw.big.textY = m->textY, hw.big.turnedX = m->narrow ? -1 : 0;
	hw.big.colors = m->mix == MIX_CHOSEN ? 0x1000 : 0;
	if (two) {
		uint8_t* const joined = tc0100Joined(more->data, moreHigh->data, hw.tiles.count);
		if (!joined) {
			snprintf(problem, size, "There isn't enough memory for this set");
			return false;
		}
		free(more->data);  // (it takes their place)
		hw.tiles.tiles = hw.tiles.joined = more->data = joined, more->size = (size_t) hw.tiles.count * TC0100_JOINED;
		hw.tiles.x = 50, hw.tiles.y = 8;
	}
	return true;
}

static uint16_t* memoryOf(const struct Place* p) {
	switch (p->kind) {
	case WORK:
		return board.ram;
	case SHARED:
		return board.shared;
	case SPRITES:
		return board.sprites;
	case PALETTE:
		return board.color;
	case BIG:
		return big.ram;
	case TILES:
		return tiles.ram;
	default:
		return NULL;
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const second = arcMemory("sub");
	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	if (!m || !program || program->size < 0x100000 || (m->secondHertz && (!second || second->size < 0x40000))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	for (unsigned i = 0; i < INPUTS; i++) {
		static const uint32_t none = 0;
		hw.in[i] = m->in[i] ? arcPort(m->in[i]) : NULL;
		hw.level[i] = !m->levels[i] ? arcPort("") : *m->levels[i] ? arcPort(m->levels[i]) : &none;
	}
	if (m->mix == MIX_ONE_CHIP && !m->narrow) {
		static const uint32_t loud = 0x40;  // (a slider on the board: 0 is the loudest)
		hw.level[2] = &loud;
	}
	arcWordsToHost(program->data, program->size);
	if (!enLoad(BASE_HERTZ, problem, size) || !pictures(problem, size)) {
		return false;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68020Map(&bus, 0, m->mix == MIX_ONE_CHIP ? 0xFFFFF : (uint32_t) (program->size < 0x200000 ? program->size : 0x200000) - 1, program->data, NULL);
	for (const struct Place* p = m->places; p->kind != END; p++) {
		uint16_t* const memory = memoryOf(p);
		if (memory) {
			arc68020Map(&bus, p->first, p->last, memory, memory);
		}
		hw.spriteWords = p->kind == SPRITES ? (p->last - p->first + 1) / 2 : hw.spriteWords;
	}
	if (m->secondHertz) {
		bool const road = m->mix == MIX_ONE_CHIP;
		arcWordsToHost(second->data, second->size);
		memset(&secondBus, 0, sizeof(secondBus));
		secondBus.readOther = secondReadOther, secondBus.writeOther = secondWriteOther, secondBus.acknowledge = secondAcknowledge;
		arc68kMap(&secondBus, 0x000000, 0x03FFFF, second->data, NULL);
		if (road) {
			arc68kMap(&secondBus, 0x200000, 0x20FFFF, board.secondRam[0], board.secondRam[0]);
			arc68kMap(&secondBus, 0x600000, 0x60FFFF, NULL, big.ram);  // (only when it has found something wrong)
			arc68kMap(&secondBus, 0xA00000, 0xA00FFF, board.secondOther, board.secondOther);  // (the Z boards have a road there)
		}
		if (!road || m->mirrored) {
			arc68kMap(&secondBus, 0x400000, 0x40FFFF, board.secondRam[1], board.secondRam[1]);
		}
		arc68kMap(&secondBus, 0x800000, 0x80FFFF, board.shared, board.shared);
	}

	hw.frame = arcMameLike ? TICKS_FRAME_MAME : TICKS_FRAME;
	arcOutput.width = WIDTH, arcOutput.height = LINES - m->top;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.frame;
	arcOutput.soundRate = enRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), RAM, m->places[0].first };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) big.ram, sizeof(big.ram), 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0xA00000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, SPRITE_RAM, 0x300000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) (m->mix == MIX_ONE_CHIP ? board.shared : tiles.ram), SHARED_RAM, 0x900000 };

	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&tiles, sizeof(tiles), NULL);
	arcStatePart(&big, sizeof(big), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void soundPower(void) {
	enPower();
	enHold(false);  // (nothing holds it on these boards)
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&big, 0, sizeof(big));
	memset(&tiles, 0, sizeof(tiles));
	clockSet();
	eepromPower(&eeprom, true);
	soundPower();
	board.dog = 0xFF;
	hw.hold = hw.cut = false;
	arc68020Power(&board.cpu, &bus);
	if (hw.machine->secondHertz) {
		arc68kPower(&board.second, &secondBus);
	} else {
		board.second.held = 1, hw.hold = true;
	}
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

// --- The picture ---

static uint16_t picture[LINES + 1][WIDTH];  // (a line more than there is, for what is written behind the last one's edge)
static uint8_t over[LINES + 1][WIDTH];  // a bit for each of the sprites' priorities that is under what is there, and TAKEN once a sprite is, seen or not
enum { TAKEN = 0x80 };

typedef uint8_t Bytes __attribute__((vector_size(16)));
static inline Bytes bytesAt(Bytes from, Bytes which) {
#ifdef __clang__
	Bytes b;
	for (unsigned i = 0; i < SIDE; i++) {
		b[i] = from[which[i]];
	}
	return b;
#else
	return __builtin_shuffle(from, which);
#endif
}

// The first eight of two rows of bytes by turns, or the last
static inline Dots bytesPaired(Bytes low, Bytes high, bool last) {
#ifdef __clang__
	return last ? (Dots) __builtin_shufflevector(low, high, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31)
		: (Dots) __builtin_shufflevector(low, high, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
#else
	return last ? (Dots) __builtin_shuffle(low, high, (Bytes) { 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31 })
		: (Dots) __builtin_shuffle(low, high, (Bytes) { 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23 });
#endif
}

// A piece at any size: a sprite's own dots that are under something keep the later sprites out all the same. Sixteen dots at a time:
// what is behind the right edge is written as it was.
static void piece(uint32_t number, uint16_t color, bool flipX, bool flipY, int x, int y, int w, int h, int bottom, uint8_t under) {
	int const top = hw.machine->top;
	if (w < 1 || h < 1 || x >= WIDTH || x + w <= 0 || y >= bottom || y + h <= top) {
		return;
	}
	number %= hw.pieceCount;
	unsigned const some = number < ROWS_KNOWN ? rows[number] : 0xFFFF;
	if (!some) {
		return;
	}
	const uint8_t* const from = hw.pieces + (size_t) number * (SIDE * SIDE);
	int const stepY = (SIDE << 16) / h;
	int const firstX = x < 0 ? -x : 0, endX = x + w > WIDTH ? WIDTH - x : w;
	const uint8_t* const which = places[flipX][w];
	Bytes const zeros = { 0 }, taken = zeros + (uint8_t) TAKEN, hides = zeros + under, marks = taken | hides;
	Bytes const lanes = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	Dots const colors = (Dots) { 0 } + color;
	for (int j = y < top ? top - y : 0; j < h && y + j < bottom; j++) {
		int const row = (flipY ? h - 1 - j : j) * stepY >> 16;
		if (!(some >> row & 1)) {
			continue;
		}
		Bytes dots;
		memcpy(&dots, from + row * SIDE, sizeof(dots));
		for (int i = firstX; i < endX; i += SIDE) {
			uint16_t* const to = picture[y + j] + x + i;
			uint8_t* const mark = over[y + j] + x + i;
			Bytes at, there;
			memcpy(&at, which + i, sizeof(at)), memcpy(&there, mark, sizeof(there));
			Bytes const dot = bytesAt(dots, at);
			Bytes const open = (Bytes) (dot != 0) & (Bytes) (there < TAKEN) & (Bytes) (lanes < (uint8_t) (endX - i)), seen = open & (Bytes) ((there & hides) == 0);
			there |= open & marks;
			memcpy(mark, &there, sizeof(there));
			dotsStore(to, dotsPick(bytesPaired(seen, seen, false), bytesPaired(dot, zeros, false) + colors, dotsLoad(to)));
			dotsStore(to + 8, dotsPick(bytesPaired(seen, seen, true), bytesPaired(dot, zeros, true) + colors, dotsLoad(to + 8)));
		}
	}
}

// Four longwords each: the number, how wide it is and whether it is turned round; nothing; its priority, color and place; and how
// high it is, of how many pieces, whether it is upside down and its line. The first of them are in front.
static void sprites(void) {
	const struct Machine* const m = hw.machine;
	bool const chosen = m->mix == MIX_CHOSEN, up = m->mix == MIX_MIRROR || m->mix == MIX_ROADS;  // (up: lines are counted from the bottom)
	for (uint32_t at = 0; at < hw.spriteWords; at += 8) {
		const uint16_t* const w = board.sprites + at;
		uint32_t const number = w[1] & (chosen ? 0xFFFF : 0x7FFF);
		if (!number) {
			continue;
		}
		bool const turned = w[0] >> 7 & 1, large = w[6] >> 2 & 1, down = (w[6] >> 1 & 1) != !up;
		int const wide = (w[0] & 0x7F) + 1, high = ((w[6] & 1) << 6 | w[7] >> 10) + 1, across = large ? 4 : 2;
		unsigned const priority = w[4] >> 2 & 3;
		unsigned color = (w[4] & 3u) << 6 | w[5] >> 10 | m->colorBits;
		int x = w[5] & 0x3FF, y = w[7] & 0x3FF;
		y = (up ? -y & 0x3FF : y) + m->spritesY + (m->narrow && down ? 0x80 - high : 0);
		x -= x > 0x340 ? 0x400 : 0, y -= y > 0x340 ? 0x400 : 0;
		x -= m->spritesX;
		color |= m->mix >= MIX_ROADS ? priority << 6 : 0;
		uint16_t const base = (uint16_t) (m->deep ? color >> 1 << 5 : color << 4);
		for (int j = 0; j < across; j++) {
			int const top = y + j * high / across, tall = y + (j + 1) * high / across - top;
			for (int i = 0; i < across; i++) {
				int const left = x + i * wide / across, broad = x + (i + 1) * wide / across - left;
				uint32_t const entry = ((number << 2) + (uint32_t) ((down ? across - 1 - j : j) * across + (turned ? across - 1 - i : i))) & hw.listMask;
				uint32_t const code = hw.lists[entry];
				if (chosen) {
					piece(code | (hw.listsHigh ? (uint32_t) hw.listsHigh[entry] << 16 : 0), base, !turned, down, left, top, broad, tall, LINES, (uint8_t) (1 << priority));
				} else if (code != 0xFFFF) {
					piece(code, base, !turned, down, left, top, broad, tall, LINES, (uint8_t) (1 << priority));
				}
			}
		}
	}
}

struct Layer {
	uint8_t tiles;   // of the TC0620SCC, not of the TC0480SCP
	uint8_t number, whole;
	uint8_t hides;   // the sprites' priorities that are under it
};

static void layerLine(const struct Layer* l, int y) {
	if (l->tiles) {
		tc0100Line(&tiles, &hw.tiles, l->number, y, WIDTH, l->whole, picture[y], over[y], l->hides);
	} else {
		tc0480Line(&big, &hw.big, l->number, y, WIDTH, l->whole, picture[y], over[y], l->hides);
	}
}

// Where every layer and every priority has a place from 0 to 15, which the TC0360PRI is told
static unsigned chosenLayers(struct Layer* to, const uint8_t* order) {
	const uint8_t* const p = board.priority;
	uint8_t const back = (uint8_t) tc0100Bottom(&tiles);
	uint8_t const sprite[PRIORITIES] = { p[8] & 15, p[8] >> 4, p[9] & 15, p[9] >> 4 };
	const struct { struct Layer layer; uint8_t place; } all[] = {
		{ { 1, back, 1, 0 }, p[7] >> 4 }, { { 1, back ^ 1, 0, 0 }, p[7] & 15 },
		{ { 0, order[0], 0, 0 }, p[5] & 15 }, { { 0, order[1], 0, 0 }, p[5] >> 4 }, { { 0, order[2], 0, 0 }, p[4] & 15 }, { { 0, order[3], 0, 0 }, p[4] >> 4 },
		{ { 0, TC0480_TEXT, 0, 0 }, p[6] >> 4 },
	};
	unsigned n = 0;
	for (unsigned place = 0; place < 16; place++) {
		for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
			if (all[i].place == place) {
				to[n] = all[i].layer;
				for (unsigned s = 0; s < PRIORITIES; s++) {
					to[n].hides |= (uint8_t) ((place >= sprite[s]) << s);
				}
				n++;
			}
		}
	}
	return n;
}

// Two of the boards have a RAM that the program fills with whose dot is seen, and how bright that is in eighths, for whatever the sprites,
// the TC0620SCC and the TC0480SCP have in one place: which of the three have a dot there, which layer the TC0480SCP's is of (the fifth is
// its text) and the TC0620SCC's (the first is its text), and the sprite's priority. One game fades its pictures with it, and dims them
// behind the count to its end. The other shows a mirror by it: the road and the cars in there are seen only where the text has a dot.
// (Worked out from what the two games write there. MAME leaves this RAM alone and has rules of its own.)
static uint8_t bright[LINES][WIDTH];

// What that RAM says for what is in one place, and where to look for it: by the sprite's bits, the TC0620SCC's and the TC0480SCP's
enum { SPRITE = 1, SMALL = 2, LARGE = 3, SMALL_DOT = 63 };
struct Blend {
	uint8_t seen[SPARE];
	uint16_t sprite[16], small[8], large[32];
};

// A line of it. `to` has the sprites' dots, and `light` gets how bright each dot is.
static void mixLine(const struct Blend* m, const uint8_t* sprite, const uint16_t* small, const uint8_t* smallBits, const uint16_t* large, const uint8_t* largeBits, uint16_t* to, uint8_t* light) {
	_Static_assert(WIDTH % 8 == 0, "eight dots at a time");
	typedef uint8_t Marks __attribute__((vector_size(8)));
	uint64_t const ones = UINT64_C(0x0101010101010101);
	for (int x = 0; x < WIDTH; x += 8) {
		uint64_t a, b, c;
		memcpy(&a, sprite + x, 8), memcpy(&b, smallBits + x, 8), memcpy(&c, largeBits + x, 8);
		if (a == (a & 0xFF) * ones && b == (b & 0xFF) * ones && c == (c & 0xFF) * ones) {  // the same in all eight, but for whether the TC0620SCC's dots are clear
			unsigned const at = m->sprite[a & 15] | m->small[b & 7] | m->large[c & 31];
			unsigned const clear = m->seen[at], dot = m->seen[at | 2];
			Dots const one = dotsLoad(small + x), where = (Dots) ((one & SMALL_DOT) != 0);
			Dots const says = (where & (uint16_t) dot) | (~where & (uint16_t) clear), which = says & 15;
			Dots const isSmall = (Dots) (which == SMALL), isLarge = (Dots) (which == LARGE);
			dotsStore(to + x, dotsPick(isSmall, one, dotsPick(isLarge, dotsLoad(large + x), dotsLoad(to + x))));
			Marks const lit = __builtin_convertvector((says >> 4) & ((Dots) (which == SPRITE) | isSmall | isLarge), Marks);
			memcpy(light + x, &lit, sizeof(lit));
			continue;
		}
		for (int i = x; i < x + 8; i++) {
			unsigned const at = m->sprite[sprite[i] & 15] | m->small[smallBits[i] & 7] | (small[i] & SMALL_DOT ? 2 : 0) | m->large[largeBits[i] & 31];
			unsigned const which = m->seen[at] & 15;
			light[i] = which >= SPRITE && which <= LARGE ? m->seen[at] >> 4 : 0;
			to[i] = which == SMALL ? small[i] : which == LARGE ? large[i] : to[i];
		}
	}
}

static void mixed(const uint8_t* order) {
	uint8_t const back = (uint8_t) tc0100Bottom(&tiles);
	struct Blend mix = { { 0 }, { 0 }, { 0 }, { 0 } };
	for (unsigned i = 0; i < SPARE; i++) {
		mix.seen[i] = (uint8_t) (board.other[i / 2] >> (i & 1 ? 0 : 8));
	}
	for (unsigned i = 1; i < 16; i++) {
		mix.sprite[i] = (uint16_t) ((i >= 8 ? 3 : i >= 4 ? 2 : i >= 2) << 8 | 4);
	}
	for (unsigned i = 0; i < 8; i++) {
		mix.small[i] = (uint16_t) ((i & 4 ? 1 : 2 + (i & 2 ? back ^ 1 : back)) << 6);
	}
	for (unsigned i = 1; i < 32; i++) {
		mix.large[i] = (uint16_t) ((i & 16 ? 5 : 1 + order[i & 8 ? 3 : i & 4 ? 2 : i & 2 ? 1 : 0]) << 3 | 1);
	}
	memset(picture, 0, sizeof(picture));
	memset(over, 0, sizeof(over));
	sprites();
	for (int y = hw.machine->top; y < LINES; y++) {
		uint16_t line[2][WIDTH] = { { 0 } };
		uint8_t bits[2][WIDTH] = { { 0 } };
		tc0100Line(&tiles, &hw.tiles, back, y, WIDTH, true, line[0], bits[0], 1);
		tc0100Line(&tiles, &hw.tiles, back ^ 1, y, WIDTH, false, line[0], bits[0], 2);
		tc0100Line(&tiles, &hw.tiles, TC0100_TEXT, y, WIDTH, false, line[0], bits[0], 4);
		for (unsigned i = 0; i < 4; i++) {
			tc0480Line(&big, &hw.big, order[i], y, WIDTH, false, line[1], bits[1], (uint8_t) (1 << i));
		}
		tc0480Line(&big, &hw.big, TC0480_TEXT, y, WIDTH, false, line[1], bits[1], 16);
		mixLine(&mix, over[y], line[0], bits[0], line[1], bits[1], picture[y], bright[y]);
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

// The other boards, and these as MAME has them
static void stacked(const uint8_t* order) {
	const struct Machine* const m = hw.machine;
	int const top = m->top;
	bool const two = m->mix != MIX_ONE_CHIP;
	struct Layer layers[8];
	unsigned n = 0;
	if (m->mix == MIX_CHOSEN) {
		n = chosenLayers(layers, order);
	} else {
		static const uint8_t hides[4][4] = { { 0, 0, 1, 3 }, { 1, 3, 7, 15 }, { 0, 1, 3, 7 }, { 0, 0, 1, 3 } };  // (sprites of the lowest priority aren't seen where a mirror's are)
		// (On the roads, whose lines have sizes of their own, every sprite is one priority higher: a rule of MAME's authors, from what is seen.)
		const uint8_t* const h = hides[m->mix == MIX_ONE_CHIP ? 0 : m->mix == MIX_MIRROR ? 1 : (big.control[15] & 3) == 3 ? 3 : 2];
		if (two) {
			uint8_t const back = (uint8_t) tc0100Bottom(&tiles);
			layers[n++] = (struct Layer) { 1, back, 1, 0 };
			layers[n++] = (struct Layer) { 1, back ^ 1, 0, 0 };
		}
		for (unsigned i = 0; i < 4; i++) {
			layers[n++] = (struct Layer) { 0, order[i], !two && !i, h[i] };
		}
		if (!two) {
			layers[n++] = (struct Layer) { 0, TC0480_TEXT, 0, 7 };
		} else if (m->mix == MIX_MIRROR) {
			layers[n++] = (struct Layer) { 1, TC0100_TEXT, 0, 0 };
		}
	}
	memset(picture, 0, sizeof(picture));
	memset(over, m->mix == MIX_MIRROR, sizeof(over));
	for (int y = top; y < LINES; y++) {
		for (unsigned i = 0; i < n; i++) {
			layerLine(&layers[i], y);
		}
	}
	sprites();
	if (two) {
		static const struct Layer text = { 1, TC0100_TEXT, 0, 0 }, more = { 0, TC0480_TEXT, 0, 0 };
		for (int y = top; y < LINES; y++) {
			if (m->mix != MIX_MIRROR) {
				layerLine(&text, y);
			}
			if (m->mix != MIX_CHOSEN) {
				layerLine(&more, y);
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	int const top = m->top;
	uint16_t const all = tc0480Order(&big);
	uint8_t const order[4] = { all >> 12 & 15, all >> 8 & 15, all >> 4 & 15, all & 15 };
	bool const told = (m->mix == MIX_MIRROR || m->mix == MIX_ROADS) && !arcMameLike;
	if (told) {
		mixed(order);
	} else {
		stacked(order);
	}

	static uint32_t shown[COLORS];
	unsigned const colors = m->narrow ? COLORS / 4 : COLORS;
	for (unsigned i = 0; i < colors; i++) {
		if (m->narrow) {
			unsigned const c = board.color[i];
			shown[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c);
		} else {
			shown[i] = (board.color[2 * i] & 0xFFu) << 16 | board.color[2 * i + 1];
		}
	}
	bool const turned = m->mirrored && !arcMameLike;
	for (int y = top; y < LINES; y++) {
		uint32_t* const to = arcPicture + (y - top) * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			uint32_t dot = shown[picture[y][x] & (colors - 1)];
			if (told && bright[y][x] < 8) {
				dot = ((dot & 0xFF00FF) * bright[y][x] >> 3 & 0xFF00FF) | ((dot & 0x00FF00) * bright[y][x] >> 3 & 0x00FF00);
			}
			to[turned ? WIDTH - 1 - x : x] = dot;
		}
	}
}

// --- A frame, from one blank's start to the next's ---

// Both to a time, or less far when the main processor has done something that the 68000 has to see: gives how far
static uint64_t turn(uint64_t ticks) {
	hw.cut = false;
	arc68020Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	if (hw.cut) {
		uint64_t const at = arcTicks(&board.clock, board.cpu.clock);
		ticks = at < ticks ? at : ticks;
	}
	arc68kRun(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
	if (hw.machine->secondHertz && hw.hold != board.second.held) {
		if (!hw.hold) {
			arc68kReset(&board.second, &secondBus);
		}
		board.second.held = hw.hold;
	}
	return ticks;
}

static void frame(void) {
	const struct Machine* const m = hw.machine;
	enum { TURNS = 8 };  // (as often as MAME has them take turns)
	uint64_t const length = hw.frame;
	clockSet();
	if (board.dog != 0xFF && ++board.dog > DOG_FRAMES) {  // the program is lost: it all starts again, with its RAM as it is
		board.dog = 0xFF, board.asks = board.secondAsks = 0;
		memset(&board.adc, 0, sizeof(board.adc));
		interrupts();
		arc68020Reset(&board.cpu, &bus);
		if (m->secondHertz) {
			arc68kReset(&board.second, &secondBus);
			board.second.held = hw.hold = false;
		}
		soundPower();
	}
	if (!board.late) {
		board.asks = 1, board.secondAsks = m->secondHertz != 0;
		board.odd ^= 1;
	}
	board.late = 0;
	interrupts();
	for (uint64_t now = 0; now < length;) {
		uint64_t next = m->secondHertz ? (now * TURNS / length + 1) * length / TURNS : length;
		next = next <= now ? now + 1 : next > length ? length : next;
		if (board.adc.busy && board.adc.done < (int64_t) next) {
			next = board.adc.done > (int64_t) now ? (uint64_t) board.adc.done : now;
		}
		now = turn(next);
		if (board.adc.busy && (int64_t) now >= board.adc.done) {
			adc0808Done(&board.adc, (uint8_t) *hw.level[board.adc.input]);
			interrupts();
		}
	}
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, enFrame(length, sums));
	eepromFrame(&eeprom, microseconds(length));
	board.adc.done -= board.adc.busy ? (int64_t) length : board.adc.done;
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, length));
	arc68kFrame(&board.second, arcClockFrame(&board.secondClock, length));
}

static void mode(void) {
}

const struct ArcBoard szBoard = { "Taito SZ", load, unload, power, frame, mode };
