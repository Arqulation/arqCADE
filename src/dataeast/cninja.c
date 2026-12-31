/* Copyright (c) Angelo Salese, Bryan McPhail, Charles MacDonald, David Haywood, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/boogwing.cpp, dataeast/cbuster.cpp, dataeast/cninja.cpp, dataeast/cninja_v.cpp, dataeast/darkseal.cpp,
 * dataeast/dassault.cpp, dataeast/dblewing.cpp, dataeast/deco_irq.cpp, dataeast/dietgo.cpp, dataeast/dreambal.cpp, dataeast/funkyjet.cpp,
 * dataeast/mirage.cpp, dataeast/pktgaldx.cpp, dataeast/rohga.cpp, dataeast/sshangha.cpp, dataeast/supbtime.cpp and dataeast/vaportra.cpp
 * (BSD-3-Clause). */

// Data East's boards of 1989 to 1994 with a 68000, one or two of its chips for playfields and one or two for sprites; on most the inputs and the
// sound latch are behind a chip that guards the board. What differs from one to the next are the addresses, the colors and what is over what, so
// a board is a table and a function that puts a line together.

#include "bac06.h"
#include "cninja.h"
#include "deco146.h"
#include "decoace.h"
#include "decocrypt.h"
#include "decolines.h"
#include "decosound.h"
#include "../slices.h"
#include "../eeprom.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	TOP = 8, BOTTOM = 248, HEIGHT = BOTTOM - TOP, WIDE = 320, NARROW = 256,
	LINES = 274, WIDE_LINE = 442, NARROW_LINE = 376, TICKS_DOT = 2,  // of the crystal's lines, 28 or 24 MHz by 4 for a dot
	MAME_LINES = 256, MICRO = 1000000,
	RAM_WORDS = 0x12000, SPRITE_WORDS = 0x800, DRAWN_WORDS = 0x400, COLOR_WORDS = 0x2000,
	OKI_BANK_SIZE = 0x40000, SLICE = 32, NEAR_SLICE = 4, NEAR_SLICES = 64, PLACES = 64,
};

// What is somewhere in the 68000's memory; those from MAPS on with a number in the lower three bits
enum Part {
	NOTHING, RAM, GUARD, RASTER, LATCH, LET_GO, ONES,
	SAME_RAM,          // that of the last place before it
	SHOW_COLORS,       // the colors are taken over
	MAILBOX,           // dassault: the RAM between the two 68000s
	FADER,             // boogwing: the chip that fades the colors
	MAPS = 16,         // of both chips: 0 and 1, 2 and 3
	ROWS = 24,
	CONTROLS = 32,     // of each chip
	SPRITES = 40,
	COLORS = 48,       // 1: the second half of them
	PORTS = 56,
	SHOW = 64,         // the list of sprites is taken over
	ORDERS = 72,       // what is over what, or something like it
	OKI = 80, OKI_FROM = 88,
	OWN = 96,          // something of the board's own
};
struct Where {
	uint32_t from, to;
	uint8_t read, write;
};
enum Port { INPUTS, SYSTEM, SWITCHES, MORE, PORT_COUNT = 9 };

enum { SMALL = DECO_SMALL, LARGE = DECO_LARGE, SMALL_BACK = DECO_SMALL_BACK, LARGE_BACK = DECO_LARGE_BACK };  // the usual sets of tiles
enum { TILE_SETS = 6, SPRITE_TILES = 4, NO_SET = 0xFF };  // the playfields' four, then each sprite chip's

struct Field {                         // struct Deco16Look's, with the numbers of sets of tiles
	uint8_t small, large;
	uint16_t smallColors, largeColors;
	uint8_t flags;
	uint32_t (*bank)(unsigned bits);
	int8_t moved[2];
};
enum { IS_NARROW = 1, IS_TALL = 2, NO_ROWS = 4, FIRST_ROWS = 8, NO_COLOR = 16, MAME_STAYS = 32 };  // the last: MAME 0.285 doesn't move it

enum Sprites { NO_SPRITES, ONE_LIST, ONE_OTHER, TWO_LISTS, TWO_OTHERS, OLD_CHIP };  // the later kind of list; an MXC 06

enum Colors { PAIRS, HALVES, FOUR_BITS, FIVE_BITS, DIM_HALVES, FADED };
enum SoundKind { HUC, Z80_LATCH, Z80_SHARED, Z80_COPY, Z80_BANKED, OWN_OKIS };

struct Sound {
	uint8_t kind;
	uint32_t hertz, mameHertz;
	uint8_t mameSlow;
	uint32_t opn, opm, oki[2];
	double opnGain, opmGain, okiGain[2];
	bool stereo, okiLow;
	uint8_t pins[2];                   // which of the YM2151's pins has the upper half of a chip's samples, if one does
};
struct Crypt {
	const char* tag;                   // of a memory with tiles
	enum DecoTiles chip;               // that reads them
};
struct Machine {
	const char* name;
	uint32_t hertz;
	uint16_t width;
	double refresh;                    // of MAME's picture; 0: as here
	uint16_t blank;                    // and how long its blank is, in microseconds
	bool lineLater;                    // MAME has a change of a chip's registers from the next line on, wherever in a line it comes
	uint32_t mask;                     // of the address lines that are looked at; 0: all
	const struct Where* places;
	const char* ports[PORT_COUNT];
	uint8_t vblank;                    // the bit of SYSTEM that says so
	uint8_t eepromPort, eepromBit;     // where the EEPROM is read, if there is one
	uint8_t levels[3];                 // of the interrupts: the blank's, and the two others there may be
	bool kept;                         // the first is there until the program lets it go, not until it is taken
	struct DecoSet tiles[TILE_SETS];
	struct Field fields[4];
	uint8_t sprites;
	uint8_t colors;
	bool colorsLater;                  // they are taken over at once, like the sprites
	bool buffered;                     // the lists of sprites are
	bool copied;                       // and that happens by itself at each blank
	bool copyList;                     // the list has the order of cninja's copy
	bool turned;                       // the picture is the right way up with the bit for turning it over set
	uint8_t turner;                    // whose chip's bit it is
	bool opposite;                     // the sprites are the other way round than the playfields
	uint8_t forced;                    // the first chip's playfields can't be switched off (1), or the second's (2)
	uint16_t backdrop;                 // the color behind everything
	uint16_t spriteColors[2];          // where each chip's sprites' begin
	uint8_t spriteBits;                // of a sprite's color, where all of them are drawn alike
	void (*line)(int y, uint32_t* out);
	struct Deco146Look guard;
	bool whole;                        // the guard gets all of an address, for its upper bits choose where it is
	const struct Sound* sound;
	struct Crypt crypts[4];
	const struct Deco102Turns* turns;  // of an encrypted program
	void (*prepare)(void), (*after)(void);  // what else is done to the memories, before they are decrypted and after
	uint16_t (*read)(uint32_t address);
	void (*write)(uint32_t address, uint16_t data, uint16_t mask);
};
enum { ONE_BLANK = 6 };                // most boards' level

static struct {
	struct Arc68k cpu, second;
	struct ArcClock clock;
	struct Deco16 chip[2];
	struct Deco146 guard;
	uint16_t ram[RAM_WORDS];
	uint16_t sprites[2][SPRITE_WORDS], shown[2][SPRITE_WORDS];
	uint16_t colors[COLOR_WORDS], colorsShown[COLOR_WORDS / 2];
	uint16_t orders[4];
	uint16_t ace[DECO_ACE_WORDS];
	uint16_t mailbox[0x800];           // dassault: the RAM between the two 68000s
	uint32_t rest;                     // what is left of a tick between frames, on MAME's terms, in 1/2^32
	uint32_t written;                  // when the EEPROM will have written, in ticks from the frame's start
	uint8_t asks, asksSecond;
	uint8_t late, frames;
	uint8_t raster, rasterLine;        // the chip for raster interrupts: its register, and the line
	uint8_t near;                      // dassault: how many more slices are short
	uint8_t keys;                      // mirage: the rows of keys that are read
} board;
static struct {
	const uint32_t* port[PORT_COUNT];
	const struct Machine* machine;
	struct ArcTiles tiles[TILE_SETS];
	unsigned chips;                    // how many draw sprites
	bool second;                       // there is another 68000
	uint16_t* opcodes;                 // a program as it runs, where that is encrypted
	struct Deco146Look guard;
	uint32_t mask;                     // of the address lines
	uint32_t base;                     // ticks in a second
	uint32_t length, blank;            // of a frame and its blank in ticks
	uint32_t lines;                    // in a frame
	uint64_t remainder;                // a frame's part of a tick, in 1/2^32
	uint32_t ticks;                    // of the present frame
	bool began;                        // which began a part of a tick later
	uint16_t ramAt[PLACES];            // where in the RAM each place of the table begins, in blocks of 256 words
	uint8_t first[ARC_68K_PAGES];      // the first place in the table that touches each page
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus, busSecond;
static int drawn;                      // the picture's next line to draw
static bool huesOld;                   // the colors have changed since deco.hues was made

// --- The time ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint64_t mameRate(void) {       // its dots or pictures a second
	return hw.machine->refresh > 0 ? (uint64_t) hw.machine->refresh : hw.machine->width == WIDE ? 7000000 : 6000000;
}

static bool blankNow(void) {
	return !isOverPart(&board.clock, readCycle68k(), hw.blank, hw.began, 2, mameRate())
		|| isTherePart(&board.clock, readCycle68k(), hw.ticks, board.rest != 0, 2, mameRate());  // (an instruction may end after the frame)
}

// The EEPROM tells how long it takes to write in microseconds, which is too coarse for a program that counts its waits for it. So its own time is only
// whether it has written what it was told, and board.written says when.
static int32_t written(uint64_t now) {
	return now >= board.written;
}

static void eepromTo(bool select, bool clock, bool in) {
	enum { DONE = 1 };
	uint64_t const now = nowTicks();
	int32_t const before = written(now);
	eepromSet(&eeprom, select, clock, in, before);
	if (eeprom.busy > DONE) {
		board.written = (uint32_t) (now + (uint64_t) (eeprom.busy - before) * hw.base / MICRO), eeprom.busy = DONE;
	}
}

// --- The interrupts ---

enum { ASKS_BLANK = 1, ASKS_FIRST = 2, ASKS_SECOND = 4 };  // the latter two at the line that the raster chip was given; or from the mailbox
enum { RASTER_OFF = 0x02, RASTER_FIRST = 0x10 };

static int highest(const uint8_t levels[3], uint8_t asks) {
	int level = 0;
	for (unsigned i = 0; i < 3; i++) {
		level = asks >> i & 1 && levels[i] > level ? levels[i] : level;
	}
	return level;
}

static void ask(uint8_t asks) {
	board.asks = asks;
	arc68kIrq(&board.cpu, highest(hw.machine->levels, asks));
}

static void askSecond(uint8_t asks) {  // dassault's second 68000
	static const uint8_t levels[3] = { 5, 6, 0 };
	board.asksSecond = asks;
	arc68kIrq(&board.second, highest(levels, asks));
}

static void acknowledge(int level) {
	if (level == hw.machine->levels[0] && !hw.machine->kept) {
		ask(board.asks & (uint8_t) ~ASKS_BLANK);
	}
}

static uint8_t rasterRead(unsigned n) {
	switch (n) {
	case 1: return board.rasterLine;
	case 2:
		ask(board.asks & ASKS_BLANK);
		return 0xFF;
	case 3: {
		uint64_t const now = nowTicks();
		bool const beside = now * hw.lines % hw.ticks > (uint64_t) hw.ticks * hw.machine->width / (hw.machine->width == WIDE ? WIDE_LINE : NARROW_LINE);
		return (uint8_t) (0x80 | (board.asks & (ASKS_FIRST | ASKS_SECOND) ? 0x20 : 0) | (board.asks & ASKS_BLANK ? 0x10 : 0) | (blankNow() ? 2 : 0) | beside);
	}
	default: return 0;
	}
}

static void rasterWrite(unsigned n, uint8_t data) {
	switch (n) {
	case 0:
		board.raster = data;
		if (data & RASTER_OFF) {
			ask(board.asks & ASKS_BLANK);
		}
		break;
	case 1: board.rasterLine = data; break;
	case 2: ask(board.asks & (uint8_t) ~ASKS_BLANK); break;
	default: break;
	}
}

// --- The 68000's memory ---

static void drawTo(int bottom);

// How far the picture is: the line that is being drawn, or the one after it when its dots are over
static int lineNow(void) {
	uint64_t const at = nowTicks() * hw.lines;
	int const line = (int) (at / hw.ticks) - ((int) hw.lines - BOTTOM);
	bool const over = at % hw.ticks > (uint64_t) hw.ticks * hw.machine->width / (hw.machine->width == WIDE ? WIDE_LINE : NARROW_LINE);
	return line + (over || (arcMameLike && hw.machine->lineLater));
}

static const struct Where* whereIs(uint32_t address) {
	for (const struct Where* w = hw.machine->places + hw.first[address >> ARC_68K_PAGE]; w->to; w++) {
		if (address >= w->from && address <= w->to) {
			return w;
		}
	}
	return NULL;
}

// Where a word of plain memory is, of a part and an offset; NULL for what isn't plain
static uint16_t* wordOf(const struct Where* w, unsigned part, uint32_t word) {
	unsigned const n = part & 7;
	switch (part < MAPS ? part : part & ~7u) {
	case RAM: case SAME_RAM: return &board.ram[((uint32_t) hw.ramAt[w - hw.machine->places] << 8) + word];
	case FADER: return &board.ace[word % DECO_ACE_WORDS];
	case MAPS: return &board.chip[n >> 1].map[n & 1][word & 0xFFF];
	case ROWS: return &board.chip[n >> 1].rows[n & 1][word & 0x3FF];
	case SPRITES: return &board.sprites[n][word & (SPRITE_WORDS - 1)];
	case COLORS: return &board.colors[(n * (COLOR_WORDS / 4) + word) & (COLOR_WORDS - 1)];
	case ORDERS: return &board.orders[n];
	default: return NULL;
	}
}

static uint16_t portRead(unsigned n) {
	const struct Machine* const m = hw.machine;
	uint16_t data = (uint16_t) *hw.port[n];
	if (n == SYSTEM && m->vblank) {
		data = (uint16_t) ((data & ~m->vblank) | (blankNow() ? m->vblank : 0));
	}
	if (m->eepromBit && n == m->eepromPort) {
		data = (uint16_t) ((data & ~m->eepromBit) | (eepromOut(&eeprom, written(nowTicks())) ? m->eepromBit : 0));
	}
	return data;
}

static uint32_t guardAddress(const struct Where* w, uint32_t address) {
	uint32_t const at = hw.machine->whole ? address : address - w->from;
	return hw.machine->guard.wires == DECO146_PKTGALDX ? at & 0x7FFF : deco146Address(at);
}

// The RAM between dassault's two 68000s: writing its last word asks the second for an interrupt, and the one before that the first; each lets go by
// reading it
enum { FOR_FIRST = 0x7FE, FOR_SECOND = 0x7FF };

static uint16_t mailboxRead(unsigned word, bool second) {
	board.near = NEAR_SLICES;
	arc68kStop();
	if (second && word == FOR_SECOND) {
		askSecond(board.asksSecond & (uint8_t) ~ASKS_FIRST);
	} else if (!second && word == FOR_FIRST) {
		ask(board.asks & (uint8_t) ~ASKS_FIRST);
	}
	return board.mailbox[word];
}

