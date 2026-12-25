/* Copyright (c) David Graves, Jarek Burczynski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/ninjaw.cpp and taito/warriorb.cpp (BSD-3-Clause) and taito/darius.cpp (GPL-2.0-or-later). */

// Taito's boards for cabinets with two or three screens side by side: a TC0100SCN and a TC0110PCR for each screen, and one list of
// sprites that goes over all of them. Those with three screens have two 68000s. The oldest of them has one PC080SN for all three, whose
// backgrounds are wide enough, and a layer of text of its own.

#include "wide.h"
#include "taitosound.h"
#include "pc080sn.h"
#include "tc0100scn.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 48000000, FRAMES_SECOND = 60, TICKS_FRAME = BASE_HERTZ / FRAMES_SECOND,
	RAM = 0x14000, SHARED_RAM = 0x10000, SPRITE_RAM = 0x4000, COLORS = 0x1000, LINES = 256, WIDTH = 864, SCREENS = 3, TEXT_RAM = 0x8000, OLD_COLORS = 0x800, SIDES = 2, AREAS = 20,
	BLACK = 0xFFFF,
};
enum Kind {
	END, ROM, WORK, SHARED, SPRITES,
	TILES, TILES_ALL, REGS,      // a screen's tiles; the first's, where a write goes to all of them; a screen's registers
	PALETTE, SOUND,
	IO, IO_PAIR,                 // the TC0220IOC or the TC0510NIO; the TC0040IOC
	CONTROL,                     // holds the second 68000
	// The oldest's:
	MORE,                        // more work RAM
	PLAIN, COINS,                // the switches; the coin slots
	BACKS, DOWN, ACROSS, TURN,   // the PC080SN's
	TEXT, COLORS_ALL,
};
struct Place {
	uint8_t kind, screen;
	uint32_t first, last;
};
enum Port { DSWA, DSWB, IN0, IN1, IN2, PORTS };  // (the oldest's: both sets of switches, nothing, players 1 and 2, the rest)
struct Machine {
	const char* name;
	uint32_t hertz;
	uint8_t screens;
	uint16_t width;
	uint8_t top, height;
	uint8_t x, wideX;            // where the tiles' picture starts, and how much further left each next screen's does when it is wide
	uint16_t turns;              // how often in a frame the two processors take turns
	bool pair;                   // two 68000s, and their board's sprites
	bool six;                    // a YM2610B
	bool old;                    // the oldest
	float fmGain;
	struct Place places[SIDES][AREAS];
};

#define PLACES_THREE { WORK, 0, 0x0C0000, 0x0CFFFF }, { IO_PAIR, 0, 0x200000, 0x200003 }, { CONTROL, 0, 0x210000, 0x210001 }, { SOUND, 0, 0x220000, 0x220003 }, \
	{ SHARED, 0, 0x240000, 0x24FFFF }, { SPRITES, 0, 0x260000, 0x263FFF }, { TILES_ALL, 0, 0x280000, 0x293FFF }, { REGS, 0, 0x2A0000, 0x2A000F }, \
	{ TILES, 1, 0x2C0000, 0x2D3FFF }, { REGS, 1, 0x2E0000, 0x2E000F }, { TILES, 2, 0x300000, 0x313FFF }, { REGS, 2, 0x320000, 0x32000F }, \
	{ PALETTE, 0, 0x340000, 0x340007 }, { PALETTE, 1, 0x350000, 0x350007 }, { PALETTE, 2, 0x360000, 0x360007 }
#define PLACES_THREE_SUB { ROM, 0, 0x000000, 0x05FFFF }, { WORK, 0, 0x080000, 0x08FFFF }, { IO_PAIR, 0, 0x200000, 0x200003 }, { SHARED, 0, 0x240000, 0x24FFFF }, \
	{ SPRITES, 0, 0x260000, 0x263FFF }, { TILES_ALL, 0, 0x280000, 0x293FFF }

