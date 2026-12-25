/* Copyright (c) Jarek Burczynski, David Graves, Stephane Humbert, Mike Coates, Brian Troha, Bryan McPhail, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/rastan.cpp and taito/opwolf.cpp (GPL-2.0-or-later), and taito/rbisland.cpp, taito/asuka.cpp and
 * taito/volfied.cpp (BSD-3-Clause). */

// Taito's boards of 1987 to 1994 with one 68000 and the PC090OJ's sprites, before and beside the F2: the backgrounds are the
// PC080SN's, later the TC0100SCN's, and on one board a picture that the 68000 draws itself. Several have a C-Chip.

#include "rastan.h"
#include "cchip.h"
#include "pc080sn.h"
#include "pc090oj.h"
#include "taitosound.h"
#include "tc0100scn.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, FRAMES_SECOND = 60, TICKS_FRAME = BASE_HERTZ / FRAMES_SECOND,
	SECOND_ASK = 500,           // the 68000's clocks between the two interrupts of the board that has two
	RAM = 0x10000, COLORS_ALL = 0x2000, AREAS = 20, WIDTH = PC090_WIDTH, LINES = PC090_LINES, SUB_HERTZ = 4000000,
};
enum Kind {
	END, ROM, WORK, COLORS,
	PALETTE,                    // the TC0110PCR
	TILES, TILES_REGS, TILES_WRITTEN,  // the TC0100SCN (WRITTEN: where the rest of its RAM can be written to, too)
	SCREENS, ACROSS, DOWN, TURN,  // the PC080SN, and its registers
	SPRITES, SPRITES_LOW, SPRITES_MORE, SPRITES_LOOK,  // (LOW: the first of its RAM, less than 4 KiB; MORE: its second half; LOOK: its colors and what is over it)
	SOUND, LATCH, IO, PORT, CHIP, SHARED,
	DOTS, DOTS_MASK, DOTS_LOOK, // the picture that the 68000 draws
};
enum Lane { BOTH, HIGH, LOW };  // the half of the bus a chip is on
enum Port { DSWA, DSWB, IN0, IN1, IN2, IN3, CHIP_A, CHIP_B, CHIP_C, CHIP_ANALOG, GUN_X, GUN_Y, PORTS };
enum Under { UNDER_NONE, UNDER_TEXT, UNDER_FRONT, UNDER_EITHER };  // what is over the sprites; EITHER: their register says which
enum Bank { BANK_E0, BANK_3C, BANK_PICTURE };  // which bits of the register choose their colors
enum Sounds { FM_2610, FM_2151, FM_2151_SPEECH, FM_2151_LOUD, FM_2151_LOUD_SPEECH, FM_2151_TWO, FM_2203, FM_PAIR };
struct Place {
	uint8_t kind, lane, port;
	uint32_t first, last;
};
struct Machine {
	const char* name;
	uint32_t hertz;
	uint8_t top, height;
	uint8_t first, second;      // the levels of its interrupts, 0 for no second
	uint8_t under, bank;
	int8_t x, spritesY;         // where the TC0100SCN's picture and the sprites start
	bool delayed;               // the sprites are the last frame's
	uint8_t colors;             // enum Colors
	uint8_t sounds;
	uint32_t chipHertz;         // 0 for no C-Chip
	int8_t gunX, gunY;          // where the gun's zero is, where the program doesn't say
	struct Place places[AREAS];
};
enum Colors { BGR_555, BGR_444, RGB_555_LOW };

#define PLACES_SCREENS { SCREENS, 0, 0, 0xC00000, 0xC0FFFF }, { DOWN, 0, 0, 0xC20000, 0xC20003 }, { ACROSS, 0, 0, 0xC40000, 0xC40003 }, \
	{ TURN, 0, 0, 0xC50000, 0xC50001 }, { SPRITES, 0, 0, 0xD00000, 0xD03FFF }
#define PLACES_ASUKA { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x100000, 0x103FFF }, { PALETTE, 0, 0, 0x200000, 0x20000F }, \
	{ SPRITES_LOOK, 0, 0, 0x3A0000, 0x3A0003 }, { SOUND, LOW, 0, 0x3E0000, 0x3E0003 }, { IO, LOW, 0, 0x400000, 0x40000F }, \
	{ TILES, 0, 0, 0xC00000, 0xC0FFFF }, { TILES_REGS, 0, 0, 0xC20000, 0xC2000F }, { SPRITES, 0, 0, 0xD00000, 0xD03FFF }