static void mailboxWrite(unsigned word, uint16_t data, uint16_t mask, bool second) {
	board.near = NEAR_SLICES;
	arc68kStop();
	board.mailbox[word] = (uint16_t) ((board.mailbox[word] & ~mask) | (data & mask));
	if (second && word == FOR_FIRST) {
		ask(board.asks | ASKS_FIRST);
	} else if (!second && word == FOR_SECOND) {
		askSecond(board.asksSecond | ASKS_FIRST);
	}
}

static uint16_t wordRead(uint32_t address, uint16_t mask) {
	address &= hw.mask;
	const struct Where* const w = whereIs(address);
	if (!w) {
		return 0;
	}
	unsigned const part = w->read, n = part & 7;
	uint32_t const word = (address - w->from) >> 1;
	switch (part < MAPS ? part : part & ~7u) {
	case GUARD: return deco146Read(&board.guard, &hw.guard, guardAddress(w, address));
	case RASTER: return mask & 0xFF ? rasterRead(word & 3) : 0;
	case LET_GO:
		ask(board.asks & (uint8_t) ~ASKS_BLANK);
		return hw.machine->colors == FOUR_BITS ? 0xFFFF : 0;
	case ONES: return 0xFFFF;
	case SHOW: memcpy(board.shown[n], board.sprites[n], sizeof(board.shown[n])); return 0;
	case MAILBOX: return mailboxRead(word & 0x7FF, false);
	case PORTS: return portRead(n);
	case OKI: return mask & 0xFF ? decoSoundOkiRead(nowTicks(), n) : 0;
	case OWN: return hw.machine->read ? hw.machine->read(address) : 0;
	default: {
		const uint16_t* const plain = wordOf(w, part, word);
		return plain ? *plain : 0;
	}
	}
}

static void wordWrite(uint32_t address, uint16_t data, uint16_t mask) {
	address &= hw.mask;
	const struct Where* const w = whereIs(address);
	if (!w) {
		return;
	}
	unsigned const part = w->write, n = part & 7, kind = part < MAPS ? part : part & ~7u;
	uint32_t const word = (address - w->from) >> 1;
	switch (kind) {
	case GUARD:
		if (deco146Write(&board.guard, &hw.guard, guardAddress(w, address), data, mask)) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case RASTER:
		if (mask & 0xFF) {
			rasterWrite(word & 3, (uint8_t) data);
		}
		break;
	case LATCH:
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case SHOW_COLORS:
		memcpy(board.colorsShown, board.colors, sizeof(board.colorsShown));
		huesOld = true;
		break;
	case MAILBOX: mailboxWrite(word & 0x7FF, data, mask, false); break;
	case LET_GO: ask(board.asks & (uint8_t) ~ASKS_BLANK); break;
	case CONTROLS:
		drawTo(lineNow());
		deco16Write(&board.chip[n], 0, DECO16_CONTROL, word, data, mask);
		if (hw.machine->forced == n + 1) {
			board.chip[n].control[5] |= 0x8080;
		}
		break;
	case SHOW: memcpy(board.shown[n], board.sprites[n], sizeof(board.shown[n])); break;
	case OKI:
		if (mask & 0xFF) {
			decoSoundOkiWrite(nowTicks(), n, (uint8_t) data);
		}
		break;
	case OKI_FROM: decoSoundOkiFrom(nowTicks(), n, (data & 3u) * OKI_BANK_SIZE); break;
	case OWN:
		if (hw.machine->write) {
			hw.machine->write(address, data, mask);
		}
		break;
	default: {
		uint16_t* const plain = wordOf(w, part, word);
		if (plain) {
			*plain = (uint16_t) ((*plain & ~mask) | (data & mask));
			huesOld |= kind == COLORS || kind == FADER;
		}
		break;
	}
	}
}

// dassault's second 68000 has its own RAM, the first chip's sprites and the mailbox
static uint16_t secondRead(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address & ~0xFFFu) {
	case 0x100000: return address == 0x100004 ? (blankNow() ? 0xFFFF : 0) : 0;
	case 0x3FE000: return mailboxRead(address >> 1 & 0x7FF, true);
	default: return 0;
	}
}

static void secondWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x3FE000 && address <= 0x3FEFFF) {
		mailboxWrite(address >> 1 & 0x7FF, data, mask, true);
	} else if (address == 0x100000) {
		memcpy(board.shown[0], board.sprites[0], sizeof(board.shown[0]));
	} else if (address == 0x100002) {
		askSecond(board.asksSecond & (uint8_t) ~ASKS_BLANK);
	}
}

// --- The boards' own registers ---

// cbuster: a word written gives another to read; what is behind the second playfield, and what before it, changes with some of them
enum { CBUSTER_ANSWER, CBUSTER_ORDER };

static uint16_t cbusterRead(uint32_t address) {
	(void) address;
	return board.orders[CBUSTER_ANSWER];
}

static void cbusterWrite(uint32_t address, uint16_t data, uint16_t mask) {
	enum { AS_IT_IS = 2 };
	static const struct {
		uint16_t written, answer;
		uint8_t order;
	} answers[] = { { 0x9A00, 0, AS_IT_IS }, { 0xAA, 0x74, AS_IT_IS }, { 0x0200, 0x6300, AS_IT_IS }, { 0x9A, 0xE, AS_IT_IS }, { 0x55, 0x1E, AS_IT_IS },
		{ 0x0E, 0x0E, 0 }, { 0x00, 0x0E, 0 }, { 0xF1, 0x36, 1 }, { 0x80, 0x2E, 1 }, { 0x40, 0x1E, 1 }, { 0xC0, 0x3E, 0 }, { 0xFF, 0x76, 1 } };
	(void) address;
	for (unsigned i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
		if ((data & mask) == answers[i].written) {
			board.orders[CBUSTER_ANSWER] = answers[i].answer;
			board.orders[CBUSTER_ORDER] = answers[i].order == AS_IT_IS ? board.orders[CBUSTER_ORDER] : answers[i].order;
		}
	}
}

// sshangha: eight bytes of the Z80's RAM
static uint16_t sshanghaRead(uint32_t address) {
	decoSoundTo(nowTicks());
	return decoSoundRam()[address >> 1 & 7];
}

static void sshanghaWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (mask & 0xFF) {
		decoSoundTo(nowTicks());
		decoSoundRam()[address >> 1 & 7] = (uint8_t) data;
	}
}

static uint16_t sshanghabRead(uint32_t address) {  // its copy has the inputs in what would be the guard's place
	switch (address) {
	case 0x084050: return portRead(INPUTS);
	case 0x08476A: return portRead(SYSTEM);
	case 0x0840AC: return portRead(SWITCHES);
	default: return address >= 0x101000 ? sshanghaRead(address) : 0;
	}
}

// mirage: the keys of a mahjong panel, an EEPROM, and the samples of both MSM6295s in banks
enum { EFFECTS, MUSIC };

static uint16_t mirageRead(uint32_t address) {
	static const uint8_t bits[5] = { 0, 3, 1, 4, 2 };  // of the register, for each row
	uint32_t keys = 0x3F;
	(void) address;
	for (unsigned i = 0; i < 5; i++) {
		keys &= board.keys >> bits[i] & 1 ? *hw.port[MORE + i] : 0x3F;
	}
	return (uint16_t) (0xFFC0 | keys);
}

static void mirageWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (!(mask & 0xFF)) {
		return;
	}
	switch (address) {
	case 0x16C000: decoSoundOkiFrom(nowTicks(), EFFECTS, (data & 3u) * OKI_BANK_SIZE); break;
	case 0x16C002:
		eepromTo(data & 0x40, data & 0x20, data & 0x10);
		decoSoundOkiFrom(nowTicks(), MUSIC, (data & 7u) * OKI_BANK_SIZE);
		break;
	case 0x16C004: board.keys = data & 0x1F; break;
	default: break;
	}
}

static void dreambalWrite(uint32_t address, uint16_t data, uint16_t mask) {
	(void) address;
	if (mask & 0xFF) {
		eepromTo(data & 4, data & 2, data & 1);
	}
}

// --- The picture ---

static uint8_t oldSprites[HEIGHT][NARROW];  // of an MXC 06

static inline bool noneOfEight(const uint16_t* dots) {  // (no sprite there: as most of a line)
	uint64_t parts[2];
	memcpy(parts, dots, sizeof(parts));
	return !(parts[0] | parts[1]);
}

static void lineOver(int y, uint32_t* out) {     // the sprites over everything
	decoFill(out, hw.machine->backdrop);
	decoUnder(1, y, out, 0);
	decoOver(0, y, out, 0);
	decoSprites(0, y, out, 0, 0, hw.machine->spriteColors[0], hw.machine->spriteBits, 256);
}

static void lineBetween(int y, uint32_t* out) {  // or between the two playfields
	decoFill(out, hw.machine->backdrop);
	decoOver(1, y, out, 0);
	decoSprites(0, y, out, 0, 0, hw.machine->spriteColors[0], hw.machine->spriteBits, 256);
	decoOver(0, y, out, 0);
}

static void lineDblewing(int y, uint32_t* out) {
	decoFill(out, 0);
	decoOver(1, y, out, 0);
	decoOver(0, y, out, 0);
	if (hw.machine->sprites) {  // (dreambal has none)
		decoSprites(0, y, out, 0, 0, hw.machine->spriteColors[0], hw.machine->spriteBits, 256);
	}
}

static void lineMirage(int y, uint32_t* out) {
	enum { NUMBER = 256 };
	decoFill(out, hw.machine->backdrop);
	for (unsigned x = 0; arcMameLike && x < WIDE; x++) {
		out[x] = NUMBER;            // MAME takes the color's number for the color itself
	}
	decoUnder(1, y, out, 0);
	decoOver(0, y, out, 1);
	const uint16_t* const from = decoSpriteLine(0, y);
	for (unsigned x = 0; x < WIDE; x++) {
		if (from[x] && !(from[x] & DECO_FIRST_BIT && deco.level[x])) {
			out[x] = deco.hues[decoHue(from[x], hw.machine->spriteColors[0], 31, 4)];
		}
	}
}

static void lineDarkseal(int y, uint32_t* out) {
	memset(out, 0, NARROW * sizeof(out[0]));
	decoOver(2, y, out, 0);
	decoOver(3, y, out, 0);
	decoOver(0, y, out, 0);
	decoSprites(0, y, out, 0, 0, hw.machine->spriteColors[0], 31, 256);
	decoOver(1, y, out, 0);
}

static void lineCbuster(int y, uint32_t* out) {
	enum { ORDER_CBUSTER = 1, SECOND = 0x1000 };  // the upper half of the sprites' colors, which are elsewhere
	decoFill(out, 0);
	decoUnder(3, y, out, 0);
	decoSprites(0, y, out, DECO_FIRST_BIT | SECOND, DECO_FIRST_BIT, 0x100, 15, 256);
	decoSprites(0, y, out, DECO_FIRST_BIT | SECOND, DECO_FIRST_BIT | SECOND, 0x500, 15, 256);
	decoOver(board.orders[ORDER_CBUSTER] ? 1 : 2, y, out, 0);
	decoOver(board.orders[ORDER_CBUSTER] ? 2 : 1, y, out, 0);
	decoSprites(0, y, out, DECO_FIRST_BIT | SECOND, 0, 0x100, 15, 256);
	decoSprites(0, y, out, DECO_FIRST_BIT | SECOND, SECOND, 0x500, 15, 256);
	decoOver(0, y, out, 0);
}

static void lineVaportra(int y, uint32_t* out) {
	static const uint8_t orders[4][3] = { { 3, 2, 1 }, { 2, 3, 1 }, { 3, 1, 2 }, { 2, 1, 3 } };  // from the back to the front
	const uint8_t* const order = orders[board.orders[0] & 3];
	decoFill(out, 0);
	decoUnder(order[0], y, out, 0);
	decoOver(order[1], y, out, 0);
	decoOver(order[2], y, out, 1);
	const uint8_t* const from = oldSprites[y - TOP];
	for (unsigned x = 0; x < NARROW; x++) {
		if (from[x] && !(deco.level[x] && from[x] >> 4 >= board.orders[1])) {
			out[x] = deco.hues[0x100 + from[x]];
		}
	}
	decoOver(0, y, out, 0);
}

enum { BACK = 1, MIDDLE = 2, FRONT = 4 };
static const uint8_t cninjaBehind[4] = { 0, FRONT, FRONT | MIDDLE, FRONT | MIDDLE };

static void lineCninja(int y, uint32_t* out) {
	decoFill(out, hw.machine->backdrop);
	decoUnder(3, y, out, BACK);
	decoOver(2, y, out, MIDDLE);
	if (decoField(1, y)) {  // the first half of each of its colors is but in the middle
		decoPut(deco.dots[1], out, 0);
		for (unsigned x = 0; x < NARROW; x++) {
			deco.level[x] |= deco.dots[1][x] & DECO16_SOLID ? deco.dots[1][x] & 8 ? FRONT : MIDDLE : 0;
		}
	}
	decoSpritesAmong(0, y, out, cninjaBehind, 13, hw.machine->spriteColors[0], 31, 4);
	decoOver(0, y, out, 0);
}

static void lineEdrandy(int y, uint32_t* out) {
	decoFill(out, hw.machine->backdrop);
	decoUnder(3, y, out, BACK);
	decoOver(2, y, out, MIDDLE);
	decoOver(1, y, out, FRONT);
	decoSpritesAmong(0, y, out, cninjaBehind, 13, hw.machine->spriteColors[0], 31, 4);
	decoOver(0, y, out, 0);
}

static void lineRobocop2(int y, uint32_t* out) {
	enum { TOGETHER = 4, TURNED = 8 };
	unsigned const order = board.orders[0];
	decoFill(out, hw.machine->backdrop);
	if (!(order & TOGETHER)) {
		decoUnder(3, y, out, BACK);
	}
	if (order & TURNED) {
		decoOver(1, y, out, MIDDLE);
	}
	if (!(order & TOGETHER)) {
		decoOver(2, y, out, order & TURNED ? FRONT : MIDDLE);
	} else if (decoBoth(1, y, NULL)) {
		decoPut(deco.dots[2], out, order & TURNED ? FRONT : MIDDLE);
	}
	if (!(order & TURNED)) {
		decoOver(1, y, out, FRONT);
	}
	decoSpritesAmong(0, y, out, cninjaBehind, 13, hw.machine->spriteColors[0], 31, 4);
	decoOver(0, y, out, 0);
}

static void lineMutantf(int y, uint32_t* out) {
	bool const secondOver = board.orders[0] & 1;
	decoFill(out, hw.machine->backdrop);
	decoUnder(3, y, out, 0);
	decoOver(1, y, out, 0);
	decoOver(2, y, out, 0);
	for (unsigned i = 0; i < 2; i++) {
		if (secondOver == !i) {
			decoSprites(0, y, out, 0, 0, hw.machine->spriteColors[0], 31, 256);
		} else {
			decoSprites(1, y, out, 0, 0, hw.machine->spriteColors[1], 15, 0x80);
		}
	}
	decoOver(0, y, out, 0);
}