static const struct Machine machines[] = {
	{ "darius", 8000000, 3, 288, 8, 224, 0, 0, 260, true, false, true, 0.6f, {
		{ { ROM, 0, 0x000000, 0x05FFFF }, { WORK, 0, 0x080000, 0x08FFFF }, { CONTROL, 0, 0x0A0000, 0x0A0001 }, { SOUND, 0, 0xC00000, 0xC00003 }, { PLAIN, 0, 0xC00008, 0xC00011 },
		{ COINS, 0, 0xC00060, 0xC00061 }, { BACKS, 0, 0xD00000, 0xD0FFFF }, { DOWN, 0, 0xD20000, 0xD20003 }, { ACROSS, 0, 0xD40000, 0xD40003 }, { TURN, 0, 0xD50000, 0xD50003 },
		{ COLORS_ALL, 0, 0xD80000, 0xD80FFF }, { SPRITES, 0, 0xE00100, 0xE00FFF }, { SHARED, 0, 0xE01000, 0xE02FFF }, { TEXT, 0, 0xE08000, 0xE0FFFF }, { MORE, 0, 0xE10000, 0xE10FFF } },
		{ { ROM, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0x040000, 0x04FFFF }, { COLORS_ALL, 0, 0xD80000, 0xD80FFF }, { SPRITES, 0, 0xE00100, 0xE00FFF }, { SHARED, 0, 0xE01000, 0xE02FFF },
		{ TEXT, 0, 0xE08000, 0xE0FFFF } } } },
	{ "ninjaw", 8000000, 3, 288, 24, 224, 22, 2, 260, true, false, false, 1.0f, {
		{ { ROM, 0, 0x000000, 0x0BFFFF }, PLACES_THREE },
		{ PLACES_THREE_SUB, { PALETTE, 0, 0x340000, 0x340007 }, { PALETTE, 1, 0x350000, 0x350007 }, { PALETTE, 2, 0x360000, 0x360007 } } } },
	{ "darius2", 8000000, 3, 288, 24, 224, 22, 2, 260, true, false, false, 1.0f, {
		{ { ROM, 0, 0x000000, 0x0BFFFF }, PLACES_THREE },
		{ PLACES_THREE_SUB } } },
	{ "darius2d", 16000000, 2, 320, 24, 232, 4, 0, 1, false, false, false, 7.65f, {
		{ { ROM, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0x100000, 0x10FFFF }, { TILES_ALL, 0, 0x200000, 0x213FFF }, { REGS, 0, 0x220000, 0x22000F }, { TILES, 1, 0x240000, 0x253FFF },
		{ REGS, 1, 0x260000, 0x26000F }, { PALETTE, 0, 0x400000, 0x400007 }, { PALETTE, 1, 0x420000, 0x420007 }, { SPRITES, 0, 0x600000, 0x6013FF }, { IO, 0, 0x800000, 0x80000F },
		{ SOUND, 0, 0x830000, 0x830003 } } } },
	{ "warriorb", 16000000, 2, 320, 16, 240, 4, 1, 1, false, true, false, 7.65f, {
		{ { ROM, 0, 0x000000, 0x1FFFFF }, { WORK, 0, 0x200000, 0x213FFF }, { TILES_ALL, 0, 0x300000, 0x313FFF }, { REGS, 0, 0x320000, 0x32000F }, { TILES, 1, 0x340000, 0x353FFF },
		{ REGS, 1, 0x360000, 0x36000F }, { PALETTE, 0, 0x400000, 0x400007 }, { PALETTE, 1, 0x420000, 0x420007 }, { SPRITES, 0, 0x600000, 0x6013FF }, { IO, 0, 0x800000, 0x80000F },
		{ SOUND, 0, 0x830000, 0x830003 } } } },
};

static struct {
	struct Arc68k cpu[SIDES];
	struct ArcClock clock;
	uint16_t ram[RAM / 2], ram2[SHARED_RAM / 2], shared[SHARED_RAM / 2], sprites[SPRITE_RAM / 2];
	uint16_t color[SCREENS][COLORS];
	uint16_t colorAt[SCREENS];   // each TC0110PCR's next one
	uint8_t asks[SIDES];         // for the blank's interrupt
	uint8_t late;                // no blank has been told of yet, as MAME has it
	uint8_t coins;               // what the I/O chip was last told of the coin slots
	uint8_t ioPort;              // the TC0040IOC's next register
	uint8_t spare[5];
} board;
static struct Tc0100 tiles[SCREENS];
static struct {
	struct Pc080 backs;
	uint16_t text[TEXT_RAM / 2];
	uint16_t coins;
	uint16_t spare[3];
} old;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct Tc0100Rom tiles[SCREENS];
	struct Pc080Rom backs;
	const uint8_t* text;         // eight lines of two bytes, each with a bit of all the dots
	uint32_t textCount;
	const uint8_t* sprites;      // sixteen dots in eight bytes, the left one in the lowest half byte
	uint32_t spriteCount, spriteWords;
	bool cut, hold, holdChanged; // the main 68000 has changed the second's reset
} hw;
static struct Arc68kBus bus[SIDES];
static unsigned running;         // which 68000 is