#define PLACES_OPWOLF { ROM, 0, 0, 0x000000, 0x03FFFF }, { WORK, 0, 0, 0x100000, 0x107FFF }, { COLORS, 0, 0, 0x200000, 0x200FFF }, \
	{ SPRITES_LOOK, 0, 0, 0x380000, 0x380001 }, { PORT, 0, DSWA, 0x380000, 0x380001 }, { PORT, 0, DSWB, 0x380002, 0x380003 }, \
	{ PORT, 0, IN2, 0x3A0000, 0x3A0001 }, { PORT, 0, IN3, 0x3A0002, 0x3A0003 }, { SOUND, HIGH, 0, 0x3E0000, 0x3E0003 }, PLACES_SCREENS
#define PLACES_JUMPING { ROM, 0, 0, 0x000000, 0x09FFFF }, { WORK, 0, 0, 0x10C000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x203FFF }, \
	{ PORT, 0, DSWA, 0x400000, 0x400001 }, { PORT, 0, DSWB, 0x400002, 0x400003 }, { PORT, 0, IN0, 0x401000, 0x401001 }, { PORT, 0, IN1, 0x401002, 0x401003 }, \
	{ SPRITES_LOOK, LOW, 0, 0x3A0000, 0x3A0001 }, { LATCH, LOW, 0, 0x400006, 0x400007 }, { DOWN, 0, 0, 0x430000, 0x430003 }, \
	{ SPRITES_LOW, 0, 0, 0x440000, 0x4407FF }, { SCREENS, 0, 0, 0xC00000, 0xC0FFFF }, { ACROSS, 0, 0, 0xC40000, 0xC40003 }, { SPRITES_MORE, 0, 0, 0xD00000, 0xD01FFF }