static void lineRohga(int y, uint32_t* out) {
	static const uint8_t behind[4] = { 0, 0, FRONT, FRONT | MIDDLE };
	enum { TOGETHER = 4 };
	unsigned const order = board.orders[0];
	decoFill(out, hw.machine->backdrop);
	switch (order & 3) {
	case 0:
		if (!(order & TOGETHER)) {
			decoUnder(3, y, out, BACK);
			decoOver(2, y, out, MIDDLE);
		} else if (decoBoth(1, y, NULL)) {
			decoPutAll(deco.dots[2], out, BACK | MIDDLE);
		}
		decoOver(1, y, out, FRONT);
		break;
	case 1:
		decoUnder(3, y, out, BACK);
		decoOver(1, y, out, MIDDLE);
		decoOver(2, y, out, FRONT);
		break;
	case 2:
		decoOver(1, y, out, BACK);
		decoOver(3, y, out, MIDDLE);
		decoOver(2, y, out, FRONT);
		break;
	default: break;
	}
	if (hw.machine->tiles[SPRITE_TILES].kind == DECO_LARGE_6) {
		decoSpritesAmong(0, y, out, behind, 12, hw.machine->spriteColors[0], 15, 6);
	} else {  // (schmeisr, where a wire was added for the color's lowest bit)
		const uint16_t* const from = decoSpriteLine(0, y);
		for (unsigned x = 0; x < WIDE; x++) {
			if (from[x] && !(deco.level[x] & behind[from[x] >> 12 & 3])) {
				out[x] = deco.hues[hw.machine->spriteColors[0] + ((from[x] >> DECO_COLOR & 15u) << 2 | (from[x] >> 14 & 1u)) * 16 + (from[x] & 15u)];
			}
		}
	}
	decoOver(0, y, out, 0);
}

static void lineWizdfire(int y, uint32_t* out) {
	unsigned const first = hw.machine->spriteColors[0];
	decoFill(out, hw.machine->backdrop);
	decoUnder(3, y, out, 0);
	decoSprites(0, y, out, DECO_HIGHEST | DECO_HIGHER, DECO_HIGHEST | DECO_HIGHER, first, 31, 256);
	decoOver(1, y, out, 0);
	decoSprites(0, y, out, DECO_HIGHEST | DECO_HIGHER, DECO_HIGHEST, first, 31, 256);
	if (decoField(2, y)) {
		if ((board.orders[0] & 0x1F) == 0x1F) {
			for (unsigned x = 0; x < WIDE; x++) {
				out[x] = deco.dots[2][x] & DECO16_SOLID ? decoBlend(out[x], deco.hues[deco.dots[2][x] & (DECO_HUES - 1)], 0x80) : out[x];
			}
		} else {
			decoPut(deco.dots[2], out, 0);
		}
	}
	decoSprites(0, y, out, DECO_HIGHEST, 0, first, 31, 256);
	const uint16_t* const from = decoSpriteLine(1, y);
	for (unsigned x = 0; x < WIDE; x++) {
		if (from[x]) {
			uint32_t const hue = deco.hues[decoHue(from[x], hw.machine->spriteColors[1], 15, 4)];
			out[x] = from[x] & 0x1000 ? decoBlend(out[x], hue, 0x80) : hue;
		}
	}
	decoOver(0, y, out, 0);
}

static void lineNitrobal(int y, uint32_t* out) {
	// How far to the front each of the first chip's sprites is, by the upper three bits of its color; the playfield is at 8 or 40, the second
	// chip's sprites at 80 or 10
	static const uint16_t places[2][8] = {
		{ 0x200, 0x020, 0x008, 0x002, 0x100, 0x040, 0x004, 0x001 }, { 0x080, 0x004, 0x002, 0x001, 0x100, 0x020, 0x008, 0x200 } };
	bool const other = board.orders[0] == 0x20;
	unsigned const field1 = other ? 0x40 : 0x08, second = other ? 0x10 : 0x80;
	decoFill(out, hw.machine->backdrop);
	if (decoBoth(1, y, NULL)) {
		decoPutAll(deco.dots[2], out, 0);
	}
	decoOver(1, y, out, 1);
	const uint16_t *const one = decoSpriteLine(0, y), *const two = decoSpriteLine(1, y);
	for (unsigned x = 0; x < WIDE; x++) {
		if (!(x & 7) && noneOfEight(one + x) && noneOfEight(two + x)) {
			x += 7;
			continue;
		}
		unsigned const behind = deco.level[x] ? field1 : 0, place = places[other][one[x] >> 13];
		bool const there = one[x] && place > behind;
		if (there) {
			out[x] = deco.hues[decoHue(one[x], hw.machine->spriteColors[0], 31, 4)];
		}
		if (two[x] && second > behind && (!there || second > place)) {
			uint32_t const hue = deco.hues[decoHue(two[x], hw.machine->spriteColors[1], 15, 4)];
			out[x] = two[x] & 0x1000 ? decoBlend(out[x], hue, 0x80) : hue;
		}
	}
	decoOver(0, y, out, 0);
}

static void lineDassault(int y, uint32_t* out) {
	unsigned const order = board.orders[0] & 3;
	decoFill(out, hw.machine->backdrop);
	decoUnder(3, y, out, 0);
	for (unsigned step = 0; step < 8 && order != 2; step++) {
		// The first chip's sprites in four steps, by their two upper bits; the second's all at once, and some of them half seen through
		static const uint8_t steps[4][8] = {  // 0 to 3: those sprites; 4 and 5: the playfields 1 and 2; 6: the second chip
			{ 3, 4, 2, 5, 1, 6, 0, 7 }, { 3, 5, 2, 6, 1, 4, 0, 7 }, { 7 }, { 3, 5, 2, 4, 1, 6, 0, 7 } };
		unsigned const what = steps[order][step];
		if (what == 4 || what == 5) {
			decoOver(what - 3, y, out, 0);
		} else if (what < 7) {
			const uint16_t* const from = decoSpriteLine(what == 6, y);
			unsigned const colors = hw.machine->spriteColors[what == 6];
			for (unsigned x = 0; x < WIDE; x++) {
				if (!(x & 7) && noneOfEight(from + x)) {
					x += 7;
					continue;
				}
				if (from[x] && (what == 6 || (from[x] >> 13 & 3) == what)) {
					uint32_t const hue = deco.hues[decoHue(from[x], colors + (from[x] & DECO_FIRST_BIT ? 0x200 : 0), 31, 4)];
					out[x] = what == 6 && from[x] & (DECO_HIGHEST | DECO_HIGHER) ? decoBlend(out[x], hue, 0x80) : hue;
				}
			}
		}
	}
	decoOver(0, y, out, 0);
}

static Dots mixSshangha(Dots one, Dots two) {
	return (two & 0x300) ^ ((one & 0x10) << 5 | (one & 15) | (two & 15) << 4);
}

// pktgaldxb: no such chips. The playfields are lists of single tiles as the sprites are, one after the other in the RAM: the farther one first
static void lineTiles(int y, uint32_t* out) {
	enum { WORDS = 8, NEARER = 0x1600 / 2, SPRITES_FROM = 0x2000 / 2, LIST_END = 0x4000 / 2, SIDE = 16, LEFT = 0xC2, ABOVE = 8, COLORS_MASK = 63 };
	const struct ArcTiles* const tiles = &hw.tiles[0];
	memset(out, 0, (size_t) hw.machine->width * sizeof(out[0]));
	for (unsigned i = 0; i < LIST_END; i += WORDS) {
		const uint16_t* const s = board.ram + i;
		int const top = (s[4] & (i < NEARER ? 0x1FF : 0xFF)) - ABOVE, left = (i < NEARER ? s[0] : s[0] & 0x1FF) - LEFT;
		if (y < top || y >= top + SIDE) {
			continue;
		}
		uint32_t const tile = (s[3] | (uint32_t) s[2] << 16) ^ (i < NEARER ? 0x1000 : i < SPRITES_FROM ? 0x4000 : 0x3000);
		const uint8_t* const row = tiles->dots + (size_t) (tile % tiles->count) * SIDE * SIDE + (y - top) * SIDE;
		const uint32_t* const hues = deco.hues + (s[1] >> 1 & COLORS_MASK) * 16;
		for (int x = left < 0 ? -left : 0; x < SIDE && left + x < hw.machine->width; x++) {
			if (row[x]) {
				out[left + x] = hues[row[x]];
			}
		}
	}
}

static void lineSshangha(int y, uint32_t* out) {
	bool const together = !(board.orders[0] & 4);
	memset(out, 0, WIDE * sizeof(out[0]));
	if (!together) {
		decoOver(1, y, out, 0);
	} else if (decoBoth(0, y, mixSshangha)) {
		decoPut(deco.dots[0], out, 0);
	}
	decoSprites(0, y, out, 0, 0, hw.machine->spriteColors[0], 15, 256);
	decoSprites(1, y, out, DECO_HIGHER, DECO_HIGHER, hw.machine->spriteColors[1], 15, 256);
	if (!together) {
		decoOver(0, y, out, 0);
	}
	decoSprites(1, y, out, DECO_HIGHER, 0, hw.machine->spriteColors[1], 15, 256);
}

// The playfields as numbers of colors, for the sprites are faded with them or not
static void numbers(unsigned n, uint16_t* to, bool all, uint8_t as) {
	for (unsigned x = 0; x < WIDE; x++) {
		if (all || deco.dots[n][x] & DECO16_SOLID) {
			to[x] = deco.dots[n][x] & (DECO_HUES - 1), deco.level[x] |= as;
		}
	}
}

static void lineBoogwing(int y, uint32_t* out) {
	enum { NONE = 0xFFFF, UNFADED = 8, SHADOWS = 0x22 };
	unsigned const mode = board.orders[0] & 7, plain = board.orders[0] & UNFADED ? 0x800 : 0;
	uint16_t behind[WIDE];
	bool shade = false;
	decoFill(out, hw.machine->backdrop);
	memset(behind, 0xFF, sizeof(behind));
	if (mode == 5) {
		if (decoField(1, y)) {
			numbers(1, behind, true, 0);
		}
		if (decoBoth(1, y, NULL)) {
			numbers(2, behind, false, 32);
		}
	} else if (mode == 4) {
		if (decoBoth(1, y, NULL)) {
			numbers(2, behind, true, 0);
		}
		if (decoField(1, y)) {
			numbers(1, behind, false, 32);
		}
	} else {
		bool const swapped = mode >= 1 && mode <= 3;
		if (decoField(3, y)) {
			numbers(3, behind, true, 0);
		}
		if (decoField(swapped ? 1 : 2, y)) {
			numbers(swapped ? 1 : 2, behind, false, 8);
		}
		if (mode == 3) {
			shade = decoField(2, y);  // (it lies over the rest half seen through, or as a shadow)
		} else if (decoField(swapped ? 2 : 1, y)) {
			numbers(swapped ? 2 : 1, behind, false, 32);
		}
	}

	// By a sprite's two upper bits: how far to the front it is among the playfields, and the two chips' among each other
	static const uint8_t oneField[3][4] = { { 64, 64, 16, 16 }, { 64, 16, 16, 16 }, { 64, 64, 16, 4 } };
	static const uint8_t twoField[2][4] = { { 64, 64, 16, 16 }, { 64, 64, 16, 4 } };
	static const uint8_t oneAmong[2][4] = { { 32, 32, 8, 2 }, { 32, 32, 8, 8 } }, twoAmong[4] = { 64, 16, 16, 4 };
	const uint8_t *const fieldOne = oneField[mode > 1 ? 2 : mode], *const fieldTwo = twoField[mode == 2], *const amongOne = oneAmong[mode != 0];
	const uint16_t *const ones = decoSpriteLine(0, y), *const twos = decoSpriteLine(1, y);
	unsigned levels[32];
	for (unsigned i = 0; i < 32; i++) {
		levels[i] = decoAceLevel(board.ace, i);
	}
	for (unsigned x = 0; x < WIDE; x++) {
		unsigned const one = ones[x], two = twos[x], placeOne = fieldOne[one >> 13 & 3], placeTwo = fieldTwo[two >> 13 & 3];
		bool const oneThere = one && placeOne > deco.level[x];
		bool const twoThere = two && placeTwo > deco.level[x] && (!oneThere || twoAmong[two >> 13 & 3] > amongOne[one >> 13 & 3]);
		if (oneThere) {
			out[x] = deco.hues[plain | decoHue((uint16_t) one, hw.machine->spriteColors[0], 31, 4)];
		} else if (behind[x] != NONE) {
			out[x] = deco.hues[twoThere ? plain | behind[x] : behind[x]];
		}
		if (twoThere) {
			unsigned const upper = two >> 11 & 1;  // the highest bit of its color
			unsigned const seen = !(two & 0x1000) ? two & DECO_FIRST_BIT ? levels[0x12 + upper] : levels[two >> DECO_COLOR & 15]
				: !(two & DECO_FIRST_BIT) ? levels[0x10 + upper] : two & 8 ? 255 : levels[0x14 + ((two - 1) & 7)];
			uint32_t const hue = deco.hues[plain | decoHue((uint16_t) two, hw.machine->spriteColors[1], 15, 4)];
			out[x] = seen >= 255 ? hue : decoBlend(out[x], hue, seen);
		}
		if (shade && deco.dots[2][x] & DECO16_SOLID) {
			bool const lowOne = oneThere && placeOne <= 32, lowTwo = twoThere && placeTwo <= 32;
			bool const touched = (deco.level[x] == 8 && !oneThere && !twoThere) || (lowOne && !twoThere) || (lowTwo && !oneThere) || (lowOne && lowTwo);
			bool const lights = (two & 0x9000) == 0x9000 && !(twoAmong[two >> 13 & 3] <= amongOne[one >> 13 & 3] && lowOne);
			if (touched && !lights) {
				uint32_t const hue = deco.hues[(oneThere || twoThere ? plain : 0) | (deco.dots[2][x] & (DECO_HUES - 1))];
				out[x] = (board.ace[0x1F] & 0xFFFF) == SHADOWS ? decoBlend(out[x], hue ^ 0xFFFFFF, levels[0x1F]) >> 1 & 0x7F7F7F : decoBlend(out[x], hue, levels[0x1F]);
			}
		}
	}
	decoOver(0, y, out, 0);
}

// --- The boards ---

static uint32_t bank70(unsigned bits) {
	return (bits & 0x70) << 8;
}

static uint32_t bank30(unsigned bits) {
	return (bits & 0x30) << 8;
}

static uint32_t bankF0(unsigned bits) {
	return (bits & 0xF0) << 8;
}

static uint32_t bankCninja(unsigned bits) {
	return bits & 0xF0 ? 0 : 0x1000;
}

static uint32_t bankMutantf(unsigned bits) {
	return (bits & 0x20) << 9;
}

static uint32_t bankBoogwing(unsigned bits) {
	return ((bits & 0x70) << 8) + ((bits & 15) == 10 ? 0x800 : 0);
}

#define BOTH(from, to, part) { from, to, part, part }
#define READS(from, to, part) { from, to, part, NOTHING }
#define WRITES(from, to, part) { from, to, NOTHING, part }
#define THE_END { 0, 0, NOTHING, NOTHING }
#define LINES(from, to, n) BOTH(from, (from) + 0x7FF, ROWS + (n)), BOTH((from) + 0x800, to, RAM)  // with more RAM than the chip looks at