// --- The 68000s' buses ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void interrupts(void) {
	for (unsigned s = 0; s < SIDES; s++) {
		arc68kIrq(&board.cpu[s], board.asks[s] ? 4 : 0);
	}
}

static void acknowledge(int level) {
	(void) level;
	board.asks[running] = 0;
	interrupts();
}

static uint8_t ioRead(unsigned n) {
	return n < 4 ? (uint8_t) *hw.port[DSWA + n] : n == 4 ? board.coins : n == 7 ? (uint8_t) *hw.port[IN2] : 0xFF;
}

static void ioWrite(unsigned n, uint8_t data) {
	if (n == 4) {
		board.coins = data;
		arcCoinLocks(3, ~data);  // (and two coin counters)
	}
}

static uint16_t merged(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static const struct Place* placeAt(uint32_t address) {
	for (const struct Place* p = hw.machine->places[running]; p->kind != END; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

static uint16_t* memoryOf(const struct Place* p) {
	switch (p->kind) {
	case WORK:
		return p >= hw.machine->places[1] ? board.ram2 : board.ram;
	case SHARED:
		return board.shared;
	case SPRITES:
		return board.sprites;
	case TILES: case TILES_ALL:
		return tiles[p->screen].ram;
	case MORE:
		return board.ram + SHARED_RAM / 2;
	case BACKS:
		return old.backs.ram;
	case TEXT:
		return old.text;
	case COLORS_ALL:
		return board.color[0];
	default:
		return NULL;
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return 0;
	}
	unsigned const n = (address - p->first) >> 1;
	switch (p->kind) {
	case SPRITES:
		return board.sprites[n];
	case REGS:
		return tiles[p->screen].control[n];
	case PALETTE:
		return n == 1 ? board.color[p->screen][board.colorAt[p->screen]] : 0xFF;
	case SOUND:
		if (n == 1 && (mask & 0xFF)) {
			taitoSoundTo(nowTicks());
			return taitoSoundRead();
		}
		return 0;
	case PLAIN: {
		static const uint8_t ports[5] = { IN0, IN1, IN2, 0, DSWA };
		return n == 3 ? old.coins : (uint16_t) *hw.port[ports[n]];
	}
	case IO:
		return mask & 0xFF ? ioRead(n) : 0;
	case IO_PAIR:
		return n == 0 && (mask & 0xFF) ? ioRead(board.ioPort) : 0;
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeAt(address);
	if (!p) {
		return;
	}
	unsigned const n = (address - p->first) >> 1;
	switch (p->kind) {
	case SPRITES:
		board.sprites[n] = merged(board.sprites[n], data, mask);
		break;
	case TILES_ALL:
		for (unsigned i = 0; i < hw.machine->screens; i++) {
			tiles[i].ram[n] = merged(tiles[i].ram[n], data, mask);
		}
		break;
	case REGS:
		tc0100Write(&tiles[p->screen], n, data, mask);
		break;
	case PALETTE:
		if (n == 0) {
			board.colorAt[p->screen] = data & (COLORS - 1);
		} else if (n == 1) {
			board.color[p->screen][board.colorAt[p->screen]] = data;
		}
		break;
	case SOUND:
		if (mask & 0xFF) {
			taitoSoundTo(nowTicks());
			if (n == 0) {
				taitoSoundPort((uint8_t) data);
			} else {
				taitoSoundWrite((uint8_t) data);
			}
		}
		break;
	case IO:
		if (mask & 0xFF) {
			ioWrite(n, (uint8_t) data);
		}
		break;
	case IO_PAIR:
		if ((mask & 0xFF) && n) {
			board.ioPort = (uint8_t) data;
		} else if (mask & 0xFF) {
			ioWrite(board.ioPort, (uint8_t) data);
		}
		break;
	case COINS:
		old.coins = merged(old.coins, data, mask);
		arcCoinLocks(3, ~(unsigned) old.coins >> 1);
		break;
	case DOWN: case ACROSS: case TURN:
		pc080Write(&old.backs, n + (p->kind == ACROSS ? 0 : p->kind == DOWN ? 2 : 4), data, mask);
		break;
	case CONTROL: {
		uint16_t const all = data & mask;
		bool const hold = !((all & 0xFF ? all : all >> 8) & 1);
		if (hold != hw.hold) {
			hw.hold = hold;
			hw.holdChanged = hw.cut = true;
			arc68kStop();
		}
		break;
	}
	default:
		break;
	}
}

static void mapSide(unsigned side) {
	struct ArcMemory* const program = arcMemory(!side ? "maincpu" : hw.machine->old ? "cpub" : "sub");
	memset(&bus[side], 0, sizeof(bus[side]));
	bus[side].readOther = readOther, bus[side].writeOther = writeOther, bus[side].acknowledge = acknowledge;
	for (const struct Place* p = hw.machine->places[side]; p->kind != END; p++) {
		uint32_t const size = p->last - p->first + 1;
		uint16_t* const memory = memoryOf(p);
		if (p->kind == ROM) {
			arc68kMap(&bus[side], p->first, p->first + (program->size < size ? (uint32_t) program->size : size) - 1, program->data, NULL);
		} else if (memory && !(size & 0xFFF)) {
			arc68kMap(&bus[side], p->first, p->last, memory, p->kind == TILES_ALL ? NULL : memory);
		}
		if (p->kind == SPRITES) {
			hw.spriteWords = size / 2;
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu[0]);
	arc68kLoaded(&board.cpu[1]);
	board.clock.hertz = hw.machine->hertz, board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	taitoSoundLoaded();
	for (unsigned i = 0; i < SCREENS; i++) {
		board.colorAt[i] &= COLORS - 1;
	}
	board.late &= 1, board.asks[0] &= 1, board.asks[1] &= 1;
	hw.hold = board.cpu[1].held;
	interrupts();
}

static bool oldSounds(const struct ArcMemory* program, char* problem, size_t size) {
	const struct ArcMemory* const second = arcMemory("adpcm");
	if (!program || program->size < 0x10000 || !second || second->size < 0x10000) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	struct TaitoSoundRom const rom = { .kind = TAITO_2203_MIXED, .program = program->data, .programSize = (uint32_t) program->size, .talker = second->data, .banks = 4,
		.z80Hertz = 4000000, .fmHertz = 4000000, .fmGain = hw.machine->fmGain, .psgGain = 0.08, .speechGain = 1.0 };
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static bool sounds(char* problem, size_t size) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	const struct ArcMemory* const a = arcMemory("ymsnd:adpcma");
	const struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	if (hw.machine->old) {
		return oldSounds(program, problem, size);
	}
	if (!program || program->size < 0x10000 || !a) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	struct TaitoSoundRom rom = { .kind = TAITO_2610, .program = program->data, .programSize = (uint32_t) program->size, .banks = 8, .z80Hertz = 4000000,
		.fmHertz = 8000000, .six = hw.machine->six, .levels = TAITO_LEVELS_FM, .fmGain = hw.machine->fmGain, .psgGain = 0.75 };
	rom.samples = (struct Ym2610Rom) { .a = a->data, .b = b ? b->data : a->data, .aSize = (uint32_t) a->size, .bSize = (uint32_t) (b ? b->size : a->size) };
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

// The boards with three screens: four blocks of 8 x 8 dots, four bytes to a line, each four dots with a bit of each to a half byte; or on
// the oldest, a bit of all eight dots
static void straighten(struct ArcMemory* m) {
	for (size_t at = 0; at + 128 <= m->size; at += 128) {
		uint8_t from[128];
		memcpy(from, m->data + at, sizeof(from));
		for (unsigned y = 0; y < 16; y++) {
			uint64_t dots = 0;
			for (unsigned x = 0; x < 16; x++) {
				const uint8_t* const all = from + (y >> 3) * 64 + (x >> 3) * 32 + (y & 7) * 4;
				const uint8_t* const p = all + (x >> 2 & 1) * 2;
				unsigned const bit = x & 3, down = 7 - (x & 7);
				uint64_t const dot = hw.machine->old ? (all[0] >> down & 1u) << 3 | (all[1] >> down & 1u) << 2 | (all[2] >> down & 1u) << 1 | (all[3] >> down & 1u)
					: (p[0] >> (4 + bit) & 1u) << 3 | (p[0] >> bit & 1u) << 2 | (p[1] >> (4 + bit) & 1u) << 1 | (p[1] >> bit & 1u);
				dots |= dot << (4 * x);
			}
			memcpy(m->data + at + 8 * y, &dots, 8);
		}
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const sprites = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	struct ArcMemory* const second = arcMemory(hw.machine && hw.machine->old ? "cpub" : "sub");
	if (!hw.machine || !program || !sprites || (hw.machine->pair && !second)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	static const char* const tags[2][PORTS] = { { "DSWA", "DSWB", "IN0", "IN1", "IN2" }, { "DSW", "", "P1", "P2", "SYSTEM" } };
	static const char* const roms[SCREENS] = { "tc0100scn_1", "tc0100scn_2", "tc0100scn_3" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[m->old][i]);
	}
	if (m->old) {
		const struct ArcMemory* const backs = arcMemory("pc080sn");
		const struct ArcMemory* const text = arcMemory("text");
		if (!backs || backs->size < 32 || !text || text->size < 16) {
			snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
			return false;
		}
		hw.backs = (struct Pc080Rom) { .tiles = backs->data, .count = (uint32_t) (backs->size / 32), .colors = OLD_COLORS / 16 - 1, .wide = true };
		hw.text = text->data, hw.textCount = (uint32_t) (text->size / 16);
	}
	for (unsigned i = 0; !m->old && i < m->screens; i++) {
		const struct ArcMemory* const r = arcMemory(roms[i]);
		if (!r || !tc0100RomSet(&hw.tiles[i], r->data, (uint32_t) r->size, false)) {
			snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
			return false;
		}
		hw.tiles[i].x = (int8_t) m->x, hw.tiles[i].second = i > 0, hw.tiles[i].wideX = (int8_t) (i * m->wideX);
	}
	if (!sounds(problem, size)) {
		return false;
	}
	if (m->pair) {
		straighten(sprites);
	}
	hw.sprites = sprites->data, hw.spriteCount = (uint32_t) (sprites->size / 128);
	arcWordsToHost(program->data, program->size);
	mapSide(0);
	if (m->pair) {
		arcWordsToHost(second->data, second->size);
		mapSide(1);
	}

	arcOutput.width = m->screens * m->width, arcOutput.height = m->height;
	arcOutput.frameRate = FRAMES_SECOND;
	arcOutput.aspect = m->screens * 4.0 / 3.0;
	for (const struct Place* p = m->places[0]; p->kind != END; p++) {
		if (p->kind == WORK) {
			arcWork = (struct ArcWork) { ARC_BIG(board.ram), p->last - p->first + 1, p->first };
			arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x4000, p->first };
		} else if (p->kind == BACKS) {
			arcWatched[1] = (struct ArcWork) { (uint8_t*) old.backs.ram, 0x10000, p->first };
		} else if (p->kind == TILES_ALL) {
			arcWatched[1] = (struct ArcWork) { (uint8_t*) tiles[0].ram, 0x10000, p->first };
		} else if (p->kind == SPRITES) {
			arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, m->old ? p->last - p->first + 1 : 0x1000, p->first };
		}
	}
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color[0], m->old ? 2 * OLD_COLORS : sizeof(board.color[0]), 0 };
	arcStatePart(&board, sizeof(board), NULL);
	if (m->old) {
		arcStatePart(&old, sizeof(old), NULL);
	} else {
		arcStatePart(tiles, m->screens * sizeof(tiles[0]), NULL);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(tiles, 0, sizeof(tiles));
	memset(&old, 0, sizeof(old));
	clockSet();
	taitoSoundPower();
	hw.holdChanged = hw.cut = false;
	for (unsigned s = 0; s < (hw.machine->pair ? SIDES : 1u); s++) {
		running = s;
		arc68kPower(&board.cpu[s], &bus[s]);
	}
	board.cpu[1].held = hw.hold = !hw.machine->pair;
	board.late = arcMameLike;
}

// --- The picture ---

static uint16_t picture[LINES][WIDTH];
static uint8_t over[LINES][WIDTH];
enum { TAKEN = 0x80 };

static void spriteDraw(uint32_t code, uint16_t color, bool flipX, bool flipY, int x, int y, uint8_t under) {
	int const top = hw.machine->top, bottom = top + hw.machine->height, width = hw.machine->old ? arcOutput.width : hw.machine->width;
	if (x <= -16 || x >= width || y <= top - 16 || y >= bottom) {
		return;
	}
	const uint8_t* const from = hw.sprites + (size_t) (code % hw.spriteCount) * 128;
	for (int j = 0; j < 16; j++) {
		if (y + j < top || y + j >= bottom) {
			continue;
		}
		uint64_t dots;
		memcpy(&dots, from + (flipY ? 15 - j : j) * 8, 8);
		for (int i = 0; dots && i < 16; i++) {
			unsigned const dot = dots >> ((flipX ? 15 - i : i) * 4) & 15;
			if (dot && x + i >= 0 && x + i < width && !(over[y + j][x + i] & TAKEN)) {
				if (!(over[y + j][x + i] & under)) {
					picture[y + j][x + i] = color | (uint16_t) dot;
				}
				over[y + j][x + i] |= TAKEN;
			}
		}
	}
}

static void sprites(unsigned screen) {
	bool const pair = hw.machine->pair;
	int const left = (int) (screen * hw.machine->width);
	for (const uint16_t* w = board.sprites; w < board.sprites + hw.spriteWords; w += 4) {
		uint32_t const code = w[pair ? 2 : 1] & 0x7FFF;
		int x, y;
		uint16_t color;
		bool flipX, flipY;
		uint8_t under;
		if (pair) {
			if (!code) {
				continue;
			}
			x = (w[0] - 32) & 0x3FF, y = w[1] & 0x1FF;
			flipX = w[3] & 1, flipY = w[3] & 2, under = w[3] & 4 ? 6 : 4, color = w[3] >> 4 & 0x7F0;
		} else {
			y = (-(w[0] & 0x1FF) - 24) & 0x1FF, x = w[3] & 0x3FF;
			flipX = w[3] & 0x400, flipY = w[0] & 0x200, under = w[2] & 0x100 ? 2 : 0, color = (uint16_t) ((w[2] & 0x7F) << 4);
		}
		x -= left, y += 8;
		x -= x > 0x3C0 ? 0x400 : 0, y -= y > 0x180 ? 0x200 : 0;
		spriteDraw(code, color, flipX, flipY, x, y, under);
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void colors(uint32_t* to, unsigned screen) {
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.color[screen][i];
		to[i] = five(c) << 16 | five(c >> 5) << 8 | five(c >> 10);
	}
}

// The oldest, whose screens are one wide picture
static void oldSprites(void) {
	for (const uint16_t* w = board.sprites; w < board.sprites + hw.spriteWords; w += 4) {
		uint32_t const code = w[2] & 0x1FFF;
		if (!code) {
			continue;
		}
		int x = w[1] & 0x3FF, y = (int) ((256u - w[0]) & 0x1FF) - 8;
		x -= x > 900 ? 1024 : 0, y -= y > 400 ? 512 : 0;
		spriteDraw(code, (uint16_t) ((w[3] & 0x7F) << 4), w[2] & 0x4000, w[2] & 0x8000, x, y, w[3] & 0x80 ? 0 : 2);
	}
}

static void oldText(int y, uint16_t* line) {
	unsigned const row = (unsigned) (y - 8) & 511;
	for (int column = 0; column < arcOutput.width / 8; column++) {
		const uint16_t* const tile = old.text + (row >> 3) * 128 + column;
		const uint8_t* const from = hw.text + (tile[0x2000] & 0x7FFu) % hw.textCount * 16 + (tile[0] & 0x8000 ? ~row & 7 : row & 7) * 2;
		for (unsigned x = 0; (from[0] | from[1]) && x < 8; x++) {
			unsigned const bit = tile[0] & 0x4000 ? x : 7 - x;
			unsigned const dot = (from[0] >> bit & 1u) << 1 | (from[1] >> bit & 1u);
			if (dot) {
				line[8 * column + (int) x] = (uint16_t) ((tile[0] & 0x7F) << 4 | dot);
			}
		}
	}
}

static void oldShow(void) {
	if (arcPictureSkipped) {
		return;
	}
	int const top = hw.machine->top, bottom = top + hw.machine->height;
	static uint32_t shown[COLORS];
	memset(over, 0, sizeof(over));
	colors(shown, 0);
	for (int y = top; y < bottom; y++) {
		pc080Line(&old.backs, &hw.backs, 0, y - 8, arcOutput.width, true, picture[y], over[y], 1);
		pc080Line(&old.backs, &hw.backs, 1, y - 8, arcOutput.width, false, picture[y], over[y], 2);
	}
	oldSprites();
	for (int y = top; y < bottom; y++) {
		oldText(y, picture[y]);
		uint32_t* const to = arcPicture + (y - top) * arcOutput.width;
		for (int x = 0; x < arcOutput.width; x++) {
			to[x] = shown[picture[y][x] & (OLD_COLORS - 1)];
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	int const top = m->top, bottom = top + m->height, width = m->width;
	for (unsigned s = 0; s < m->screens; s++) {
		unsigned const back = tc0100Bottom(&tiles[m->pair ? 0 : s]);
		memset(over, 0, sizeof(over));
		for (int y = top; y < bottom; y++) {
			memset(picture[y], 0xFF, sizeof(picture[y]));
			tc0100Line(&tiles[s], &hw.tiles[s], back, y, width, true, picture[y], over[y], 1);
			tc0100Line(&tiles[s], &hw.tiles[s], back ^ 1, y, width, false, picture[y], over[y], 2);
			if (m->pair) {
				tc0100Line(&tiles[s], &hw.tiles[s], TC0100_TEXT, y, width, false, picture[y], over[y], 4);
			}
		}
		sprites(s);
		static uint32_t shown[COLORS];
		colors(shown, s);
		for (int y = top; y < bottom; y++) {
			if (!m->pair) {  // (the text is over the sprites)
				tc0100Line(&tiles[s], &hw.tiles[s], TC0100_TEXT, y, width, false, picture[y], over[y], 4);
			}
			uint32_t* const to = arcPicture + (y - top) * arcOutput.width + (int) s * width;
			for (int x = 0; x < width; x++) {
				to[x] = picture[y][x] == BLACK ? 0 : shown[picture[y][x] & (COLORS - 1)];
			}
		}
	}
}

// --- A frame, from one blank to the next ---

static uint64_t turn(uint64_t ticks) {
	int64_t until = arcCycles(&board.clock, ticks);
	hw.cut = false;
	running = 0;
	arc68kRun(&board.cpu[0], &bus[0], until);
	if (!hw.machine->pair) {
		return ticks;
	}
	if (hw.cut) {
		until = board.cpu[0].clock, ticks = arcTicks(&board.clock, until);
	}
	running = 1;
	arc68kRun(&board.cpu[1], &bus[1], until);
	if (hw.holdChanged) {
		hw.holdChanged = false;
		if (!hw.hold) {
			arc68kReset(&board.cpu[1], &bus[1]);
		}
		board.cpu[1].held = hw.hold;
	}
	return ticks;
}

static void frame(void) {
	unsigned const turns = hw.machine->turns;
	clockSet();
	if (!board.late) {
		board.asks[0] = 1, board.asks[1] = hw.machine->pair;
		interrupts();
	}
	board.late = 0;
	for (uint64_t now = 0; now < TICKS_FRAME;) {
		uint64_t const next = (now * turns / TICKS_FRAME + 1) * TICKS_FRAME / turns;
		now = turn(next <= now ? now + 1 : next > TICKS_FRAME ? TICKS_FRAME : next);
		taitoSoundTo(now);
	}
	if (hw.machine->old) {
		oldShow();
	} else {
		show();
	}

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME);
	arc68kFrame(&board.cpu[0], cycles);
	if (hw.machine->pair) {
		arc68kFrame(&board.cpu[1], cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard wideBoard = { "Taito multi-screen", load, unload, power, frame, mode };