static const struct Machine machines[] = {
	{ "rastan", 8000000, 8, 240, 5, 0, UNDER_NONE, BANK_E0, 0, 0, false, BGR_555, FM_2151_LOUD_SPEECH, 0, 0, 0,
		{ { ROM, 0, 0, 0x000000, 0x05FFFF }, { WORK, 0, 0, 0x10C000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x200FFF }, { SPRITES_LOOK, 0, 0, 0x380000, 0x380001 },
		{ PORT, 0, IN0, 0x390000, 0x390001 }, { PORT, 0, IN1, 0x390002, 0x390003 }, { PORT, 0, IN2, 0x390004, 0x390005 }, { PORT, 0, IN3, 0x390006, 0x390007 },
		{ PORT, 0, DSWA, 0x390008, 0x390009 }, { PORT, 0, DSWB, 0x39000A, 0x39000B }, { SOUND, LOW, 0, 0x3E0000, 0x3E0003 }, PLACES_SCREENS } },
	{ "rbisland", 8000000, 16, 224, 4, 0, UNDER_FRONT, BANK_E0, 0, 0, false, BGR_555, FM_2151_LOUD, 12000000, 0, 0,
		{ { ROM, 0, 0, 0x000000, 0x07FFFF }, { WORK, 0, 0, 0x10C000, 0x10FFFF }, { COLORS, 0, 0, 0x200000, 0x203FFF }, { PORT, 0, DSWA, 0x390000, 0x390003 },
		{ SPRITES_LOOK, 0, 0, 0x3A0000, 0x3A0001 }, { PORT, 0, DSWB, 0x3B0000, 0x3B0003 }, { SOUND, LOW, 0, 0x3E0000, 0x3E0003 }, { CHIP, LOW, 0, 0x800000, 0x800FFF },
		PLACES_SCREENS } },
	{ "jumping", 9216000, 16, 224, 4, 0, UNDER_FRONT, BANK_E0, 0, 0, false, BGR_444, FM_PAIR, 0, 0, 0, { PLACES_JUMPING } },
	{ "jumpingi", 8000000, 16, 224, 4, 0, UNDER_FRONT, BANK_E0, 0, 0, false, BGR_444, FM_PAIR, 0, 0, 0, { PLACES_JUMPING } },
	{ "opwolf", 8000000, 8, 240, 5, 0, UNDER_FRONT, BANK_E0, 0, 0, false, RGB_555_LOW, FM_2151_TWO, 12000000, 0, 0,
		{ PLACES_OPWOLF, { CHIP, LOW, 0, 0x0F0000, 0x0FFFFF } } },
	{ "opwolfp", 8000000, 8, 240, 5, 0, UNDER_FRONT, BANK_E0, 0, 0, false, RGB_555_LOW, FM_2151_TWO, 0, 5, 30, { PLACES_OPWOLF } },
	{ "opwolfb", 8000000, 8, 240, 5, 0, UNDER_FRONT, BANK_E0, 0, 0, false, RGB_555_LOW, FM_2151_TWO, 0, -2, 17,
		{ PLACES_OPWOLF, { SHARED, LOW, 0, 0x0F0000, 0x0FFFFF } } },
	{ "bonzeadv", 8000000, 24, 224, 4, 0, UNDER_TEXT, BANK_3C, 0, 8, false, BGR_555, FM_2610, 12000000, 0, 0,
		{ { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x10C000, 0x10FFFF }, { PALETTE, 0, 0, 0x200000, 0x200007 }, { PORT, 0, DSWA, 0x390000, 0x390001 },
		{ SPRITES_LOOK, 0, 0, 0x3A0000, 0x3A0001 }, { PORT, 0, DSWB, 0x3B0000, 0x3B0001 }, { SOUND, LOW, 0, 0x3E0000, 0x3E0003 }, { CHIP, LOW, 0, 0x800000, 0x800FFF },
		{ TILES, 0, 0, 0xC00000, 0xC0FFFF }, { TILES_REGS, 0, 0, 0xC20000, 0xC2000F }, { SPRITES, 0, 0, 0xD00000, 0xD03FFF } } },
	{ "asuka", 8000000, 16, 240, 5, 0, UNDER_EITHER, BANK_3C, 0, 8, true, BGR_555, FM_2151_SPEECH, 0, 0, 0, { PLACES_ASUKA } },
	{ "mofflott", 8000000, 16, 240, 5, 0, UNDER_EITHER, BANK_3C, 1, 8, false, BGR_555, FM_2151_SPEECH, 0, 0, 0, { PLACES_ASUKA } },
	{ "cadash", 16000000, 16, 240, 4, 5, UNDER_TEXT, BANK_3C, 1, 8, true, BGR_444, FM_2151_LOUD, 0, 0, 0,
		{ { ROM, 0, 0, 0x000000, 0x07FFFF }, { SPRITES_LOOK, 0, 0, 0x080000, 0x080003 }, { SOUND, LOW, 0, 0x0C0000, 0x0C0003 }, { WORK, 0, 0, 0x100000, 0x107FFF },
		{ SHARED, LOW, 0, 0x800000, 0x800FFF }, { IO, LOW, 0, 0x900000, 0x90000F }, { PALETTE, 0, 0, 0xA00000, 0xA0000F }, { SPRITES, 0, 0, 0xB00000, 0xB03FFF },
		{ TILES, 0, 0, 0xC00000, 0xC0FFFF }, { TILES_REGS, 0, 0, 0xC20000, 0xC2000F } } },
	{ "eto", 8000000, 16, 240, 5, 0, UNDER_EITHER, BANK_3C, 1, 8, false, BGR_555, FM_2151_LOUD, 0, 0, 0,
		{ { ROM, 0, 0, 0x000000, 0x0FFFFF }, { PALETTE, 0, 0, 0x100000, 0x10000F }, { WORK, 0, 0, 0x200000, 0x203FFF }, { IO, LOW, 0, 0x300000, 0x30000F },
		{ IO, LOW, 0, 0x400000, 0x40000F }, { SPRITES_LOOK, 0, 0, 0x4A0000, 0x4A0003 }, { SOUND, LOW, 0, 0x4E0000, 0x4E0003 },
		{ SPRITES, 0, 0, 0xC00000, 0xC03FFF }, { TILES_WRITTEN, 0, 0, 0xC04000, 0xC0FFFF }, { TILES, 0, 0, 0xD00000, 0xD0FFFF }, { TILES_REGS, 0, 0, 0xD20000, 0xD2000F } } },
	{ "volfied", 8000000, 8, 240, 4, 0, UNDER_NONE, BANK_PICTURE, 0, 0, false, BGR_555, FM_2203, 10000000, 0, 0,
		{ { ROM, 0, 0, 0x000000, 0x0FFFFF }, { WORK, 0, 0, 0x100000, 0x103FFF }, { SPRITES, 0, 0, 0x200000, 0x203FFF }, { DOTS, 0, 0, 0x400000, 0x47FFFF },
		{ COLORS, 0, 0, 0x500000, 0x503FFF }, { DOTS_MASK, 0, 0, 0x600000, 0x600001 }, { SPRITES_LOOK, 0, 0, 0x700000, 0x700001 }, { DOTS_LOOK, 0, 0, 0xD00000, 0xD00001 },
		{ SOUND, LOW, 0, 0xE00000, 0xE00003 }, { CHIP, LOW, 0, 0xF00000, 0xF00FFF } } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Pc090 sprites;
	uint16_t ram[RAM / 2];
	uint16_t color[COLORS_ALL];
	uint16_t colorAt;            // the TC0110PCR's next one
	uint16_t look;               // the sprites' register
	uint16_t dotsMask, dotsLook;
	uint8_t asks;                // for the first interrupt (1), and for the second (2)
	uint8_t late;                // power came on at this frame's start, and its blank goes unnoticed
	uint8_t coins;               // what the I/O chip was last told of the coin slots
	uint8_t spare[5];
} board;
static struct Tc0100 tiles;
static struct Pc080 screens;
static uint16_t dots[2][256][512];
static struct {                  // a copy's Z80 in place of the C-Chip; and what is shared with a board's second processor
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint8_t ram[0x800];
} sub;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct Tc0100Rom tiles;
	struct Pc080Rom screens;
	struct Pc090Rom sprites;
	bool hasTiles, hasScreens, hasDots, hasShared, hasSub;
	bool locksThere;             // the coin slots' locks are in the sprites' register
	int gunX, gunY;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus subBus;

// --- The 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint8_t wired(enum Port p) {  // (a port of the C-Chip's with nothing on it reads as 0)
	return hw.port[p] == arcPort("") ? 0 : (uint8_t) *hw.port[p];
}