// cninja, edrandy and robocop2 have the playfields at the same addresses
#define CNINJA_PLAYFIELDS \
	WRITES(0x140000, 0x14000F, CONTROLS), BOTH(0x144000, 0x144FFF, MAPS), BOTH(0x146000, 0x146FFF, MAPS + 1), BOTH(0x14C000, 0x14C7FF, ROWS), \
	BOTH(0x14E000, 0x14E7FF, ROWS + 1), WRITES(0x150000, 0x15000F, CONTROLS + 1), BOTH(0x154000, 0x154FFF, MAPS + 2), \
	BOTH(0x156000, 0x156FFF, MAPS + 3), BOTH(0x15C000, 0x15C7FF, ROWS + 2), BOTH(0x15E000, 0x15E7FF, ROWS + 3)

static const struct Where cninjaPlaces[] = {
	CNINJA_PLAYFIELDS, BOTH(0x184000, 0x187FFF, RAM), BOTH(0x190000, 0x190007, RASTER), BOTH(0x19C000, 0x19DFFF, COLORS),
	BOTH(0x1A4000, 0x1A47FF, SPRITES), WRITES(0x1B4000, 0x1B4001, SHOW), BOTH(0x1BC000, 0x1BFFFF, GUARD), THE_END };
static const struct Where cninjablPlaces[] = {
	BOTH(0x138000, 0x1387FF, SPRITES), CNINJA_PLAYFIELDS, READS(0x17FF22, 0x17FF23, PORTS + SWITCHES), READS(0x17FF28, 0x17FF29, PORTS + SYSTEM),
	WRITES(0x17FF2A, 0x17FF2B, LATCH), READS(0x17FF2C, 0x17FF2D, PORTS + INPUTS), BOTH(0x180000, 0x187FFF, RAM), BOTH(0x190000, 0x190007, RASTER),
	BOTH(0x19C000, 0x19DFFF, COLORS), WRITES(0x1B4000, 0x1B4001, SHOW), THE_END };
static const struct Where cninjabl2Places[] = {
	CNINJA_PLAYFIELDS, BOTH(0x180000, 0x18FFFF, RAM), BOTH(0x190000, 0x190007, RASTER), BOTH(0x19C000, 0x19DFFF, COLORS),
	BOTH(0x1A4000, 0x1A47FF, SPRITES), BOTH(0x1B4000, 0x1B4001, SHOW), BOTH(0x1BC000, 0x1BFFFF, GUARD), THE_END };
static const struct Where edrandyPlaces[] = {
	CNINJA_PLAYFIELDS, BOTH(0x188000, 0x189FFF, COLORS), BOTH(0x194000, 0x197FFF, RAM), BOTH(0x198000, 0x19BFFF, GUARD), BOTH(0x1A0000, 0x1A3FFF, GUARD),
	BOTH(0x1A4000, 0x1A4007, RASTER), WRITES(0x1AC000, 0x1AC001, SHOW), BOTH(0x1BC000, 0x1BC7FF, SPRITES), THE_END };
static const struct Where robocop2Places[] = {
	CNINJA_PLAYFIELDS, BOTH(0x180000, 0x1807FF, SPRITES), BOTH(0x18C000, 0x18FFFF, GUARD), WRITES(0x198000, 0x198001, SHOW),
	BOTH(0x1A8000, 0x1A9FFF, COLORS), BOTH(0x1B0000, 0x1B0007, RASTER), BOTH(0x1B8000, 0x1BBFFF, RAM), WRITES(0x1F0000, 0x1F0001, ORDERS),
	READS(0x1F8000, 0x1F8001, PORTS + MORE), THE_END };
static const struct Where mutantfPlaces[] = {
	BOTH(0x100000, 0x103FFF, RAM), BOTH(0x120000, 0x1207FF, SPRITES), BOTH(0x140000, 0x1407FF, SPRITES + 1), BOTH(0x160000, 0x161FFF, COLORS),
	WRITES(0x180000, 0x180001, ORDERS), BOTH(0x1A0000, 0x1A3FFF, GUARD), { 0x1C0000, 0x1C0001, ONES, SHOW }, WRITES(0x1E0000, 0x1E0001, SHOW + 1),
	WRITES(0x300000, 0x30000F, CONTROLS), BOTH(0x304000, 0x305FFF, MAPS), BOTH(0x306000, 0x307FFF, MAPS + 1), BOTH(0x308000, 0x3087FF, ROWS),
	BOTH(0x30A000, 0x30A7FF, ROWS + 1), WRITES(0x310000, 0x31000F, CONTROLS + 1), BOTH(0x314000, 0x315FFF, MAPS + 2), BOTH(0x316000, 0x317FFF, MAPS + 3),
	BOTH(0x318000, 0x3187FF, ROWS + 2), BOTH(0x31A000, 0x31A7FF, ROWS + 3), THE_END };
static const struct Where cbusterPlaces[] = {
	BOTH(0x080000, 0x083FFF, RAM), BOTH(0x0A0000, 0x0A1FFF, MAPS), BOTH(0x0A2000, 0x0A2FFF, MAPS + 1), BOTH(0x0A4000, 0x0A47FF, ROWS),
	BOTH(0x0A6000, 0x0A67FF, ROWS + 1), BOTH(0x0A8000, 0x0A8FFF, MAPS + 2), BOTH(0x0AA000, 0x0AAFFF, MAPS + 3), BOTH(0x0AC000, 0x0AC7FF, ROWS + 2),
	BOTH(0x0AE000, 0x0AE7FF, ROWS + 3), BOTH(0x0B0000, 0x0B07FF, SPRITES), WRITES(0x0B5000, 0x0B500F, CONTROLS), WRITES(0x0B6000, 0x0B600F, CONTROLS + 1),
	BOTH(0x0B8000, 0x0B8FFF, COLORS), BOTH(0x0B9000, 0x0B9FFF, COLORS + 1), { 0x0BC000, 0x0BC001, PORTS + INPUTS, SHOW },
	{ 0x0BC002, 0x0BC003, PORTS + SWITCHES, LATCH }, BOTH(0x0BC004, 0x0BC005, OWN), { 0x0BC006, 0x0BC007, PORTS + SYSTEM, LET_GO }, THE_END };
static const struct Where darksealPlaces[] = {
	BOTH(0x100000, 0x103FFF, RAM), BOTH(0x120000, 0x1207FF, SPRITES), BOTH(0x140000, 0x140FFF, COLORS), BOTH(0x141000, 0x141FFF, COLORS + 1),
	READS(0x180000, 0x180001, PORTS + SWITCHES), READS(0x180002, 0x180003, PORTS + INPUTS), READS(0x180004, 0x180005, PORTS + SYSTEM),
	WRITES(0x180006, 0x180007, SHOW), WRITES(0x180008, 0x180009, LATCH), WRITES(0x18000A, 0x18000B, LET_GO), BOTH(0x200000, 0x201FFF, MAPS + 2),
	BOTH(0x202000, 0x203FFF, MAPS + 3), WRITES(0x240000, 0x24000F, CONTROLS + 1), LINES(0x220000, 0x220FFF, 0), LINES(0x222000, 0x222FFF, 2),
	BOTH(0x260000, 0x261FFF, MAPS), BOTH(0x262000, 0x263FFF, MAPS + 1), WRITES(0x2A0000, 0x2A000F, CONTROLS), THE_END };
static const struct Where dietgoPlaces[] = {
	WRITES(0x200000, 0x20000F, CONTROLS), BOTH(0x210000, 0x211FFF, MAPS), BOTH(0x212000, 0x213FFF, MAPS + 1), BOTH(0x220000, 0x2207FF, ROWS),
	BOTH(0x222000, 0x2227FF, ROWS + 1), BOTH(0x280000, 0x2807FF, SPRITES), BOTH(0x300000, 0x300BFF, COLORS), BOTH(0x340000, 0x343FFF, GUARD),
	BOTH(0x380000, 0x38FFFF, RAM), THE_END };
static const struct Where funkyjetPlaces[] = {
	BOTH(0x120000, 0x1207FF, COLORS), BOTH(0x140000, 0x143FFF, RAM), BOTH(0x160000, 0x1607FF, SPRITES), BOTH(0x180000, 0x183FFF, GUARD),
	WRITES(0x300000, 0x30000F, CONTROLS), BOTH(0x320000, 0x321FFF, MAPS), BOTH(0x322000, 0x323FFF, MAPS + 1), LINES(0x340000, 0x340BFF, 0),
	LINES(0x342000, 0x342BFF, 1), THE_END };
#define SUPBTIME_PLAYFIELDS \
	BOTH(0x140000, 0x1407FF, COLORS), READS(0x180000, 0x180001, PORTS + INPUTS), READS(0x180002, 0x180003, PORTS + SWITCHES), \
	READS(0x180008, 0x180009, PORTS + SYSTEM), READS(0x18000A, 0x18000B, LET_GO), BOTH(0x300000, 0x30000F, CONTROLS), BOTH(0x320000, 0x321FFF, MAPS), \
	BOTH(0x322000, 0x323FFF, MAPS + 1), BOTH(0x340000, 0x3407FF, ROWS), BOTH(0x342000, 0x3427FF, ROWS + 1)
static const struct Where supbtimePlaces[] = {
	BOTH(0x100000, 0x103FFF, RAM), BOTH(0x120000, 0x1207FF, SPRITES), WRITES(0x1A0000, 0x1A0001, LATCH), SUPBTIME_PLAYFIELDS, THE_END };
static const struct Where chinatwnPlaces[] = {
	WRITES(0x100000, 0x100001, LATCH), BOTH(0x120000, 0x1207FF, SPRITES), BOTH(0x1A0000, 0x1A3FFF, RAM), SUPBTIME_PLAYFIELDS, THE_END };
static const struct Where tumblepPlaces[] = {
	WRITES(0x100000, 0x100001, LATCH), BOTH(0x120000, 0x123FFF, RAM), BOTH(0x1A0000, 0x1A07FF, SPRITES), SUPBTIME_PLAYFIELDS, THE_END };
static const struct Where vaportraPlaces[] = {
	{ 0x100000, 0x100001, PORTS + INPUTS, ORDERS }, { 0x100002, 0x100003, PORTS + SYSTEM, ORDERS + 1 }, READS(0x100004, 0x100005, PORTS + SWITCHES),
	WRITES(0x100006, 0x100007, LATCH), BOTH(0x200000, 0x201FFF, MAPS + 2), BOTH(0x202000, 0x203FFF, MAPS + 3), WRITES(0x240000, 0x24000F, CONTROLS + 1),
	BOTH(0x280000, 0x281FFF, MAPS), BOTH(0x282000, 0x283FFF, MAPS + 1), WRITES(0x2C0000, 0x2C000F, CONTROLS), BOTH(0x300000, 0x3009FF, COLORS),
	BOTH(0x304000, 0x3049FF, COLORS + 1), BOTH(0x308000, 0x308001, LET_GO), WRITES(0x30C000, 0x30C001, SHOW), BOTH(0x318000, 0x3187FF, SPRITES),
	BOTH(0xFF8000, 0xFF87FF, SPRITES), BOTH(0xFFC000, 0xFFFFFF, RAM), THE_END };
static const struct Where pktgaldxPlaces[] = {
	BOTH(0x100000, 0x100FFF, MAPS), BOTH(0x102000, 0x102FFF, MAPS + 1), BOTH(0x110000, 0x1107FF, ROWS), BOTH(0x112000, 0x1127FF, ROWS + 1),
	BOTH(0x120000, 0x1207FF, SPRITES), BOTH(0x130000, 0x130FFF, COLORS), BOTH(0x140000, 0x14000F, OKI), BOTH(0x150000, 0x15000F, OKI + 1),
	WRITES(0x161800, 0x16180F, CONTROLS), WRITES(0x164800, 0x164801, OKI_FROM + 1), WRITES(0x166800, 0x166801, LET_GO), BOTH(0x167800, 0x167FFF, GUARD),
	BOTH(0x170000, 0x17FFFF, RAM), THE_END };
static const struct Where pktgaldxbPlaces[] = {  // (the list first, where lineTiles looks for it)
	BOTH(0x120000, 0x123FFF, RAM), BOTH(0x100000, 0x100FFF, RAM), BOTH(0x102000, 0x102FFF, RAM), BOTH(0x130000, 0x130FFF, RAM),
	BOTH(0x140000, 0x14000F, OKI), BOTH(0x150000, 0x15000F, OKI + 1), WRITES(0x164800, 0x164801, OKI_FROM + 1), READS(0x16500A, 0x16500B, ONES),
	WRITES(0x166800, 0x166801, LET_GO), READS(0x167842, 0x167843, PORTS + INPUTS), READS(0x167C4C, 0x167C4D, PORTS + SWITCHES),
	READS(0x167D10, 0x167D11, ONES), READS(0x167D1A, 0x167D1B, ONES), READS(0x167DB2, 0x167DB3, PORTS + SYSTEM), BOTH(0x170000, 0x17FFFF, RAM),
	BOTH(0x300000, 0x30000F, RAM), BOTH(0x330000, 0x330BFF, COLORS), THE_END };
static const struct Where dblewingPlaces[] = {
	BOTH(0x100000, 0x100FFF, MAPS), BOTH(0x102000, 0x102FFF, MAPS + 1), LINES(0x104000, 0x104FFF, 0), LINES(0x106000, 0x106FFF, 1),
	BOTH(0x280000, 0x283FFF, GUARD), BOTH(0x284000, 0x284001, ORDERS), BOTH(0x288000, 0x288001, ORDERS + 1), BOTH(0x28C000, 0x28C00F, CONTROLS),
	BOTH(0x300000, 0x3007FF, SPRITES), BOTH(0x320000, 0x3207FF, COLORS), BOTH(0xFF0000, 0xFF3FFF, RAM), BOTH(0xFF4000, 0xFF7FFF, SAME_RAM),
	BOTH(0xFF8000, 0xFFBFFF, SAME_RAM), BOTH(0xFFC000, 0xFFFFFF, SAME_RAM), THE_END };
static const struct Where sshanghaPlaces[] = {
	BOTH(0x100000, 0x10000F, OWN), BOTH(0x200000, 0x201FFF, MAPS), BOTH(0x202000, 0x203FFF, MAPS + 1), BOTH(0x204000, 0x2047FF, ROWS),
	BOTH(0x206000, 0x2067FF, ROWS + 1), BOTH(0x206800, 0x207FFF, RAM), WRITES(0x300000, 0x30000F, CONTROLS), WRITES(0x320000, 0x320001, ORDERS),
	BOTH(0x340000, 0x3407FF, SPRITES + 1), BOTH(0x340800, 0x340FFF, SPRITES + 1), READS(0x350000, 0x350001, ONES), BOTH(0x360000, 0x3607FF, SPRITES),
	BOTH(0x360800, 0x360FFF, SPRITES), READS(0x370000, 0x370001, ONES), BOTH(0x380000, 0x380FFF, COLORS), BOTH(0x381000, 0x383FFF, RAM),
	BOTH(0x3E0000, 0x3E3FFF, GUARD), BOTH(0x3EC000, 0x3F3FFF, RAM), BOTH(0x3F4000, 0x3F7FFF, GUARD), THE_END };
static const struct Where sshanghabPlaces[] = {
	READS(0x084000, 0x0847FF, OWN), BOTH(0x101000, 0x10100F, OWN), BOTH(0x200000, 0x201FFF, MAPS), BOTH(0x202000, 0x203FFF, MAPS + 1),
	BOTH(0x204000, 0x2047FF, ROWS), BOTH(0x206000, 0x2067FF, ROWS + 1), BOTH(0x206800, 0x207FFF, RAM), WRITES(0x300000, 0x30000F, CONTROLS),
	WRITES(0x320000, 0x320001, ORDERS), BOTH(0x340000, 0x340FFF, RAM), BOTH(0x380000, 0x380FFF, COLORS), BOTH(0x381000, 0x383FFF, RAM),
	BOTH(0x3C0000, 0x3C07FF, SPRITES), BOTH(0x3C0800, 0x3C0FFF, SPRITES + 1), BOTH(0xFEC000, 0xFF3FFF, RAM), BOTH(0xFF4000, 0xFF47FF, RAM), THE_END };
static const struct Where miragePlaces[] = {
	BOTH(0x100000, 0x101FFF, MAPS), BOTH(0x102000, 0x103FFF, MAPS + 1), LINES(0x110000, 0x110BFF, 0), LINES(0x112000, 0x112BFF, 1),
	BOTH(0x120000, 0x1207FF, SPRITES), BOTH(0x130000, 0x1307FF, COLORS), BOTH(0x140000, 0x14000F, OKI + EFFECTS), BOTH(0x150000, 0x15000F, OKI + MUSIC),
	WRITES(0x168000, 0x16800F, CONTROLS), WRITES(0x16C000, 0x16C005, OWN), READS(0x16C006, 0x16C007, OWN), READS(0x16E002, 0x16E003, PORTS + SYSTEM),
	BOTH(0x170000, 0x173FFF, RAM), THE_END };
static const struct Where dreambalPlaces[] = {
	BOTH(0x100000, 0x100FFF, MAPS), BOTH(0x101000, 0x101FFF, RAM), BOTH(0x102000, 0x102FFF, MAPS + 1), BOTH(0x103000, 0x103FFF, RAM),
	BOTH(0x120000, 0x123FFF, RAM), BOTH(0x140000, 0x1403FF, COLORS), WRITES(0x161000, 0x16100F, CONTROLS), BOTH(0x160000, 0x163FFF, GUARD),
	WRITES(0x165000, 0x165001, OWN), BOTH(0x180000, 0x180001, OKI), THE_END };

// The last boards, with 6 planes to a sprite's dot or two chips for them
#define ROHGA_PLACES(colorsEnd) \
	WRITES(0x200000, 0x20000F, CONTROLS), WRITES(0x240000, 0x24000F, CONTROLS + 1), BOTH(0x280000, 0x283FFF, GUARD), \
	WRITES(0x31000A, 0x31000B, SHOW_COLORS), WRITES(0x322000, 0x322001, ORDERS), BOTH(0x321100, 0x321101, LET_GO), BOTH(0x3C0000, 0x3C1FFF, MAPS), \
	BOTH(0x3C2000, 0x3C2FFF, MAPS + 1), BOTH(0x3C4000, 0x3C4FFF, MAPS + 2), BOTH(0x3C6000, 0x3C6FFF, MAPS + 3), LINES(0x3C8000, 0x3C9FFF, 0), \
	LINES(0x3CA000, 0x3CAFFF, 1), BOTH(0x3CB000, 0x3CB7FF, ROWS + 1), BOTH(0x3CB800, 0x3CBFFF, SAME_RAM), \
	LINES(0x3CC000, 0x3CCFFF, 2), BOTH(0x3CD000, 0x3CD7FF, ROWS + 2), BOTH(0x3CD800, 0x3CDFFF, SAME_RAM), \
	LINES(0x3CE000, 0x3CEFFF, 3), BOTH(0x3CF000, 0x3CF7FF, ROWS + 3), BOTH(0x3CF800, 0x3CFFFF, SAME_RAM), \
	BOTH(0x3D0000, 0x3D07FF, SPRITES), BOTH(0x3E0000, colorsEnd, COLORS), BOTH(0x3F0000, 0x3F3FFF, RAM)
static const struct Where rohgaPlaces[] = {
	READS(0x2C0000, 0x2C0001, PORTS + MORE), WRITES(0x300000, 0x300001, SHOW), ROHGA_PLACES(0x3E1FFF), THE_END };
static const struct Where schmeisrPlaces[] = {
	READS(0x2C0000, 0x2C0001, PORTS + MORE), { 0x300000, 0x300001, PORTS + MORE, SHOW }, READS(0x310002, 0x310003, PORTS + SYSTEM), ROHGA_PLACES(0x3E1FFF),
	BOTH(0x3E2000, 0x3E3FFF, COLORS), BOTH(0xFF0000, 0xFF7FFF, RAM), THE_END };
static const struct Where wizdfirePlaces[] = {
	BOTH(0x200000, 0x200FFF, MAPS), BOTH(0x202000, 0x202FFF, MAPS + 1), BOTH(0x208000, 0x208FFF, MAPS + 2), BOTH(0x20A000, 0x20AFFF, MAPS + 3),
	BOTH(0x20C000, 0x20C7FF, ROWS + 2), BOTH(0x20E000, 0x20E7FF, ROWS + 3), WRITES(0x300000, 0x30000F, CONTROLS), WRITES(0x310000, 0x31000F, CONTROLS + 1),
	WRITES(0x320000, 0x320001, ORDERS), WRITES(0x320004, 0x320005, LET_GO), BOTH(0x340000, 0x3407FF, SPRITES), WRITES(0x350000, 0x350001, SHOW),
	BOTH(0x360000, 0x3607FF, SPRITES + 1), WRITES(0x370000, 0x370001, SHOW + 1), BOTH(0x380000, 0x381FFF, COLORS), WRITES(0x390008, 0x390009, SHOW_COLORS),
	BOTH(0xFDC000, 0xFE3FFF, RAM), BOTH(0xFE4000, 0xFE7FFF, GUARD), BOTH(0xFE8000, 0xFFFFFF, RAM), THE_END };
static const struct Where nitrobalPlaces[] = {
	BOTH(0x200000, 0x200FFF, MAPS), BOTH(0x201000, 0x201FFF, MAPS), BOTH(0x202000, 0x2027FF, MAPS + 1), BOTH(0x202800, 0x202FFF, MAPS + 1),
	BOTH(0x208000, 0x2087FF, MAPS + 2), BOTH(0x208800, 0x208FFF, MAPS + 2), BOTH(0x20A000, 0x20A7FF, MAPS + 3), BOTH(0x20A800, 0x20AFFF, MAPS + 3),
	BOTH(0x204000, 0x2047FF, ROWS), BOTH(0x206000, 0x2067FF, ROWS + 1), BOTH(0x20C000, 0x20C7FF, ROWS + 2), BOTH(0x20E000, 0x20E7FF, ROWS + 3),
	WRITES(0x300000, 0x30000F, CONTROLS), WRITES(0x310000, 0x31000F, CONTROLS + 1), { 0x320000, 0x320001, PORTS + MORE, ORDERS },
	WRITES(0x320004, 0x320005, LET_GO), BOTH(0x340000, 0x3407FF, SPRITES), WRITES(0x350000, 0x350001, SHOW), BOTH(0x360000, 0x3607FF, SPRITES + 1),
	WRITES(0x370000, 0x370001, SHOW + 1), BOTH(0x380000, 0x381FFF, COLORS), WRITES(0x390008, 0x390009, SHOW_COLORS), BOTH(0xFEC000, 0xFF3FFF, RAM),
	BOTH(0xFF4000, 0xFF7FFF, GUARD), BOTH(0xFF8000, 0xFFFFFF, RAM), THE_END };
static const struct Where dassaultPlaces[] = {
	BOTH(0x100000, 0x103FFF, COLORS), WRITES(0x140004, 0x140005, LET_GO), WRITES(0x180000, 0x180001, LATCH), READS(0x1C0000, 0x1C0001, PORTS + INPUTS),
	READS(0x1C0002, 0x1C0003, PORTS + MORE), READS(0x1C0004, 0x1C0005, PORTS + SWITCHES), READS(0x1C0006, 0x1C0007, PORTS + MORE + 1),
	READS(0x1C0008, 0x1C0009, PORTS + SYSTEM), { 0x1C000A, 0x1C000B, ONES, ORDERS }, { 0x1C000C, 0x1C000D, ONES, SHOW + 1 }, READS(0x1C000E, 0x1C000F, ONES),
	BOTH(0x200000, 0x201FFF, MAPS), BOTH(0x202000, 0x203FFF, MAPS + 1), WRITES(0x212000, 0x212FFF, ROWS + 1), WRITES(0x220000, 0x22000F, CONTROLS),
	BOTH(0x240000, 0x240FFF, MAPS + 2), BOTH(0x242000, 0x242FFF, MAPS + 3), WRITES(0x252000, 0x252FFF, ROWS + 3), WRITES(0x260000, 0x26000F, CONTROLS + 1),
	BOTH(0x3F8000, 0x3FBFFF, RAM), BOTH(0x3FC000, 0x3FCFFF, SPRITES + 1), BOTH(0x3FE000, 0x3FEFFF, MAILBOX), THE_END };
static const struct Where boogwingPlaces[] = {
	BOTH(0x200000, 0x20FFFF, RAM), WRITES(0x220000, 0x220001, ORDERS), WRITES(0x240000, 0x240001, SHOW), BOTH(0x242000, 0x2427FF, SPRITES),
	WRITES(0x244000, 0x244001, SHOW + 1), BOTH(0x246000, 0x2467FF, SPRITES + 1), BOTH(0x24E000, 0x24EFFF, GUARD), WRITES(0x260000, 0x26000F, CONTROLS),
	BOTH(0x264000, 0x265FFF, MAPS), BOTH(0x266000, 0x267FFF, MAPS + 1), LINES(0x268000, 0x268FFF, 0), LINES(0x26A000, 0x26AFFF, 1),
	WRITES(0x270000, 0x27000F, CONTROLS + 1), BOTH(0x274000, 0x275FFF, MAPS + 2), BOTH(0x276000, 0x277FFF, MAPS + 3), LINES(0x278000, 0x278FFF, 2),
	LINES(0x27A000, 0x27AFFF, 3), WRITES(0x282008, 0x282009, SHOW_COLORS), BOTH(0x284000, 0x285FFF, COLORS), BOTH(0x3C0000, 0x3C004F, FADER), THE_END };

// The sound half's crystal is 32.22 MHz nearly everywhere. Its HuC6280 gets a quarter of that, and MAME has it run at that speed on some boards
// where the chip can but divide it by 3.
enum { SOUND_XTAL = 32220000, OPN_CLOCK = SOUND_XTAL / 8, OPM_CLOCK = SOUND_XTAL / 9, OKI_CLOCK = SOUND_XTAL / 32, HUC_BY_3 = SOUND_XTAL / 12 };
static const struct Sound cninjaSound = { .kind = HUC, .hertz = SOUND_XTAL / 8, .opn = OPN_CLOCK, .opm = OPM_CLOCK, .oki = { OKI_CLOCK, 2 * OKI_CLOCK },
	.opnGain = 0.60, .opmGain = 0.45, .okiGain = { 0.75, 0.60 }, .pins = { 0, 1 } };
static const struct Sound mutantfSound = { .kind = HUC, .hertz = SOUND_XTAL / 8, .opm = OPM_CLOCK, .oki = { OKI_CLOCK, 2 * OKI_CLOCK },
	.opmGain = 0.45, .okiGain = { 0.75, 0.60 }, .pins = { 0, 1 } };
static const struct Sound copySound = { .kind = Z80_COPY, .hertz = 3579545, .opm = OPM_CLOCK, .oki = { OKI_CLOCK }, .opmGain = 0.45, .okiGain = { 0.75 } };
static const struct Sound bankedSound = { .kind = Z80_BANKED, .hertz = 3579545, .oki = { OKI_CLOCK }, .okiGain = { 1.0 }, .okiLow = true };
static const struct Sound cbusterSound = { .kind = HUC, .hertz = 3000000, .mameHertz = 6000000, .mameSlow = 2, .opn = OPN_CLOCK, .opm = OPM_CLOCK,
	.oki = { OKI_CLOCK, 2 * OKI_CLOCK }, .opnGain = 0.60, .opmGain = 0.45, .okiGain = { 0.75, 0.60 } };
static const struct Sound darksealSound = { .kind = HUC, .hertz = SOUND_XTAL / 8, .mameHertz = SOUND_XTAL / 4, .mameSlow = 2, .opn = OPN_CLOCK, .opm = OPM_CLOCK,
	.oki = { OKI_CLOCK, 2 * OKI_CLOCK }, .opnGain = 0.45, .opmGain = 0.55, .okiGain = { 1.0, 0.60 } };
static const struct Sound vaportraSound = { .kind = HUC, .hertz = 3000000, .mameHertz = 6000000, .mameSlow = 2, .opn = OPN_CLOCK, .opm = OPM_CLOCK,
	.oki = { OKI_CLOCK, 2 * OKI_CLOCK }, .opnGain = 0.60, .opmGain = 0.60, .okiGain = { 0.75, 0.60 } };
static const struct Sound dietgoSound = { .kind = HUC, .hertz = HUC_BY_3, .opm = OPM_CLOCK, .oki = { OKI_CLOCK }, .opmGain = 0.45, .okiGain = { 0.60 } };
static const struct Sound funkyjetSound = { .kind = HUC, .hertz = HUC_BY_3, .mameHertz = SOUND_XTAL / 4, .opm = OPM_CLOCK, .oki = { 1000000 },
	.opmGain = 0.45, .okiGain = { 0.50 }, .stereo = true };
static const struct Sound supbtimeSound = { .kind = HUC, .hertz = HUC_BY_3, .mameHertz = SOUND_XTAL / 4, .opm = OPM_CLOCK, .oki = { OKI_CLOCK },
	.opmGain = 0.25, .okiGain = { 0.50 } };
static const struct Sound tumblepSound = { .kind = HUC, .hertz = HUC_BY_3, .mameHertz = SOUND_XTAL / 4, .opm = OPM_CLOCK, .oki = { 21477272 / 20 },
	.opmGain = 0.25, .okiGain = { 0.50 } };
static const struct Sound pktgaldxSound = { .kind = OWN_OKIS, .oki = { OKI_CLOCK, 2 * OKI_CLOCK }, .okiGain = { 0.75, 0.60 } };
static const struct Sound rohgaSound = { .kind = HUC, .hertz = HUC_BY_3, .opm = OPM_CLOCK, .oki = { OKI_CLOCK, 2 * OKI_CLOCK }, .opmGain = 0.36,
	.okiGain = { 0.46, 0.18 }, .stereo = true, .pins = { 1, 2 } };
static const struct Sound dassaultSound = { .kind = HUC, .hertz = SOUND_XTAL / 8, .opn = OPN_CLOCK, .opm = OPM_CLOCK, .oki = { OKI_CLOCK, 2 * OKI_CLOCK },
	.opnGain = 0.40, .opmGain = 0.45, .okiGain = { 0.50, 0.25 }, .stereo = true, .pins = { 0, 1 } };
static const struct Sound boogwingSound = { .kind = HUC, .hertz = HUC_BY_3, .mameHertz = SOUND_XTAL / 4, .opm = OPM_CLOCK, .oki = { OKI_CLOCK, 2 * OKI_CLOCK },
	.opmGain = 0.32, .okiGain = { 0.56, 0.12 }, .stereo = true, .pins = { 1, 2 } };