static uint8_t chipIn(unsigned n) {
	return wired(CHIP_A + n);
}

static void chipOut(unsigned n, uint8_t data) {
	if (n == 1) {
		arcCoinLocks(3, data >> 6);  // (and two coin counters)
	}
}

static uint8_t ioRead(unsigned n) {
	switch (n) {
	case 0: case 1: case 2: case 3:
		return (uint8_t) *hw.port[DSWA + n];
	case 4:
		return board.coins;
	case 7:
		return (uint8_t) *hw.port[IN2];
	default:
		return 0xFF;
	}
}

static uint16_t portRead(enum Port p) {
	uint16_t const value = (uint16_t) *hw.port[p];
	if (hw.machine->sounds == FM_2151_TWO && p == IN2) {  // where the gun points; the picture is 320 across
		return (uint16_t) ((value & 0xFE00) | ((((*hw.port[GUN_X] & 0xFF) * 320 / 256) + 0x15 + (unsigned) hw.gunX) & 0x1FF));
	} else if (hw.machine->sounds == FM_2151_TWO && p == IN3) {
		return (uint16_t) ((value & 0xFE00) | (((*hw.port[GUN_Y] & 0xFF) - 0x24 + (unsigned) hw.gunY) & 0x1FF));
	}
	return value;
}

static bool only(uint8_t kind, bool written) {  // whether a place is there for this
	return kind != (written ? PORT : SPRITES_LOOK);
}

static const struct Place* placeAt(uint32_t address, bool written) {
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		if (address >= p->first && address <= p->last && only(p->kind, written)) {
			return p;
		}
	}
	return NULL;
}

static uint16_t onLane(const struct Place* p, uint8_t data) {
	return p->lane == HIGH ? (uint16_t) (data << 8) : data;
}