static const struct Sound dblewingSound = { .kind = Z80_LATCH, .hertz = OPM_CLOCK, .opm = OPM_CLOCK, .oki = { 1000000 }, .opmGain = 1.0, .okiGain = { 1.0 } };
static const struct Sound sshanghaSound = { .kind = Z80_SHARED, .hertz = 4000000, .opn = 4000000, .oki = { 2000000 }, .opnGain = 0.33, .okiGain = { 0.27 },
	.okiLow = true };
static const struct Sound mirageSound = { .kind = OWN_OKIS, .oki = { 1000000, 2000000 }, .okiGain = { 0.70, 0.30 } };
static const struct Sound dreambalSound = { .kind = OWN_OKIS, .oki = { 9830400 / 8 }, .okiGain = { 1.0 } };

static const struct Deco102Turns dietgoTurns = { 0xE9BA, 0x01, 0x19 }, pktgaldxTurns = { 0x42BA, 0x00, 0x00 }, dblewingTurns = { 0x399D, 0x25, 0x3D },
	boogwingTurns = { 0x42BA, 0x00, 0x18 };

// What is done to some memories before they are used. (The programs are still as the 68000 has them, the upper byte first.)

static void bitsSwap(const char* tag, unsigned start, unsigned step, unsigned a, unsigned b) {  // two of the data lines cross
	struct ArcMemory* const m = arcMemory(tag);
	for (size_t i = start; m && i < m->size; i += step) {
		uint8_t const d = m->data[i];
		m->data[i] = (uint8_t) ((d & ~(1u << a | 1u << b)) | (unsigned) (d >> a & 1) << b | (unsigned) (d >> b & 1) << a);
	}
}

static void copy(const char* tag, size_t at, const char* other, size_t from, size_t size) {
	struct ArcMemory *const m = arcMemory(tag), *const o = arcMemory(other);
	if (m && o && at + size <= m->size && from + size <= o->size) {
		memmove(m->data + at, o->data + from, size);
	}
}

static void prepareCbuster(void) {
	bitsSwap("maincpu", 0, 2, 4, 5);
	bitsSwap("maincpu", 0, 2, 5, 7);
	bitsSwap("maincpu", 1, 2, 1, 6);
	bitsSwap("maincpu", 1, 2, 1, 3);
}

static void prepareDarkseal(void) {
	bitsSwap("maincpu", 0, 1, 1, 6);
}

static void prepareVaportra(void) {
	bitsSwap("maincpu", 0, 1, 0, 7);
}

static void prepareMutantf(void) {  // some of the characters are among the first tiles
	copy("chars", 0x50000, "chars", 0x10000, 0x10000);
	copy("chars", 0x10000, "tiles1", 0, 0x40000);
	copy("chars", 0x60000, "tiles1", 0x40000, 0x40000);
}

static void prepareSchmeisr(void) {
	copy("chars", 0, "tiles1", 0, 0x20000);
	copy("chars", 0x20000, "tiles1", 0x80000, 0x20000);
}

static void prepareDassault(void) {  // the characters are the second playfield's too
	copy("tiles1", 0x90000, "tiles1", 0x80000, 0x80000);
	copy("tiles1", 0x80000, "chars", 0, 0x10000);
	copy("tiles1", 0x110000, "chars", 0x10000, 0x10000);
}

static void afterBoogwing(void) {  // a fifth plane, from chips of its own
	copy("tiles2", 0x200000, "tiles2_hi", 0, 0x100000);
}

#define PORTS_PLAIN .ports = { "INPUTS", "SYSTEM", "DSW" }, .vblank = 8
#define NARROW_BOARD .hertz = 12000000, .width = NARROW
#define WIDE_BOARD .hertz = 14000000, .width = WIDE
// cninja's kind: the raster chip, and tiles of 16 by 16 dots in two memories
#define RASTER_CHIP .lineLater = true, .levels = { 5, 3, 4 }, .kept = true, .colors = PAIRS, .buffered = true
#define CNINJA_TILES .tiles = { { "chars", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, [SPRITE_TILES] = { "sprites1", LARGE } }, .sprites = ONE_LIST, .spriteColors = { 768 }
#define CNINJA_FIELDS(bank, bank1) \
	.fields = { { 0, 1, 0, 0, 0, NULL, { 0, 0 } }, { 0, 1, 0x100, 0x100, 0, bank1, { 0, 0 } }, { 0, 2, 0, 0x200, 0, bank, { 0, 0 } }, { 0, 2, 0x300, 0x500, 0, bank, { 0, 0 } } }
// The boards with one chip for playfields and one for sprites
#define ONE_CHIP(colors, flags, ...) \
	.tiles = { { "tiles", SMALL }, { "tiles", LARGE }, [SPRITE_TILES] = { "sprites", LARGE } }, .sprites = ONE_LIST, \
	.fields = { { 0, 1, colors, colors, flags, bank70, { __VA_ARGS__ } }, { 0, 1, (colors) + 0x100, (colors) + 0x100, flags, bank70, { __VA_ARGS__ } } }
#define SUPBTIME_BOARD .hertz = 21477272 / 2, .width = WIDE, .ports = { "INPUTS", "SYSTEM", "DSW" }, .vblank = 8, .levels = { ONE_BLANK }, .kept = true, \
	.colors = FOUR_BITS, .spriteColors = { 0 }, .spriteBits = 15, .backdrop = 768
#define TWO_SPRITE_CHIPS [SPRITE_TILES] = { "sprites1", LARGE }, { "sprites2", LARGE }
#define ROHGA_BOARD WIDE_BOARD, .refresh = 58, .blank = 529, .levels = { ONE_BLANK }, .kept = true, .colors = PAIRS, .colorsLater = true, .buffered = true, \
	.sound = &rohgaSound, .ports = { "INPUTS", "SYSTEM", "DSW", "DSW3" }, .vblank = 8

#define SCHMEISR_PICTURE .tiles = { { "chars", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, [SPRITE_TILES] = { "sprites1", LARGE } }, \
	.fields = { { 0, 1, 0, 0, IS_TALL, bank30, { 0, 0 } }, { 0, 1, 0x100, 0x100, 0, bank30, { 0, 0 } }, { 0, 2, 0, 0x200, 0, bank30, { 0, 0 } }, \
		{ 0, 2, 0x100, 0x300, 0, bank30, { 0, 0 } } }, \
	.sprites = ONE_LIST, .spriteColors = { 1024 }, .opposite = true, .backdrop = 768, .line = lineRohga, .guard = { true, false, DECO146_STRAIGHT, portRead }, \
	.prepare = prepareSchmeisr