static uint16_t merged(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static void subTo(uint64_t ticks) {
	if (hw.hasSub) {
		arcZ80Run(&sub.cpu, &subBus, arcCycles(&sub.clock, ticks));
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeAt(address, false);
	if (!p) {
		return 0;
	}
	unsigned const n = (address - p->first) >> 1;
	if (p->lane != BOTH && !(mask & (p->lane == HIGH ? 0xFF00 : 0xFF))) {
		return 0;
	}
	switch (p->kind) {
	case PALETTE:
		return n == 1 ? board.color[board.colorAt] : 0xFF;
	case TILES_REGS:
		return tiles.control[n];
	case SPRITES_LOW:
		return board.sprites.ram[n];
	case SOUND:
		if (n == 1) {
			taitoSoundTo(nowTicks());
			return onLane(p, taitoSoundRead());
		}
		return 0;
	case IO:
		return onLane(p, ioRead(n));
	case PORT:
		return portRead(p->port);
	case CHIP:
		cchipTo(nowTicks());
		return onLane(p, cchipRead(n & 0x7FF));
	case SHARED:
		subTo(nowTicks());
		return sub.ram[n & 0x7FF];
	case DOTS_LOOK:
		return 0x60;  // (two bits the game looks at for what has run into what: MAME's authors' reading of it)
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeAt(address, true);
	if (!p || (p->lane != BOTH && !(mask & (p->lane == HIGH ? 0xFF00 : 0xFF)))) {
		return;
	}
	unsigned const n = (address - p->first) >> 1;
	uint8_t const byte = (uint8_t) (p->lane == HIGH ? data >> 8 : data);
	switch (p->kind) {
	case PALETTE:
		if (n == 0) {
			board.colorAt = data & 0xFFF;
		} else if (n == 1) {
			board.color[board.colorAt] = data;
		}
		break;
	case TILES_REGS:
		tc0100Write(&tiles, n, data, mask);
		break;
	case ACROSS: case DOWN: case TURN:
		pc080Write(&screens, n + (p->kind == ACROSS ? 0 : p->kind == DOWN ? 2 : 4), data, mask);
		break;
	case SPRITES_LOW:
		board.sprites.ram[n] = merged(board.sprites.ram[n], data, mask);
		break;
	case SPRITES_LOOK:
		board.look = p->lane == LOW ? byte : data;
		if (hw.locksThere) {
			arcCoinLocks(3, (~data & 1) << 1 | (~data >> 1 & 1));
		}
		break;
	case SOUND:
		taitoSoundTo(nowTicks());
		if (n == 0) {
			taitoSoundPort(byte);
		} else {
			taitoSoundWrite(byte);
		}
		break;
	case LATCH:
		taitoSoundTo(nowTicks());
		taitoSoundLatch(byte);
		break;
	case IO:
		if (n == 4) {
			board.coins = byte;
			arcCoinLocks(3, ~byte);  // (and two coin counters)
		}
		break;
	case CHIP:
		cchipTo(nowTicks());
		cchipWrite(n & 0x7FF, byte);
		break;
	case SHARED:
		subTo(nowTicks());
		sub.ram[n & 0x7FF] = byte;
		break;
	case DOTS: {
		uint16_t* const to = &dots[0][0][0] + (n & 0x3FFFF);
		*to = merged(*to, data, mask & board.dotsMask);
		break;
	}
	case DOTS_MASK:
		board.dotsMask = merged(board.dotsMask, data, mask);
		break;
	case DOTS_LOOK:
		board.dotsLook = merged(board.dotsLook, data, mask);
		break;
	default:
		break;
	}
}

static void interrupts(void) {
	int const first = board.asks & 1 ? hw.machine->first : 0, second = board.asks & 2 ? hw.machine->second : 0;
	arc68kIrq(&board.cpu, first > second ? first : second);
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(level == hw.machine->first ? 1 : level == hw.machine->second ? 2 : 0);
	interrupts();
}

static uint8_t subRead(uint16_t at) {
	return at == 0x8800 ? (uint8_t) *hw.port[CHIP_C] : at == 0x9800 ? (uint8_t) *hw.port[CHIP_B] : 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	(void) data;
	sub.cpu.irq &= at != 0xA000;
}

static void mapAll(void) {
	struct ArcMemory* const program = arcMemory("maincpu");
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		uint32_t const size = p->last - p->first + 1;
		void* memory = NULL;
		switch (p->kind) {
		case ROM:
			arc68kMap(&bus, p->first, p->first + (program->size < size ? (uint32_t) program->size : size) - 1, program->data, NULL);
			break;
		case WORK:
			memory = board.ram;
			break;
		case COLORS:
			memory = board.color;
			break;
		case TILES:
			memory = tiles.ram, hw.hasTiles = true;
			break;
		case TILES_WRITTEN:
			arc68kMap(&bus, p->first, p->last, NULL, tiles.ram + 0x4000 / 2);
			break;
		case SCREENS:
			memory = screens.ram, hw.hasScreens = true;
			break;
		case SPRITES:
			memory = board.sprites.ram;
			break;
		case SPRITES_MORE:
			memory = board.sprites.ram + PC090_RAM / 4;
			break;
		case DOTS:
			arc68kMap(&bus, p->first, p->last, dots, NULL);  // (what is written goes through a mask)
			hw.hasDots = true;
			break;
		case SHARED:
			hw.hasShared = true;
			break;
		default:
			break;
		}
		if (memory) {
			arc68kMap(&bus, p->first, p->last, memory, memory);
		}
	}
}

// --- The board ---

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	taitoSoundLoaded();
	if (hw.machine->chipHertz) {
		cchipLoaded();
	}
	if (hw.hasSub) {
		arcZ80Loaded(&sub.cpu);
		sub.clock.hertz = SUB_HERTZ, sub.clock.base = BASE_HERTZ, sub.clock.rest %= BASE_HERTZ;
	}
	board.asks &= 3, board.late &= 1, board.colorAt &= 0xFFF;
	interrupts();
}

static const struct ArcMemory* firstOf(const char* a, const char* b) {
	const struct ArcMemory* const m = arcMemory(a);
	return m ? m : arcMemory(b);
}

static bool sounds(char* problem, size_t size) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	const struct ArcMemory* const b = arcMemory("ymsnd:adpcmb");
	const struct ArcMemory* const speech = firstOf("adpcm", "msm");
	uint8_t const kind = hw.machine->sounds;
	bool const talks = kind == FM_2151_SPEECH || kind == FM_2151_LOUD_SPEECH || kind == FM_2151_TWO;
	struct TaitoSoundRom rom = { .kind = TAITO_2151, .banks = 4, .z80Hertz = 4000000, .fmHertz = 4000000 };
	if (!program || program->size < 0x10000 || (kind == FM_2610 && !b) || (talks && !speech)) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	rom.program = program->data, rom.programSize = (uint32_t) program->size;
	rom.banksAt = program->size == 0x1C000 ? 0xC000 : 0;  // (one board's are after the 64 KB that the Z80 sees)
	switch (kind) {
	case FM_2610:  // (the board has the long samples' ROM only)
		rom.kind = TAITO_2610, rom.one = true, rom.fmHertz = 8000000, rom.fmGain = 1.0, rom.psgGain = 0.75;
		rom.samples = (struct Ym2610Rom) { .b = b->data, .bSize = (uint32_t) b->size };
		break;
	case FM_2203:
		rom.kind = TAITO_2203_SWITCHES, rom.banks = 0, rom.fmGain = 0.60, rom.psgGain = 0.15;
		rom.switches[0] = hw.port[DSWA], rom.switches[1] = hw.port[DSWB];
		break;
	case FM_PAIR:
		rom.kind = TAITO_2203_PAIR, rom.banks = 0, rom.z80Hertz = 6000000, rom.fmHertz = 3000000, rom.fmGain = 0.30, rom.psgGain = 0.30;
		break;
	case FM_2151_TWO:
		rom.fmGain = 0.35, rom.speechGain = 1.0;
		break;
	default:
		rom.fmGain = kind == FM_2151_LOUD || kind == FM_2151_LOUD_SPEECH ? 0.50 : 0.25, rom.speechGain = kind == FM_2151_LOUD_SPEECH ? 0.60 : 0.50;
		break;
	}
	if (talks) {
		rom.speech = speech->data, rom.speechSize = (uint32_t) speech->size, rom.speakers = kind == FM_2151_TWO ? 2 : 1;
	}
	arcOutput.soundRate = taitoSoundRate(&rom);
	taitoSoundLoad(&rom, BASE_HERTZ);
	return true;
}