static const struct Machine machines[] = {
	{ .name = "cninja", NARROW_BOARD, PORTS_PLAIN, RASTER_CHIP, CNINJA_TILES, CNINJA_FIELDS(bankCninja, NULL), .places = cninjaPlaces, .backdrop = 512,
		.line = lineCninja, .guard = { true, true, DECO146_STRAIGHT, portRead }, .sound = &cninjaSound },
	{ .name = "stoneage", NARROW_BOARD, PORTS_PLAIN, RASTER_CHIP, CNINJA_TILES, .places = cninjaPlaces, .backdrop = 512, .line = lineCninja, .sound = &copySound,
		.guard = { true, true, DECO146_STRAIGHT, portRead },
		.fields = { { 0, 1, 0, 0, 0, NULL, { 2, 2 } }, { 0, 1, 0x100, 0x100, 0, NULL, { -10, -10 } }, { 0, 2, 0, 0x200, 0, bankCninja, { 0, 0 } },
			{ 0, 2, 0x300, 0x500, MAME_STAYS, bankCninja, { -10, -10 } } } },
	{ .name = "cninjabl2", NARROW_BOARD, PORTS_PLAIN, RASTER_CHIP, CNINJA_TILES, .places = cninjabl2Places, .backdrop = 512, .line = lineCninja, .sound = &bankedSound,
		.guard = { true, true, DECO146_STRAIGHT, portRead }, .forced = 1,
		.fields = { { 0, 1, 0, 0, 0, NULL, { 2, 2 } }, { 0, 1, 0x100, 0x100, 0, NULL, { -10, -10 } }, { 0, 2, 0, 0x200, 0, bankCninja, { 0, 0 } },
			{ 0, 2, 0x300, 0x500, MAME_STAYS, bankCninja, { -10, -10 } } } },
	{ .name = "cninjabl", NARROW_BOARD, PORTS_PLAIN, RASTER_CHIP, CNINJA_TILES, CNINJA_FIELDS(bankCninja, NULL), .places = cninjablPlaces, .backdrop = 512,
		.line = lineCninja, .sound = &copySound, .forced = 2, .copyList = true },
	{ .name = "edrandy", NARROW_BOARD, PORTS_PLAIN, RASTER_CHIP,
		.guard = { false, false, DECO146_STRAIGHT, portRead }, .whole = true, CNINJA_TILES, CNINJA_FIELDS(bankCninja, NULL), .places = edrandyPlaces,
		.line = lineEdrandy, .sound = &cninjaSound },
	{ .name = "robocop2", WIDE_BOARD, .ports = { "INPUTS", "SYSTEM", "DSW", "DSW3" }, .vblank = 8, RASTER_CHIP, CNINJA_TILES, CNINJA_FIELDS(bank30, bank30),
		.places = robocop2Places, .backdrop = 0x200, .line = lineRobocop2, .guard = { false, true, DECO146_STRAIGHT, portRead }, .sound = &cninjaSound },
	{ .name = "mutantf", WIDE_BOARD, PORTS_PLAIN, .lineLater = true, .levels = { ONE_BLANK }, .colors = PAIRS, .buffered = true, .opposite = true,
		.guard = { false, false, DECO146_STRAIGHT, portRead }, .places = mutantfPlaces, .sprites = TWO_OTHERS, .spriteColors = { 0x100, 1792 }, .backdrop = 0x400,
		.tiles = { { "chars", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, TWO_SPRITE_CHIPS }, .line = lineMutantf, .sound = &mutantfSound,
		.fields = { { 0, 1, 0, 0, 0, bank30, { 0, 0 } }, { 0, 1, 0x300, 0x300, 0, bankMutantf, { 0, 0 } }, { 0, 2, 0x200, 0x200, 0, bank30, { 0, 0 } },
			{ 0, 2, 0x400, 0x400, 0, bank30, { 0, 0 } } },
		.crypts = { { "chars", DECO_56 }, { "tiles1", DECO_56 } }, .prepare = prepareMutantf },
	{ .name = "twocrude", NARROW_BOARD, .refresh = 58, .blank = 529, .ports = { "P1_P2", "COINS", "DSW" }, .vblank = 8, .levels = { 4 }, .kept = true,
		.places = cbusterPlaces, .tiles = { { "tiles1", DECO_SMALL_BYTES }, { "tiles1", DECO_LARGE_BYTES }, { "tiles2", DECO_LARGE_BYTES },
			[SPRITE_TILES] = { "sprites", DECO_LARGE_BYTES } },
		.fields = { { 0, 1, 0, 0, 0, bank70, { 0, 0 } }, { 0, 1, 0x200, 0x200, 0, bank70, { 0, 0 } }, { 0, 2, 0x300, 0x300, 0, bank70, { 0, 0 } },
			{ 0, 2, 0x400, 0x400, 0, bank70, { 0, 0 } } },
		.sprites = ONE_LIST, .colors = DIM_HALVES, .buffered = true, .turned = true, .line = lineCbuster, .sound = &cbusterSound, .prepare = prepareCbuster,
		.read = cbusterRead, .write = cbusterWrite },
	{ .name = "darkseal", NARROW_BOARD, .refresh = 58, .blank = 529, .ports = { "P1_P2", "SYSTEM", "DSW" }, .vblank = 8, .levels = { ONE_BLANK }, .kept = true,
		.places = darksealPlaces, .tiles = { { "chars", SMALL_BACK }, { "tiles1", LARGE_BACK }, { "tiles2", LARGE_BACK }, [SPRITE_TILES] = { "sprites", LARGE_BACK } },
		.fields = { { 0, 1, 0, 0x300, IS_TALL | FIRST_ROWS, NULL, { 0, 0 } }, { 0, 1, 0, 0x300, IS_TALL | FIRST_ROWS, NULL, { 0, 0 } },
			{ 0, 2, 0, 0x400, FIRST_ROWS, NULL, { 0, 0 } }, { 0, 2, 0, 0x400, FIRST_ROWS, NULL, { 0, 0 } } },
		.sprites = ONE_LIST, .spriteColors = { 256 }, .colors = HALVES, .buffered = true, .turned = true, .turner = 1, .line = lineDarkseal, .sound = &darksealSound,
		.prepare = prepareDarkseal },
	{ .name = "vaportra", NARROW_BOARD, .refresh = 58, .blank = 529, .ports = { "PLAYERS", "COINS", "DSW" }, .vblank = 8, .levels = { ONE_BLANK }, .kept = true,
		.places = vaportraPlaces, .tiles = { { "tiles1", SMALL_BACK }, { "tiles1", LARGE_BACK }, { "tiles2", SMALL_BACK }, { "tiles2", LARGE_BACK }, { "sprites", LARGE_BACK } },
		.fields = { { 0, 1, 0, 0, NO_ROWS, bank70, { 0, 0 } }, { 0, 1, 0x200, 0x200, NO_ROWS, bank70, { 0, 0 } },
			{ 2, 3, 0x300, 0x300, NO_ROWS, bank70, { 0, 0 } }, { 2, 3, 0x400, 0x400, NO_ROWS, bank70, { 0, 0 } } },
		.sprites = OLD_CHIP, .colors = HALVES, .buffered = true, .turned = true, .line = lineVaportra, .sound = &vaportraSound, .prepare = prepareVaportra },
	{ .name = "dietgo", WIDE_BOARD, .refresh = 58, .blank = 2500, PORTS_PLAIN, .levels = { ONE_BLANK }, .places = dietgoPlaces, ONE_CHIP(0, 0, 0, 0),
		.spriteColors = { 512 }, .spriteBits = 15, .colors = PAIRS, .backdrop = 256, .line = lineOver, .guard = { true, true, DECO146_WOVEN, portRead }, .sound = &dietgoSound,
		.crypts = { { "tiles", DECO_56 } }, .turns = &dietgoTurns },
	{ .name = "funkyjet", .hertz = 28322000 / 2, .width = WIDE, .refresh = 58, .blank = 529, PORTS_PLAIN, .levels = { ONE_BLANK }, .places = funkyjetPlaces,
		.tiles = { { "tiles", SMALL }, { "tiles", LARGE }, [SPRITE_TILES] = { "sprites", LARGE } }, .sprites = ONE_LIST,
		.fields = { { 0, 1, 0x100, 0x100, 0, NULL, { 1, 1 } }, { 0, 1, 0x200, 0x200, 0, NULL, { 1, 1 } } }, .colors = FOUR_BITS, .backdrop = 768,
		.spriteBits = 15, .line = lineOver, .guard = { false, false, DECO146_WOVEN, portRead }, .sound = &funkyjetSound, .crypts = { { "tiles", DECO_74 } } },
	{ .name = "supbtime", SUPBTIME_BOARD, .places = supbtimePlaces, ONE_CHIP(0x100, 0, 0, 0), .line = lineBetween, .sound = &supbtimeSound },
	{ .name = "chinatwn", SUPBTIME_BOARD, .places = chinatwnPlaces, ONE_CHIP(0x100, 0, 1, -1), .line = lineBetween, .sound = &supbtimeSound },
	{ .name = "tumblep", SUPBTIME_BOARD, .places = tumblepPlaces, ONE_CHIP(0x100, 0, 1, -1), .line = lineOver, .sound = &tumblepSound, .crypts = { { "tiles", DECO_56 } } },
	{ .name = "pktgaldx", WIDE_BOARD, .refresh = 58, .blank = 2500, PORTS_PLAIN, .levels = { ONE_BLANK }, .kept = true, .places = pktgaldxPlaces,
		ONE_CHIP(0, 0, 0, 0), .spriteColors = { 512 }, .spriteBits = 31, .colors = PAIRS, .opposite = true, .line = lineBetween, .guard = { true, false, DECO146_PKTGALDX, portRead },
		.sound = &pktgaldxSound, .crypts = { { "tiles", DECO_56 } }, .turns = &pktgaldxTurns },
	{ .name = "pktgaldxb", .hertz = 16000000, .width = WIDE, .refresh = 58, .blank = 2500, PORTS_PLAIN, .levels = { ONE_BLANK }, .kept = true, .places = pktgaldxbPlaces,
		.tiles = { { "tiles", DECO_LARGE_NIBBLES } }, .sprites = NO_SPRITES, .colors = PAIRS, .line = lineTiles,
		.sound = &pktgaldxSound },
	{ .name = "dblewing", WIDE_BOARD, .refresh = 58.443, .blank = 2500, PORTS_PLAIN, .levels = { ONE_BLANK }, .places = dblewingPlaces, ONE_CHIP(0, 0, 0, 0),
		.spriteColors = { 512 }, .spriteBits = 31, .colors = FOUR_BITS, .line = lineDblewing, .guard = { true, true, DECO146_WOVEN, portRead }, .sound = &dblewingSound,
		.crypts = { { "tiles", DECO_56 } }, .turns = &dblewingTurns },
	{ .name = "sshangha", .hertz = 16000000, .width = WIDE, .refresh = 60, .blank = 529, .mask = 0x3FFFFF, PORTS_PLAIN, .levels = { ONE_BLANK }, .places = sshanghaPlaces,
		.tiles = { { "tiles", SMALL_BACK }, { "tiles", LARGE_BACK }, [SPRITE_TILES] = { "sprites1", LARGE_BACK }, { "sprites2", LARGE_BACK } },
		.fields = { { 0, 1, 0x100, 0x100, IS_TALL, bankF0, { 0, 0 } }, { 0, 1, 0x300, 0x300, 0, bankF0, { 0, 0 } } }, .sprites = TWO_LISTS, .spriteColors = { 0x200, 0 },
		.colors = PAIRS, .opposite = true, .line = lineSshangha, .guard = { false, false, DECO146_STRAIGHT, portRead }, .whole = true, .sound = &sshanghaSound,
		.read = sshanghaRead, .write = sshanghaWrite },
	{ .name = "sshanghab", .hertz = 16000000, .width = WIDE, .refresh = 60, .blank = 529, PORTS_PLAIN, .levels = { ONE_BLANK }, .places = sshanghabPlaces,
		.tiles = { { "tiles", SMALL_BACK }, { "tiles", LARGE_BACK }, [SPRITE_TILES] = { "sprites1", LARGE_BACK }, { "sprites2", LARGE_BACK } },
		.fields = { { 0, 1, 0x100, 0x100, IS_TALL, bankF0, { 0, 0 } }, { 0, 1, 0x300, 0x300, 0, bankF0, { 0, 0 } } }, .sprites = TWO_LISTS, .spriteColors = { 0x200, 0 },
		.colors = PAIRS, .opposite = true, .line = lineSshangha, .sound = &sshanghaSound, .read = sshanghabRead, .write = sshanghaWrite },
	{ .name = "mirage", WIDE_BOARD, .refresh = 58, .blank = 529, .ports = { NULL, "SYSTEM_IN", NULL, "KEY0", "KEY1", "KEY2", "KEY3", "KEY4" }, .vblank = 0x10,
		.eepromPort = SYSTEM, .eepromBit = 0x20, .levels = { ONE_BLANK }, .places = miragePlaces, ONE_CHIP(0, 0, 0, 0), .spriteColors = { 512 }, .colors = FIVE_BITS,
		.buffered = true, .copied = true, .backdrop = 256, .line = lineMirage, .sound = &mirageSound, .crypts = { { "tiles", DECO_56 } }, .read = mirageRead,
		.write = mirageWrite },
	{ .name = "dreambal", WIDE_BOARD, .refresh = 58, .blank = 2500, .ports = { "INPUTS", "SYSTEM", "DSW" }, .eepromPort = SWITCHES, .eepromBit = 1,
		.levels = { ONE_BLANK }, .places = dreambalPlaces, .tiles = { { "tiles", SMALL }, { "tiles", LARGE } },
		.fields = { { 0, 1, 0, 0, NO_ROWS, bank70, { 0, 0 } }, { 0, 1, 0x100, 0x100, NO_ROWS, bank70, { 0, 0 } } }, .colors = FOUR_BITS, .line = lineDblewing,
		.guard = { true, false, DECO146_STRAIGHT, portRead }, .sound = &dreambalSound, .crypts = { { "tiles", DECO_56 } }, .write = dreambalWrite },
	{ .name = "rohga", ROHGA_BOARD, .places = rohgaPlaces, .tiles = { { "chars", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, [SPRITE_TILES] = { "sprites1", DECO_LARGE_6 } },
		.fields = { { 0, 1, 0, 0, IS_TALL, bank30, { 0, 0 } }, { 0, 1, 0x100, 0x100, 0, bank30, { 0, 0 } }, { 0, 2, 0, 0x200, 0, bank30, { 0, 0 } },
			{ 0, 2, 0x100, 0x300, 0, bank30, { 0, 0 } } },
		.sprites = ONE_LIST, .spriteColors = { 1024 }, .opposite = true, .backdrop = 768, .line = lineRohga, .guard = { true, false, DECO146_STRAIGHT, portRead },
		.crypts = { { "chars", DECO_56 }, { "tiles1", DECO_56 } } },
	{ .name = "schmeisr", ROHGA_BOARD, .places = schmeisrPlaces, SCHMEISR_PICTURE, .crypts = { { "chars", DECO_74 }, { "tiles1", DECO_74 } } },
	{ .name = "hangzo", ROHGA_BOARD, .places = schmeisrPlaces, SCHMEISR_PICTURE },
	{ .name = "wizdfire", ROHGA_BOARD, .places = wizdfirePlaces, .tiles = { { "chars", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, TWO_SPRITE_CHIPS },
		.fields = { { 0, 1, 0, 0, NO_ROWS, bank30, { 0, 0 } }, { 0, 1, 0x100, 0x100, NO_ROWS, bank30, { 0, 0 } }, { 0, 2, 0, 0x200, 0, bank30, { 0, 0 } },
			{ 0, 2, 0x100, 0x300, 0, bank30, { 0, 0 } } },
		.sprites = TWO_LISTS, .spriteColors = { 0x400, 0x600 }, .opposite = true, .backdrop = 512, .line = lineWizdfire,
		.guard = { true, false, DECO146_BACKWARDS, portRead }, .crypts = { { "chars", DECO_74 }, { "tiles1", DECO_74 }, { "tiles2", DECO_74 } } },
	{ .name = "nitrobal", ROHGA_BOARD, .places = nitrobalPlaces, .tiles = { { "chars", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, TWO_SPRITE_CHIPS },
		.fields = { { 0, 1, 0, 0, 0, bank30, { 0, 0 } }, { 0, 1, 0x100, 0x100, IS_NARROW, bank30, { 0, 0 } }, { 0, 2, 0, 0x200, IS_NARROW | NO_COLOR, bank30, { 0, 0 } },
			{ 0, 2, 0, 0x200, IS_NARROW | NO_COLOR, bank30, { 0, 0 } } },
		.sprites = TWO_OTHERS, .spriteColors = { 0x400, 0x600 }, .backdrop = 512, .line = lineNitrobal, .guard = { false, true, DECO146_BACKWARDS, portRead },
		.crypts = { { "chars", DECO_56 }, { "tiles1", DECO_56 }, { "tiles2", DECO_74 } } },
	{ .name = "dassault", WIDE_BOARD, .ports = { "P1_P2", "SYSTEM", "DSW1", "P3_P4", "DSW2" }, .vblank = 8, .levels = { 4, 5 }, .kept = true, .places = dassaultPlaces,
		.tiles = { { "tiles1", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, TWO_SPRITE_CHIPS },
		.fields = { { 0, 1, 0, 0, NO_ROWS, bankF0, { 0, 0 } }, { 0, 1, 0x100, 0x100, 0, bankF0, { 0, 0 } }, { 0, 2, 0, 0x200, NO_ROWS, bankF0, { 0, 0 } },
			{ 0, 2, 0x100, 0x300, 0, bankF0, { 0, 0 } } },
		.sprites = TWO_LISTS, .spriteColors = { 0x400, 0x800 }, .colors = PAIRS, .buffered = true, .backdrop = 3072, .line = lineDassault, .sound = &dassaultSound,
		.prepare = prepareDassault },
	{ .name = "boogwing", WIDE_BOARD, PORTS_PLAIN, .levels = { ONE_BLANK }, .places = boogwingPlaces,
		.tiles = { { "tiles1", SMALL }, { "tiles2", DECO_LARGE_5 }, { "tiles3", LARGE }, TWO_SPRITE_CHIPS },
		.fields = { { 0, NO_SET, 0x800, 0, 0, NULL, { 0, 0 } }, { 0, 1, 0x800, 0x100, 0, bank70, { 0, 0 } }, { NO_SET, 2, 0, 0x300, 0, bankBoogwing, { 0, 0 } },
			{ NO_SET, 2, 0, 0x400, 0, bankBoogwing, { 0, 0 } } },
		.sprites = TWO_LISTS, .spriteColors = { 0x500, 0x700 }, .colors = FADED, .colorsLater = true, .buffered = true, .opposite = true, .line = lineBoogwing,
		.guard = { true, true, DECO146_BACKWARDS, portRead }, .sound = &boogwingSound,
		.crypts = { { "tiles1", DECO_56 }, { "tiles2", DECO_56 }, { "tiles3", DECO_56 }, { "tiles2_hi", DECO_56_PLACES } }, .turns = &boogwingTurns,
		.after = afterBoogwing },
};

// --- The picture's parts ---

static void huesMake(void) {
	const struct Machine* const m = hw.machine;
	const uint16_t* const from = m->colorsLater ? board.colorsShown : board.colors;
	unsigned const pairs = m->colorsLater ? DECO_HUES / 2 : DECO_HUES;
	switch (m->colors) {
	case PAIRS:
		for (unsigned i = 0; i < pairs; i++) {
			deco.hues[i] = (from[2 * i + 1] & 0xFFu) << 16 | (from[2 * i + 1] & 0xFF00u) | (from[2 * i] & 0xFFu);
		}
		break;
	case HALVES: case DIM_HALVES:
		for (unsigned i = 0; i < COLOR_WORDS / 4; i++) {
			enum { BRIGHTEST = 0x8E };  // cbuster: a color as bright as that is as bright as can be
			unsigned part[3] = { from[i] & 0xFF, from[i] >> 8, from[COLOR_WORDS / 4 + i] & 0xFF };
			for (unsigned k = 0; k < 3 && m->colors == DIM_HALVES; k++) {
				part[k] = (part[k] < BRIGHTEST ? part[k] : BRIGHTEST) * 255 / BRIGHTEST;
			}
			deco.hues[i] = part[0] << 16 | part[1] << 8 | part[2];
		}
		break;
	case FOUR_BITS:
		for (unsigned i = 0; i < DECO_HUES; i++) {
			deco.hues[i] = ((from[i] & 15u) << 16 | (from[i] >> 4 & 15u) << 8 | (from[i] >> 8 & 15u)) * 17;
		}
		break;
	case FIVE_BITS:
		for (unsigned i = 0; i < DECO_HUES; i++) {
			uint32_t const five = (from[i] & 31u) << 16 | (from[i] >> 5 & 31u) << 8 | (from[i] >> 10 & 31u);
			deco.hues[i] = five << 3 | (five >> 2 & 0x070707);
		}
		break;
	default: decoAceColors(board.ace, from, deco.hues); break;
	}
	huesOld = false;
}

// The list of cninja's copy: a sprite's tile and its height change places, and it is measured from its upper end. As the chip has it
static const uint16_t* listOfCopy(const uint16_t* from) {
	enum { THE_LAST = 0x180, NOWHERE = 0x100 };
	static uint16_t list[DRAWN_WORDS];
	bool over = false;
	for (unsigned i = 0; i < DRAWN_WORDS; i += 4) {
		uint16_t const y = from[i + 1];
		over |= y == THE_LAST;
		unsigned const more = (1u << (y >> 9 & 3)) - 1;  // how many tiles there are above the lowest
		list[i] = over || !from[i] ? NOWHERE : (uint16_t) ((y & 0xFE00) | ((y - more * 16 + 4) & 0x1FF));
		list[i + 1] = from[i], list[i + 2] = from[i + 2];
	}
	return list;
}

static void spritesDraw(int top, int bottom) {
	const struct Machine* const m = hw.machine;
	bool const flipped = deco.turned != m->opposite, odd = board.frames & 1;
	for (unsigned n = 0; n < hw.chips; n++) {
		const uint16_t* const list = m->buffered ? board.shown[n] : board.sprites[n];
		if (m->sprites == OLD_CHIP) {
			mxc06Draw(list, DRAWN_WORDS, &hw.tiles[SPRITE_TILES], flipped, odd, top, bottom, oldSprites + (top - TOP));
		} else {
			deco52Draw(m->copyList ? listOfCopy(list) : list, DRAWN_WORDS, &deco.looks[n], flipped, odd, top, bottom, deco.sprites[n]);
		}
	}
}

// The picture from where it was drawn to up to a line
static void drawTo(int bottom) {
	if (arcPictureSkipped) {
		return;
	}
	int const to = bottom < BOTTOM ? bottom : BOTTOM;
	if (to <= drawn) {
		return;
	}
	deco.turned = (board.chip[hw.machine->turner].control[0] >> 7 & 1) != hw.machine->turned;
	if (huesOld) {
		huesMake();
	}
	spritesDraw(drawn, to);
	for (; drawn < to; drawn++) {
		hw.machine->line(drawn, arcPicture + (size_t) (drawn - TOP) * hw.machine->width);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = hw.base;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	if (hw.second) {
		arc68kLoaded(&board.second);
	}
	deco146Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= board.clock.base;
	board.asks &= 7, board.asksSecond &= 3, board.late &= 1;
	huesOld = true;
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static struct ArcMemory joined;  // the samples of a board whose chip has a part of a second ROM

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	free(hw.opcodes);
	free(joined.data);
	joined = (struct ArcMemory) { 0 };
	memset(&hw, 0, sizeof(hw));
}

static const struct DecoPlace hucSound[] = { { 0x100000, 0x100001, DECO_OPN }, { 0x110000, 0x110001, DECO_OPM }, { 0x120000, 0x120001, DECO_OKI },
	{ 0x130000, 0x130001, DECO_OKI_2 }, { 0x140000, 0x140001, DECO_LATCH } };
static const struct DecoPlace copyPlaces[] = { { 0x8800, 0x8801, DECO_OPM }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoPlace dblewingSoundPlaces[] = { { 0xA000, 0xA001, DECO_OPM }, { 0xB000, 0xB000, DECO_OKI }, { 0xC000, 0xC000, DECO_LATCH },
	{ 0xD000, 0xD000, DECO_WAITS }, { 0xF000, 0xF000, DECO_OKI } };
static const struct DecoPlace sshanghaSoundPlaces[] = { { 0xC000, 0xC001, DECO_OPN }, { 0xC200, 0xC201, DECO_OKI } };

static uint8_t dblewingIn(uint32_t address) {  // the Z80 finds its program behind its ports too
	return arcMemory("audiocpu")->data[address & 0xFFFF];
}

// cninjabl2: the samples' last quarter is a part of a second ROM, which lies behind the first one here
enum { JOINED = 0x100000, JOINED_FIRST = 0x30000, JOINED_SECOND = 0x80000, JOINED_BANK = 0x10000 };
static const struct DecoPlace bankedPlaces[] = { { 0x9000, 0x9000, DECO_BOARD }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };

static void bankedOut(uint32_t address, uint8_t data) {
	(void) address;
	decoSoundOkiBank(0, JOINED_SECOND - JOINED_FIRST + (data & 7) * JOINED_BANK);
}

static bool samplesJoin(void) {
	const struct ArcMemory *const first = arcMemory("oki1"), *const second = arcMemory("oki2");
	joined.data = first && second && first->size == JOINED_FIRST && second->size == JOINED - JOINED_SECOND ? calloc(1, JOINED) : NULL;
	if (joined.data) {
		joined.size = JOINED;
		memcpy(joined.data, first->data, JOINED_FIRST);
		memcpy(joined.data + JOINED_SECOND, second->data, JOINED - JOINED_SECOND);
	}
	return joined.data;
}

static void soundPins(uint8_t pins) {
	for (unsigned i = 0; i < 2; i++) {
		if (hw.machine->sound->pins[i]) {
			decoSoundOkiBank(i, pins & hw.machine->sound->pins[i] ? OKI_BANK_SIZE : 0);
		}
	}
}

static bool soundLoad(void) {
	const struct Sound* const s = hw.machine->sound;
	const struct ArcMemory* const program = arcMemory("audiocpu");
	static const char* const tags[2][4] = { { "oki1", "oki", "oki_sfx", NULL }, { "oki2", "oki_bgm", NULL, NULL } };
	struct DecoSound parts = { .hertz = s->hertz, .mameHertz = s->mameHertz, .mameSlow = s->mameSlow, .opn = s->opn, .opm = s->opm, .fmGain = s->opnGain,
		.psgGain = s->opnGain, .opmGain = s->opmGain, .stereo = s->stereo, .okiLow = s->okiLow, .opmAsks = true, .pins = soundPins };
	for (unsigned i = 0; i < 2; i++) {
		for (const char* const* tag = tags[i]; *tag && !parts.samples[i]; tag++) {
			parts.samples[i] = arcMemory(*tag);
		}
		parts.oki[i] = s->oki[i], parts.okiGain[i] = s->okiGain[i];
	}
	switch (s->kind) {
	case HUC:
		parts.cpu = DECO_6280, parts.ramFrom = 0x1F0000, parts.ramSize = 0x2000, parts.latchIrq = true;
		parts.places = hucSound, parts.count = sizeof(hucSound) / sizeof(hucSound[0]);
		break;
	case Z80_COPY:
		parts.cpu = DECO_Z80, parts.ramFrom = 0x8000, parts.ramSize = 0x800, parts.latchNmi = true;
		parts.places = copyPlaces, parts.count = sizeof(copyPlaces) / sizeof(copyPlaces[0]);
		break;
	case Z80_BANKED:
		if (!samplesJoin()) {
			return false;
		}
		parts.cpu = DECO_Z80, parts.ramFrom = 0x8000, parts.ramSize = 0x800, parts.latchIrq = true, parts.write = bankedOut;
		parts.places = bankedPlaces, parts.count = sizeof(bankedPlaces) / sizeof(bankedPlaces[0]);
		parts.samples[0] = &joined, parts.samples[1] = NULL, parts.okiFixed[0] = JOINED_FIRST;
		break;
	case Z80_LATCH:
		parts.cpu = DECO_Z80, parts.ramFrom = 0x8000, parts.ramSize = 0x800, parts.latchIrq = true, parts.opmBoth = true, parts.read = dblewingIn;
		parts.places = dblewingSoundPlaces, parts.count = sizeof(dblewingSoundPlaces) / sizeof(dblewingSoundPlaces[0]);
		break;
	case Z80_SHARED:
		parts.cpu = DECO_Z80, parts.ramFrom = 0xF800, parts.ramSize = 0x800, parts.opnAsks = true;
		parts.places = sshanghaSoundPlaces, parts.count = sizeof(sshanghaSoundPlaces) / sizeof(sshanghaSoundPlaces[0]);
		break;
	default: parts.cpu = DECO_NOBODY; break;
	}
	if (parts.cpu != DECO_NOBODY) {
		if (!program || program->size < 0x10000) {
			return false;
		}
		parts.program = program->data;
	}
	decoSoundLoad(&parts, hw.base);
	return true;
}

// What the 68000 reaches without a call: its program, its RAM and the playfields' maps where they fill whole pages
static void pagesMap(const struct ArcMemory* program) {
	const struct Where* const places = hw.machine->places;
	uint32_t at = 0, last = 0;
	unsigned count = 0;
	for (; places[count].to; count++) {
		const struct Where* const w = &places[count];
		if (w->read == RAM) {
			last = hw.ramAt[count] = (uint16_t) at, at += (w->to - w->from + 0x200) >> 9;
		} else if (w->read == SAME_RAM) {
			hw.ramAt[count] = (uint16_t) last;
		}
	}
	for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t const from = page << ARC_68K_PAGE, to = from + (1 << ARC_68K_PAGE) - 1;
		unsigned n = 0;
		while (n < count && (places[n].to < from || places[n].from > to)) {
			n++;
		}
		hw.first[page] = (uint8_t) n;
	}
	for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t const start = page << ARC_68K_PAGE, address = start & hw.mask, size = 1 << ARC_68K_PAGE;
		const struct Where* const w = &places[hw.first[address >> ARC_68K_PAGE]];
		if (!w->to) {
			if (address + size <= program->size) {
				arc68kMap(&bus, start, start + size - 1, program->data + address, NULL);
			}
		} else if (address >= w->from && address + size - 1 <= w->to && w->read == w->write && (w->read == RAM || w->read == SAME_RAM || (w->read & ~7) == MAPS)) {
			uint16_t* const plain = wordOf(w, w->read, (address - w->from) >> 1);
			arc68kMap(&bus, start, start + size - 1, plain, plain);
		}
	}
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("sub");
	bool good = m && program && program->size >= 0x40000 && (m->places != dassaultPlaces || (second && second->size >= 0x80000));
	if (good && m->prepare) {
		m->prepare();
	}
	for (unsigned i = 0; good && i < sizeof(m->crypts) / sizeof(m->crypts[0]); i++) {
		struct ArcMemory* const tiles = m->crypts[i].tag ? arcMemory(m->crypts[i].tag) : NULL;
		if (tiles) {
			decoTilesDecrypt(tiles, m->crypts[i].chip);
		}
	}
	if (good && m->after) {
		m->after();
	}
	for (unsigned i = 0; good && i < TILE_SETS; i++) {
		good = decoSetLoad(&hw.tiles[i], &m->tiles[i]);
	}
	if (good && m->turns) {
		good = (hw.opcodes = malloc(program->size)) != NULL;
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORT_COUNT; i++) {
		hw.port[i] = arcPort(m->ports[i] ? m->ports[i] : "");
	}
	hw.guard = m->guard, hw.mask = m->mask ? m->mask : 0xFFFFFF, hw.second = m->places == dassaultPlaces;
	deco.chips = board.chip, deco.width = m->width;
	hw.chips = m->sprites == NO_SPRITES ? 0 : m->sprites == TWO_LISTS || m->sprites == TWO_OTHERS ? 2 : 1;
	for (unsigned i = 0; i < 4; i++) {
		const struct Field* const f = &m->fields[i];
		deco.look[i] = (struct Deco16Look) { .small = f->small == NO_SET ? NULL : &hw.tiles[f->small], .large = f->large == NO_SET ? NULL : &hw.tiles[f->large],
			.smallColors = f->smallColors, .largeColors = f->largeColors, .mask = f->flags & NO_COLOR ? 0 : 15,
			.planes = f->large != NO_SET && m->tiles[f->large].kind == DECO_LARGE_5 ? 5 : 4,
			.narrow = f->flags & IS_NARROW, .tall = f->flags & IS_TALL, .rows = f->flags & NO_ROWS ? 2 : f->flags & FIRST_ROWS ? 0 : i & 1,
			.moved = { f->moved[0], f->moved[1] }, .bank = f->bank };
		if (arcMameLike && f->flags & MAME_STAYS) {
			deco.look[i].moved[0] = deco.look[i].moved[1] = 0;
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		deco.looks[i] = (struct Deco52Look) { .tiles = &hw.tiles[SPRITE_TILES + i], .width = m->width, .other = m->sprites == ONE_OTHER || m->sprites == TWO_OTHERS,
			.copy = m->copyList };
	}

	// The time: in halves of a dot
	uint32_t const line = TICKS_DOT * (m->width == WIDE ? WIDE_LINE : NARROW_LINE);
	hw.base = TICKS_DOT * (m->width == WIDE ? 7000000 : 6000000);
	hw.lines = LINES, hw.length = LINES * line, hw.blank = (LINES - HEIGHT) * line;
	if (arcMameLike && m->refresh > 0) {
		double const exact = hw.base / m->refresh;
		hw.lines = MAME_LINES, hw.length = (uint32_t) exact, hw.remainder = partOfTick(exact);
		hw.blank = (uint32_t) ((uint64_t) m->blank * hw.base / MICRO);
	}

	memset(&bus, 0, sizeof(bus));
	bus.acknowledge = acknowledge, bus.readOther = wordRead, bus.writeOther = wordWrite;
	arcWordsToHost(program->data, program->size);
	if (m->turns) {
		deco102Decrypt((uint16_t*) (void*) program->data, hw.opcodes, (uint32_t) program->size / 2, m->turns);
	}
	pagesMap(program);
	if (m->turns) {
		arc68kEncrypted(&bus, hw.opcodes, (uint32_t) program->size);
	}
	if (hw.second) {
		uint16_t* const ram = board.ram + RAM_WORDS / 2;
		memset(&busSecond, 0, sizeof(busSecond));
		busSecond.readOther = secondRead, busSecond.writeOther = secondWrite;
		arcWordsToHost(second->data, second->size);
		arc68kMap(&busSecond, 0x000000, 0x07FFFF, second->data, NULL);
		arc68kMap(&busSecond, 0x3F8000, 0x3FBFFF, ram, ram);
		arc68kMap(&busSecond, 0x3FC000, 0x3FCFFF, board.sprites[0], board.sprites[0]);
	}

	arcOutput.width = m->width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike && m->refresh > 0 ? m->refresh : (double) hw.base / hw.length;
	arcOutput.aspect = 4.0 / 3.0;
	const struct Where* work = m->places;  // the longest piece of RAM
	for (const struct Where* w = m->places; w->to; w++) {
		work = w->read == RAM && (work->read != RAM || w->to - w->from > work->to - work->from) ? w : work;
	}
	arcWork = (struct ArcWork) { ARC_BIG(wordOf(work, RAM, 0)), work->to - work->from + 1, 0 };
	arcWatched[0] = (struct ArcWork) { arcWork.data, arcWork.size < 0x4000 ? arcWork.size : 0x4000, 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites[0], 0x800, 0 };
	for (unsigned i = 0; i < 4; i++) {
		arcWatched[2 + i] = (struct ArcWork) { (uint8_t*) board.chip[i >> 1].map[i & 1], 0x2000, 0 };
	}
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.colors, 0x2000, 0 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.chip[0].rows[0], 0x800, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (m->eepromBit) {
		const struct ArcMemory* const first = arcMemory("eeprom");
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		if (first) {
			memcpy(eeprom.data, first->data, first->size < sizeof(eeprom.data) ? first->size : sizeof(eeprom.data));
		}
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
		arcStatePart(&eeprom, offsetof(struct Eeprom, data), eepromStateLoaded);
	}
	if (!soundLoad()) {
		unload();
		snprintf(problem, size, "the sound's program is missing");
		return false;
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	deco146Power(&board.guard);
	if (hw.machine->forced) {
		board.chip[hw.machine->forced - 1].control[5] = 0x8080;
	}
	arc68kPower(&board.cpu, &bus);
	if (hw.second) {
		arc68kPower(&board.second, &busSecond);
	}
	if (hw.machine->eepromBit) {
		eepromPower(&eeprom, true);
	}
	decoSoundPower();
	if (hw.machine->sound->kind == Z80_BANKED) {
		bankedOut(0, 0);
	}
	huesOld = true;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void runTo(uint64_t ticks) {
	int64_t const until = cyclesBefore(&board.clock, ticks, mameRate());
	if (!hw.second) {
		arc68kRun(&board.cpu, &bus, until);
		return;
	}
	while (board.cpu.clock < until || board.second.clock < until) {  // in turns, that are short around their exchanges
		int64_t const from = board.cpu.clock < board.second.clock ? board.cpu.clock : board.second.clock;
		int64_t const to = from + (board.near ? NEAR_SLICE : SLICE), here = to < until ? to : until;
		board.near = (uint8_t) (board.near - (board.near > 0));
		if (board.cpu.clock < here) {
			arc68kRun(&board.cpu, &bus, here);
		}
		if (board.second.clock < here) {
			arc68kRun(&board.second, &busSecond, here);
		}
	}
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	uint64_t const rest = board.rest + hw.remainder;
	hw.began = board.rest != 0;
	clocksSet();
	hw.ticks = hw.length + (uint32_t) (rest >> 32), board.rest = (uint32_t) rest;
	drawn = TOP;
	if (!board.late) {
		ask(board.asks | ASKS_BLANK);
		if (hw.second) {
			askSecond(board.asksSecond | ASKS_BLANK);
		}
	}
	board.late = 0;
	if (m->copied) {
		memcpy(board.shown[0], board.sprites[0], sizeof(board.shown[0]));
	}
	for (int line = TOP; m->levels[2] && line < BOTTOM; line++) {
		runTo((uint64_t) hw.ticks * (unsigned) (line + (int) hw.lines - BOTTOM) / hw.lines);
		if (board.rasterLine == line && !(board.raster & RASTER_OFF)) {
			ask(board.asks | (board.raster & RASTER_FIRST ? ASKS_FIRST : ASKS_SECOND));
		}
	}
	runTo(hw.ticks);
	drawTo(BOTTOM);
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(hw.ticks, sums));
	board.written = board.written > hw.ticks ? board.written - hw.ticks : 0;
	int64_t const cycles = arcClockFrame(&board.clock, hw.ticks);
	arc68kFrame(&board.cpu, cycles);
	if (hw.second) {
		arc68kFrame(&board.second, cycles);
	}
}

static void mode(void) {
}

const struct ArcBoard cninjaBoard = { "Data East's boards of 1990 to 1994 with a 68000", load, unload, power, frame, mode };