static const uint32_t* portOf(const char* const tags[3]) {  // the first of these there is
	const uint32_t* const none = arcPort("");
	for (unsigned i = 0; i < 3 && tags[i]; i++) {
		if (arcPort(tags[i]) != none) {
			return arcPort(tags[i]);
		}
	}
	return none;
}

// A copy's tiles have a byte for each bit of a dot, and its sprites the same, the left half before the right: made as Taito's are
static void straighten(uint8_t* data, size_t size, bool sprite) {
	size_t const each = sprite ? 128 : 32;
	for (size_t at = 0; at + each <= size; at += each) {
		uint8_t from[128], *to = data + at;
		memcpy(from, to, each);
		for (unsigned i = 0; i < each / 4; i++) {  // eight dots
			const uint8_t* const four = from + (sprite ? (i & 1) * 64 + (i >> 1) * 4 : i * 4);
			for (unsigned x = 0; x < 8; x += 2) {
				unsigned pair = 0;
				for (unsigned plane = 0; plane < 4; plane++) {
					pair |= (four[plane] >> (7 - x) & 1u) << (7 - plane) | (four[plane] >> (6 - x) & 1u) << (3 - plane);
				}
				to[i * 4 + x / 2] = (uint8_t) pair;
			}
		}
	}
}

static bool pictures(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	bool const copy = m->sounds == FM_PAIR;
	struct ArcMemory* const sprites = arcMemory(copy ? "sprites" : "pc090oj");
	struct ArcMemory* const back = arcMemory(hw.hasTiles ? "tc0100scn" : "pc080sn");
	if (!sprites || sprites->size < 128 || (!hw.hasDots && (!back || back->size < 32))) {
		snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
		return false;
	}
	if (copy) {
		straighten(sprites->data, sprites->size, true);
		straighten(back->data, back->size, false);
		for (size_t i = 0; i < sprites->size; i++) {
			sprites->data[i] ^= 0xFF;  // (its sprites' clear dot is 15: copySprites turns the others back)
		}
	}
	hw.sprites = (struct Pc090Rom) { .dots = sprites->data, .count = (uint32_t) (sprites->size / 128), .y = m->spritesY, .delayed = m->delayed,
		.colors = hw.hasTiles ? 256 : hw.hasDots ? 512 : 128 };
	if (hw.hasTiles) {
		tc0100RomSet(&hw.tiles, back->data, (uint32_t) back->size, false);
		hw.tiles.x = m->x;
	} else if (hw.hasScreens) {
		hw.screens = (struct Pc080Rom) { .tiles = back->data, .count = (uint32_t) (back->size / 32), .colors = 0x7F, .clear = { 0, copy ? 15 : 0 }, .upward = copy, .still = copy };
	}
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.locksThere = !strcmp(hw.machine->name, "rastan");
	static const char* const tags[PORTS][3] = {
		{ "DSWA" }, { "DSWB" }, { "IN0", "P1", "401001" }, { "IN1", "P2", "401003" }, { "IN2", "SPECIAL" }, { "IN3", "SYSTEM" },
		{ "800007", "F00007" }, { "800009", "F00009", "IN0" }, { "80000B", "F0000B", "IN1" }, { "80000D", "F0000D" }, { "P1X" }, { "P1Y" },
	};
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = portOf(tags[i]);
	}
	static const struct CchipWires wires = { chipIn, chipOut };
	if (!sounds(problem, size) || (hw.machine->chipHertz && !cchipLoad(hw.machine->chipHertz, BASE_HERTZ, &wires, problem, size))) {
		return false;
	}
	arcWordsToHost(program->data, program->size);
	uint16_t* const words = (uint16_t*) (void*) program->data;
	hw.gunX = hw.machine->gunX, hw.gunY = hw.machine->gunY;
	if (!strcmp(set->init, "opwolf") && program->size >= 0x40000) {  // (each version's program has what its gun is off by)
		hw.gunX = 0xEC - (words[0x3FFB0 / 2] & 0xFF), hw.gunY = 0x1C - (words[0x3FFAE / 2] & 0xFF);
	} else if (!strcmp(set->init, "earthjkr") && program->size > 0x7AAA) {
		words[0x7AAA / 2] = 0x317C;  // (a bit that MAME's authors take for one the chip has lost: another set has the program right)
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	mapAll();
	if (!pictures(problem, size)) {
		return false;
	}
	const struct ArcMemory* const other = arcMemory("sub");
	hw.hasSub = hw.hasShared && other && other->size >= 0x8000;
	if (hw.hasSub) {
		memset(&subBus, 0, sizeof(subBus));
		subBus.readOther = subRead, subBus.writeOther = subWrite;
		arcZ80Map(&subBus, 0x0000, 0x7FFF, other->data, NULL);
		arcZ80Map(&subBus, 0xC000, 0xC7FF, sub.ram, sub.ram);
	}

	arcOutput.width = WIDTH, arcOutput.height = hw.machine->height;
	arcOutput.frameRate = FRAMES_SECOND;
	arcOutput.aspect = 4.0 / 3.0;
	for (const struct Place* p = hw.machine->places; p->kind != END; p++) {
		if (p->kind == WORK) {
			arcWork = (struct ArcWork) { ARC_BIG(board.ram), p->last - p->first + 1, p->first };
			arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x4000, p->first };
		} else if (p->kind == TILES || p->kind == SCREENS || p->kind == DOTS) {
			arcWatched[1] = (struct ArcWork) { p->kind == TILES ? (uint8_t*) tiles.ram : p->kind == SCREENS ? (uint8_t*) screens.ram : (uint8_t*) dots, 0x10000, p->first };
		} else if (p->kind == SPRITES || p->kind == SPRITES_LOW) {
			arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites.ram, 0x800, p->first };
		}
	}
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, 0x1000, 0 };
	arcStatePart(&board, sizeof(board), NULL);
	if (hw.hasTiles) {
		arcStatePart(&tiles, sizeof(tiles), NULL);
	}
	if (hw.hasScreens) {
		arcStatePart(&screens, sizeof(screens), NULL);
	}
	if (hw.hasDots) {
		arcStatePart(dots, sizeof(dots), NULL);
	}
	if (hw.hasShared) {
		arcStatePart(&sub, sizeof(sub), NULL);
	}
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	if (hw.machine && hw.machine->chipHertz) {
		cchipUnload();
	}
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&tiles, 0, sizeof(tiles));
	memset(&screens, 0, sizeof(screens));
	memset(dots, 0, sizeof(dots));
	memset(&sub, 0, sizeof(sub));
	clockSet();
	taitoSoundPower();
	if (hw.machine->chipHertz) {
		cchipPower();
	}
	arcClockSet(&sub.clock, SUB_HERTZ, BASE_HERTZ);
	arcZ80Power(&sub.cpu);
	sub.cpu.vector = 0xFF, sub.cpu.event = INT64_MAX;
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (its screens of this kind start at a blank that nobody is told of)
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static uint32_t shownAs(unsigned c) {
	switch (hw.machine->colors) {
	case BGR_444:
		return ((c & 15) << 16 | (c >> 4 & 15) << 8 | (c >> 8 & 15)) * 0x11;
	case RGB_555_LOW:  // (the lowest bit of each is above the others)
		return five((c >> 7 & 30) | (c >> 14 & 1)) << 16 | five((c >> 3 & 30) | (c >> 13 & 1)) << 8 | five((c << 1 & 30) | (c >> 12 & 1));
	default:
		return five(c) << 16 | five(c >> 5) << 8 | five(c >> 10);
	}
}

static uint16_t picture[LINES][WIDTH];
static uint8_t over[LINES][WIDTH];

// Two pictures of 512 x 256. Bit 15 of a dot chooses which four of its bits are its color; three more choose the sixteen
static void drawn(unsigned y) {
	const uint16_t* const from = dots[board.dotsLook & 1][y] + 1;  // (a dot to the left, beside the sprites)
	for (unsigned x = 0; x < WIDTH; x++) {
		uint16_t const c = from[x], group = c << 2 & 0x700;
		picture[y][x] = c & 0x8000 ? 0x800 | group | (c & 0x2000 ? 0 : c >> 9 & 15) : group | (c & 15);
	}
}

// The copy's sprites: other places, and eight words each. The background in front is over them.
static void copySprites(unsigned bank, int top, int bottom) {
	for (const uint16_t* s = board.sprites.ram; s < board.sprites.ram + PC090_WORDS; s += 8) {
		int x = (s[2] - 0x38) & 0x1FF, y = ~(s[1] - 0xFFF1) & 0x1FF;
		x -= x > 400 ? 512 : 0, y -= y > 400 ? 511 : -1;
		uint16_t const color = (uint16_t) ((((s[4] & 15u) | bank) & 0x7F) << 4);
		for (int line = 0; line < 16 && s[0] < hw.sprites.count; line++) {
			if (y + line < top || y + line >= bottom) {
				continue;
			}
			const uint8_t* const from = hw.sprites.dots + s[0] * 128 + (s[3] & 0x80 ? 15 - line : line) * 8;
			for (int i = 0; i < 16; i++) {
				int const at = x + i, along = s[3] & 0x40 ? 15 - i : i;
				unsigned const dot = from[along >> 1] >> (along & 1 ? 0 : 4) & 15;
				if (!dot || at < 0 || at >= WIDTH || (over[y + line][at] & PC090_DRAWN)) {
					continue;
				}
				picture[y + line][at] = over[y + line][at] & 2 ? picture[y + line][at] : (uint16_t) (color | (dot ^ 15));
				over[y + line][at] |= PC090_DRAWN;
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	int const top = m->top, bottom = top + m->height;
	static uint32_t shown[COLORS_ALL];
	bool const copy = m->sounds == FM_PAIR;
	memset(picture, 0, sizeof(picture));
	memset(over, 0, sizeof(over));
	for (int y = top; y < bottom; y++) {
		if (hw.hasDots) {
			drawn((unsigned) y);
		} else if (hw.hasTiles) {
			unsigned const back = tc0100Bottom(&tiles);
			tc0100Line(&tiles, &hw.tiles, back, y, WIDTH, true, picture[y], over[y], 1);
			tc0100Line(&tiles, &hw.tiles, back ^ 1, y, WIDTH, false, picture[y], over[y], 2);
			tc0100Line(&tiles, &hw.tiles, TC0100_TEXT, y, WIDTH, false, picture[y], over[y], 4);
		} else {
			pc080Line(&screens, &hw.screens, 0, y, WIDTH, true, picture[y], over[y], 1);
			pc080Line(&screens, &hw.screens, 1, y, WIDTH, false, picture[y], over[y], 2);
		}
	}
	uint8_t const under = m->under == UNDER_FRONT || (m->under == UNDER_EITHER && (board.look & 1)) ? 6 : m->under == UNDER_NONE ? 0 : 4;
	unsigned const bank = m->bank == BANK_E0 ? (board.look & 0xE0u) >> 1 : (board.look & 0x3Cu) << 2 | (m->bank == BANK_PICTURE ? 0x100 : 0);
	if (copy) {
		copySprites(bank, top, bottom);
	} else {
		pc090Draw(&board.sprites, &hw.sprites, bank, under, top, bottom, picture, over);
	}
	for (unsigned i = 0; i < COLORS_ALL; i++) {
		shown[i] = shownAs(board.color[i]);
	}
	for (int y = top; y < bottom; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[(y - top) * WIDTH + x] = shown[picture[y][x] & (COLORS_ALL - 1)];
		}
	}
}

static void frame(void) {
	clockSet();
	if (!board.late) {
		board.asks |= 1;
		interrupts();
		if (hw.machine->chipHertz) {
			cchipInterrupt();
		}
		sub.cpu.irq = hw.hasSub;
		if (hw.machine->second) {
			arc68kRun(&board.cpu, &bus, SECOND_ASK);
			board.asks |= 2;
			interrupts();
		}
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	pc090Blank(&board.sprites);

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, taitoSoundFrame(TICKS_FRAME, sums));
	if (hw.machine->chipHertz) {
		cchipFrame(TICKS_FRAME);
	}
	if (hw.hasSub) {
		subTo(TICKS_FRAME);
		arcZ80Frame(&sub.cpu, arcClockFrame(&sub.clock, TICKS_FRAME));
	}
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard rastanBoard = { "Taito's boards of 1987 to 1989 with one 68000", load, unload, power, frame, mode };
