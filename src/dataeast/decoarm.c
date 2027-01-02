/* Copyright (c) Bryan McPhail, David Haywood, Dirk Best
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/backfire.cpp, dataeast/captaven.cpp, dataeast/deco_irq.cpp, dataeast/dragngun.cpp, dataeast/fghthist.cpp,
 * dataeast/fghthist_v.cpp, dataeast/hvysmsh.cpp, dataeast/simpl156.cpp and devices/sound/lc7535.cpp (BSD-3-Clause). */

// Data East's boards of 1991 to 1996 with an ARM, plain or as its own encrypted 156, and the playfields and sprites of its 68000 boards. Most of
// what hangs on the ARM's bus is but 16 bits wide. What differs from one board to the next are the addresses, the colors and what is over what.

#include "decoarm.h"
#include "deco146.h"
#include "decoace.h"
#include "decobsmt.h"
#include "decocrypt.h"
#include "decolines.h"
#include "decosound.h"
#include "../slices.h"
#include "../adc0808.h"
#include "../c355.h"
#include "../cpuarm2.h"
#include "../eeprom.h"
#include "../ymz280b.h"
#include "../simd.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	TOP = DECO_TOP, BOTTOM = DECO_BOTTOM, HEIGHT = BOTTOM - TOP, WIDE = DECO52_WIDE,
	CRYSTAL = 28000000, LINES = 274, LINE = 442, TICKS_DOT = 2, BASE = CRYSTAL / 4 * TICKS_DOT,
	MAME_LINES = 256, MICRO = 1000000,
	MEMORY_LONGS = 0x18000, SPRITE_WORDS = 0x800, COLOR_LONGS = DECO_ACE_COLORS, ROW_WORDS = 0x400, PLACES = 64, OKI_BANK_SIZE = 0x40000,
	PIECE = 0x2000,    // the memory's pieces are so many bytes long, or a multiple of that
	IDLE_WAIT = 400,   // microseconds
};

// What is somewhere in the ARM's memory. For reading, the memories are all MEMORY: a longword as it is kept
enum Part {
	NOTHING, ONES,
	MEMORY,            // 32 bits wide
	SAME,              // that of the last place before it
	HALF,              // 16 bits wide: the upper half of its longwords reads as ones
	COLORS,            // where the colors are, 32 bits wide
	HALF_COLORS,       // or 16, and the rest as where nothing is
	GUARD, UPPER_GUARD,  // on the lower half of the bus, or on the upper one
	RASTER,
	LET_GO,            // the blank's interrupt
	SETTINGS,          // the EEPROM's lines, and with them other things
	VOLUME,
	EEPROM,
	SHOW_COLORS,       // the colors are taken over
	LATCH,
	FADER,             // the chip that fades the colors, and its registers
	READY,             // bit 3 low: something isn't busy
	OWN,               // something of the board's own
	MAPS = 32,         // from here on with a number in the lower three bits: of both chips' playfields
	ROWS = 40,         // 16 bits wide
	WIDE_ROWS = 48,    // or 32, of which the chip has the lower ones
	CONTROLS = 56,     // of each chip
	SPRITES = 64,      // the lists, 16 bits wide
	SHOW = 72,         // a list is taken over
	ORDERS = 80,       // what is over what, or something like it
	PORTS = 88,
	OKI = 96, OKI_FROM = 104,
};
struct Place {
	uint32_t from, to;
	uint8_t read, write;
};
enum Port { INPUTS, SYSTEM, SWITCHES, MORE, PORT_COUNT = 8, THE_EEPROM = 8 };

enum { SMALL = DECO_SMALL, LARGE = DECO_LARGE, LARGE_8 = DECO_LARGE_8 };
enum { TILE_SETS = 5, SPRITE_TILES = 3, NO_SET = 0xFF };  // the playfields' three, then each sprite chip's
struct Field {                         // struct Deco16Look's, with the numbers of sets of tiles
	uint8_t small, large;
	uint16_t smallColors, largeColors;
	uint8_t mask;
	bool narrow;
	uint32_t (*bank)(unsigned bits);
	void (*tile)(uint32_t* code, unsigned* color);
};

enum Asks { HELD, KEPT, BY_RASTER };   // the blank's interrupt is there until it is taken; until the program lets it go; or by the raster chip
enum Hues { LONGS, FIVE_BITS, FADED };
struct Crypt {
	const char* tag;                   // of a memory with tiles
	enum DecoTiles chip;               // that reads them
};
struct Machine {
	const char* name;
	uint32_t hertz;
	double refresh;                    // of MAME's picture; 0: as here
	uint16_t blank;                    // and how long its blank is, in microseconds
	const struct Place* places;
	uint32_t open;                     // what is read where nothing is
	uint16_t beside;                   // and on the lower half of the bus where the guard is on the upper one
	const char* ports[PORT_COUNT];
	uint32_t blankHigh[PORT_COUNT], blankLow[PORT_COUNT];  // the bits that say it is the blank by a one, and by a zero
	uint32_t eepromBit;                // where the EEPROM is read on the first port
	uint8_t eepromLines;               // the lowest of its three lines among SETTINGS: data, clock and select
	bool banked, ordered, loud;        // the three lowest bits there: a bank of the second MSM6295, or what is over what; and the volume in the next byte
	uint8_t asks;
	struct DecoSet tiles[TILE_SETS];
	struct Field fields[4];
	uint8_t lists;                     // of sprites
	uint16_t drawn;                    // words of them
	bool other;                        // the later kind of list
	bool buffered;                     // the lists are taken over
	uint8_t hues;
	bool colorsLater;                  // they are taken over at once
	bool opposite;                     // the sprites are turned the other way round than the playfields
	bool screens;                      // there are two, side by side
	bool pinball;                      // tattass: the sound board and the EEPROM of its maker's pinball tables
	void (*line)(int y, uint32_t* out);
	void (*last)(void);                // what is drawn over the whole picture
	struct Deco146Look guard;
	uint8_t guarded[3];                // the ports behind it
	const struct DecoSound* sound;     // NULL for a YMZ280B, or for that board
	const char* samples[DECO_OKIS];
	struct Crypt crypts[3];
	bool encrypted;                    // the program is, too
	bool ones;                         // the sprites' memory begins with ones
	void (*prepare)(void), (*after)(void);  // what else is done to the memories, before the tiles are decrypted and after
	uint32_t (*read)(uint32_t address, uint32_t mask);
	void (*write)(uint32_t address, uint32_t data, uint32_t mask);
};

// tattass: an EEPROM of 1024 bytes on three lines. It takes three bytes, which are what to do with the address's upper bits, nothing, and the lower ones.
// Then come the bits of the one to write, or it gives out the bits from there on, as many as are asked for.
enum { KEEPER_BYTES = 0x400 };
enum Doing { LISTENS, READS, WRITES };
struct Keeper {
	uint32_t bits;                     // that have come in
	uint32_t given;                    // how many have gone out
	uint16_t address;
	uint8_t count, doing, clock, out;
	uint8_t spare[2];
};

static struct {
	struct ArcArm2 cpu;
	struct ArcClock clock, ymzClock;
	struct Deco16 chip[2];
	struct Deco146 guard;
	uint32_t memory[MEMORY_LONGS];     // the longwords as they are read
	uint16_t sprites[2][SPRITE_WORDS], shown[2][SPRITE_WORDS];
	uint32_t colorsShown[COLOR_LONGS];
	uint32_t orders[4];
	uint16_t ace[DECO_ACE_WORDS];
	struct Ymz280b ymz;
	struct Adc0808 adc;
	uint32_t rest;                     // what is left of a tick between frames, on MAME's terms, in 1/2^32
	uint32_t zoomBanks, noise;         // dragngun
	uint16_t loudness[4];              // dragngun: how loud its speakers are, left and right and that for the guns, of 256
	uint16_t volumeBits;               // and the chips for that: what has come in so far, for which of them, and how many bits
	uint8_t volumeFor, volumeCount, volumeClock;
	uint8_t gunSpeakerOff, gunPort;
	uint8_t fieldColors, spriteColors[2];  // nslasher: where the colors begin
	uint8_t asks;                      // of enum Asker
	uint8_t late, frames;
	uint8_t raster, rasterLine;        // the chip for raster interrupts: its register, and the line
	uint8_t spare[2];
	struct Keeper keeper;
} board;
static struct {
	const uint32_t* port[PORT_COUNT];
	const struct Machine* machine;
	struct ArcTiles tiles[TILE_SETS];
	uint32_t length, blank;            // of a frame and its blank in ticks
	uint32_t lines;                    // in a frame
	uint64_t remainder;                // a frame's part of a tick, in 1/2^32
	uint32_t ticks;                    // of the present frame
	uint32_t at[PLACES];               // where in the memory each place of the table begins
	uint8_t first[ARC_ARM2_PAGES];     // the first place in the table that touches each page
	uint8_t high;                      // and the first above them
	uint32_t idleAt, idlePc;           // where MAME has the ARM wait
	struct Ymz280bRom samples;
	const uint32_t* colors;            // in the memory
	uint32_t colorCount;
	unsigned firstSide, sides;         // which screens are in the picture
	const struct ArcMemory* films;     // dragngun
	uint32_t* zoomList;                // in the memory
	struct C355 zoom;
} hw;
static struct Eeprom eeprom;
static uint8_t kept[KEEPER_BYTES];         // tattass's
static struct ArcArm2Bus bus;
static struct ArcStream ymz;
static int drawn;                      // the picture's next line to draw
static bool huesOld;                   // the colors have changed since deco.hues was made

// --- The time ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcArm2Now());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * MICRO / BASE);
}

static bool besideNow(void) {          // the picture's dots of this line are over
	return nowTicks() * hw.lines % hw.ticks > (uint64_t) hw.ticks * WIDE / LINE;
}

// --- The interrupts ---

enum Asker { ASKS_BLANK = 1, ASKS_FIRST = 2, ASKS_SECOND = 4 };  // the latter two are the raster chip's; the first of them isn't connected
enum { RASTER_OFF = 0x02, RASTER_WHICH = 0x10 };

static void ask(uint8_t asks) {
	board.asks = asks;
	board.cpu.irq = (asks & ~ASKS_FIRST) != 0;
}

static void acknowledge(void) {
	if (hw.machine->asks == HELD) {
		ask(0);
	}
}

static uint8_t rasterRead(unsigned n) {
	switch (n) {
	case 1: return board.rasterLine;
	case 2:
		ask(board.asks & ASKS_BLANK);
		return 0xFF;
	case 3: return (uint8_t) (0x80 | (board.asks & (ASKS_FIRST | ASKS_SECOND) ? 0x20 : 0) | (board.asks & ASKS_BLANK ? 0x10 : 0) | (nowTicks() < hw.blank ? 2 : 0) | besideNow());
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

// --- The ARM's memory ---

static void drawTo(int bottom);

// How far the picture is: the line that is being drawn, or the one after it when its dots are over
static int lineNow(void) {
	int const line = (int) (nowTicks() * hw.lines / hw.ticks) - ((int) hw.lines - BOTTOM);
	return line + (besideNow() || arcMameLike);  // (MAME has a change from the next line on, wherever in a line it comes)
}

static const struct Place* placeAt(uint32_t address) {
	for (const struct Place* p = hw.machine->places + (address < ARC_ARM2_TOP ? hw.first[address / ARC_ARM2_PAGE] : hw.high); p->to; p++) {
		if (address >= p->from && address <= p->to) {
			return p;
		}
	}
	return NULL;
}

static bool eepromBit(void) {
	return eepromOut(&eeprom, microseconds(nowTicks()));
}

static bool converted(void) {             // backfire: whether the place of a wheel is ready
	enum { WHEELS = 2 };
	if (board.adc.busy && (int64_t) nowTicks() >= board.adc.done) {
		adc0808Done(&board.adc, (uint8_t) *hw.port[WHEELS + (board.adc.input & 1)]);
	}
	return !board.adc.busy;
}

static void ymzTo(uint64_t ticks) {
	ymz280bTo(&board.ymz, &hw.samples, arcCycles(&board.ymzClock, ticks), &ymz);
}

static uint32_t portRead(unsigned n) {
	const struct Machine* const m = hw.machine;
	if (n == THE_EEPROM) {
		return m->pinball ? board.keeper.out : eepromBit();
	}
	uint32_t const blank = m->blankHigh[n] | m->blankLow[n];
	uint32_t data = *hw.port[n];
	if (blank) {
		data = (data & ~blank) | (nowTicks() < hw.blank ? m->blankHigh[n] : m->blankLow[n]);
	}
	if (!n && m->eepromBit) {
		data = (data & ~m->eepromBit) | (eepromBit() ? m->eepromBit : 0);
	}
	return data;
}

static uint16_t guardPort(unsigned n) {
	return (uint16_t) portRead(hw.machine->guarded[n]);
}

// How loud everything is, in the one byte that some boards have for it: loudest at 0
static void volumeSet(uint8_t data) {
	enum { LOUDEST = 0xFF, FULL = 256 };
	unsigned const level = (unsigned) (LOUDEST - data) * FULL / LOUDEST;
	for (unsigned i = 0; i < 2; i++) {
		decoSoundLevel(nowTicks(), i, level, level);
	}
	if (hw.machine->sound->opm) {
		decoSoundLevel(nowTicks(), DECO_OKIS, level, level);
	}
}

static void settingsWrite(uint32_t data, uint32_t mask) {
	const struct Machine* const m = hw.machine;
	if (mask & 0xFF) {
		unsigned const lines = data >> m->eepromLines;
		eepromSet(&eeprom, lines >> 2 & 1, lines >> 1 & 1, lines & 1, microseconds(nowTicks()));
		if (m->banked) {
			decoSoundOkiFrom(nowTicks(), 1, (data & 7) * OKI_BANK_SIZE);
		}
		if (m->ordered) {
			drawTo(lineNow());
			board.orders[0] = data & 7;
		}
	}
	if (mask & 0xFF00 && m->loud) {
		volumeSet((uint8_t) (data >> 8));
	}
}

static void keeperClock(bool in) {
	enum { ORDER_BITS = 24, ALL_BITS = 32, READ_ORDER = 3 };
	struct Keeper* const k = &board.keeper;
	k->count = k->count < ALL_BITS ? k->count : 0;
	if (k->doing == READS) {
		k->out = kept[(k->address + k->given / 8) % KEEPER_BYTES] >> (7 - k->given % 8) & 1, k->given++;
		return;
	}
	k->bits = k->bits << 1 | in, k->count++;
	if (k->doing == WRITES) {
		if (k->count == ALL_BITS) {
			kept[k->address] = (uint8_t) k->bits;
		}
	} else if (k->count == ORDER_BITS) {
		unsigned const order = k->bits >> 22 & 3;
		k->address = (uint16_t) ((k->bits >> 11 & 0x300) | (k->bits & 0xFF));
		if (order == READ_ORDER) {
			k->doing = READS, k->out = kept[k->address] >> 7, k->given = 1;
		} else if (!order) {
			k->doing = WRITES;
		}
	}
}

static void keeperWrite(uint8_t data) {
	enum { DATA = 0x10, CLOCK = 0x20, SELECT = 0x40 };
	struct Keeper* const k = &board.keeper;
	if (!(data & SELECT)) {
		k->count = 0, k->doing = LISTENS, k->given = 0;
	} else if (data & CLOCK && !k->clock) {
		keeperClock(data & DATA);
	}
	k->clock = (data & CLOCK) != 0;
}

static void soundLatch(uint8_t data) {
	if (hw.machine->pinball) {
		decoBsmtLatch(nowTicks(), data);
	} else {
		decoSoundLatch(nowTicks(), data);
	}
}

static uint32_t longRead(uint32_t address, uint32_t mask) {
	const struct Place* const p = placeAt(address);
	const struct Machine* const m = hw.machine;
	if (!p) {
		return m->open;
	}
	unsigned const part = p->read, n = part & 7;
	uint32_t const at = (address - p->from) / 4;
	switch (part < MAPS ? part : part & ~7u) {
	case ONES: return 0xFFFFFFFF;
	case MEMORY: case SAME:
		if (address == hw.idleAt && arcArm2Pc() == hw.idlePc && arcMameLike) {
			arcArm2Wait((int64_t) (m->hertz / MICRO) * IDLE_WAIT);
		}
		return board.memory[hw.at[p - m->places] + at];
	case GUARD: return mask & 0xFFFF ? deco146Read(&board.guard, &m->guard, deco146Address(at * 2)) : 0;
	case UPPER_GUARD: return (mask >> 16 ? (uint32_t) deco146Read(&board.guard, &m->guard, deco146Address(at * 2)) << 16 : 0) | m->beside;
	case RASTER: return mask & 0xFF ? rasterRead(at & 3) : 0;
	case EEPROM: return 0xFE | eepromBit();
	case FADER: return board.ace[at % DECO_ACE_WORDS];
	case READY: return 0xFFFFFFF7;
	case CONTROLS: return 0xFFFF0000 | deco16Read(&board.chip[n], 0, DECO16_CONTROL, at);
	case ORDERS: return board.orders[n & 3];
	case PORTS: return portRead(n);
	case OKI: return mask & 0xFF ? decoSoundOkiRead(nowTicks(), n) : 0;
	case OWN: return m->read(address, mask);
	default: return m->open;
	}
}

static void longWrite(uint32_t address, uint32_t data, uint32_t mask) {
	const struct Place* const p = placeAt(address);
	const struct Machine* const m = hw.machine;
	if (!p) {
		return;
	}
	unsigned const part = p->write, n = part & 7, kind = part < MAPS ? part : part & ~7u;
	uint32_t const at = (address - p->from) / 4;
	uint32_t* const to = &board.memory[hw.at[p - m->places] + at];
	uint16_t const word = (uint16_t) data, bits = (uint16_t) mask;
	switch (kind) {
	case MEMORY: case SAME: case WIDE_ROWS: case COLORS: *to = (*to & ~mask) | (data & mask); break;
	case HALF: case MAPS: case ROWS: case SPRITES: *to = (*to & ~mask) | (data & mask) | 0xFFFF0000; break;
	case HALF_COLORS: *to = (((*to & ~mask) | (data & mask)) & 0xFFFF) | (m->open & 0xFFFF0000); break;
	case GUARD: case UPPER_GUARD: {
		unsigned const shift = kind == GUARD ? 0 : 16;
		if (mask >> shift & 0xFFFF && deco146Write(&board.guard, &m->guard, deco146Address(at * 2), (uint16_t) (data >> shift), (uint16_t) (mask >> shift))) {
			soundLatch((uint8_t) (data >> shift));
		}
		break;
	}
	case RASTER:
		if (mask & 0xFF) {
			rasterWrite(at & 3, (uint8_t) data);
		}
		break;
	case LET_GO: ask(board.asks & (uint8_t) ~ASKS_BLANK); break;
	case SETTINGS: settingsWrite(data, mask); break;
	case VOLUME:
		if (mask & 0xFF) {
			volumeSet((uint8_t) data);
		}
		break;
	case SHOW_COLORS:
		memcpy(board.colorsShown, hw.colors, sizeof(board.colorsShown));
		huesOld = true;
		break;
	case LATCH:
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case FADER:
		drawTo(lineNow());
		board.ace[at % DECO_ACE_WORDS] = (uint16_t) ((board.ace[at % DECO_ACE_WORDS] & ~bits) | (word & bits));
		huesOld = true;
		break;
	case CONTROLS:
		drawTo(lineNow());
		deco16Write(&board.chip[n], 0, DECO16_CONTROL, at, word, bits);
		break;
	case SHOW: memcpy(board.shown[n], board.sprites[n], sizeof(board.shown[n])); break;
	case ORDERS:
		drawTo(lineNow());
		board.orders[n & 3] = (board.orders[n & 3] & ~mask) | (data & mask);
		break;
	case OKI:
		if (mask & 0xFF) {
			decoSoundOkiWrite(nowTicks(), n, (uint8_t) data);
		}
		break;
	case OKI_FROM: decoSoundOkiFrom(nowTicks(), n, (data & 1) * OKI_BANK_SIZE); break;
	case OWN: m->write(address, data, mask); break;
	default: break;
	}
	switch (kind) {  // what the chips have of it
	case MAPS: deco16Write(&board.chip[n >> 1], n & 1, DECO16_MAP, at, word, bits); break;
	case ROWS: case WIDE_ROWS:
		if (at < ROW_WORDS) {
			deco16Write(&board.chip[n >> 1], n & 1, DECO16_ROWS, at, word, bits);
		}
		break;
	case SPRITES: board.sprites[n][at] = (uint16_t) *to; break;
	case COLORS: case HALF_COLORS: huesOld |= !m->colorsLater; break;
	default: break;
	}
}

// --- What single boards have of their own ---

// captaven: three banks of switches, and whether the sound's processor has yet to read what was written for it
static uint32_t captavenRead(uint32_t address, uint32_t mask) {
	enum { SWITCHES = 3, BANKS = 3 };
	uint32_t data = decoSoundPending(nowTicks()) ? 0x7F000000 : 0xFF000000;
	(void) address, (void) mask;
	for (unsigned i = 0; i < BANKS; i++) {
		data |= (*hw.port[SWITCHES + i] & 0xFF) << 8 * i;
	}
	return data;
}

// fghthisto: the inputs, which aren't behind the guard
static uint32_t fghthistoRead(uint32_t address, uint32_t mask) {
	(void) mask;
	switch (address & 0xF) {
	case 0x0: return 0xFFFF0000 | portRead(0);
	case 0x4: return 0xFFFF0000 | portRead(1);
	case 0x8: return 0xFFFFFFFE | eepromBit();
	default: return 0xFFFFFFFF;
	}
}

// nslasher: where the colors of the second chip's playfields begin, and those of the sprites
static void colorsPlace(void) {
	enum { SMALL_TILES = 0x800 };          // (theirs aren't faded)
	for (unsigned i = 0; hw.machine->hues == FADED && i < 2; i++) {
		struct Deco16Look* const look = &deco.look[2 + i];
		look->largeColors = (uint16_t) ((board.fieldColors >> 3 * i & 7) << 8);
		look->smallColors = (uint16_t) (SMALL_TILES + look->largeColors);
	}
}

static void nslasherWrite(uint32_t address, uint32_t data, uint32_t mask) {
	unsigned const which = address >> 2 & 3;
	if (mask & 0xFF && which < 3) {
		drawTo(lineNow());
		*(which ? &board.spriteColors[which - 1] : &board.fieldColors) = (uint8_t) data;
		colorsPlace();
	}
}

static void tattassWrite(uint32_t address, uint32_t data, uint32_t mask) {
	enum { SETTINGS_END = 0x150004, SOUND_RUNS = 0x80 };
	if (address >= SETTINGS_END) {
		nslasherWrite(address, data, mask);
		return;
	}
	data &= mask;
	if (mask & 0xFF) {
		keeperWrite((uint8_t) data);
	}
	drawTo(lineNow());
	board.orders[0] = data & 7;
	decoBsmtHold(nowTicks(), !(data & SOUND_RUNS));
}

static uint32_t ymzRead(uint32_t address, uint32_t mask) {
	if (!(mask & 0xFF)) {
		return 0;
	}
	ymzTo(nowTicks());
	return ymz280bRead(&board.ymz, &hw.samples, address >> 2 & 1);
}

static void ymzWrite(uint32_t address, uint32_t data, uint32_t mask) {
	if (mask & 0xFF) {
		ymzTo(nowTicks());
		ymz280bWrite(&board.ymz, &hw.samples, address >> 2 & 1, (uint8_t) data);
	}
}

// backfire: the two wheels, by way of a converter, which a read of the wheel's address starts
static uint32_t backfireRead(uint32_t address, uint32_t mask) {
	enum { SWITCHES = 0x190000, SOUND = 0x1C0000, CONVERTED = 0x1E4000, READY_BIT = 0x04000000 };
	switch (address & ~7u) {
	case SWITCHES: return (portRead(0) & ~READY_BIT) | (converted() ? READY_BIT : 0);
	case SOUND: return ymzRead(address, mask);
	case CONVERTED: converted(); return mask & 0xFF ? adc0808Read(&board.adc) : 0;
	default:
		adc0808Start(&board.adc, address >> 2 & 1, (int64_t) nowTicks(), (int64_t) ADC0808_CLOCKS * (BASE / MICRO));
		return 0;
	}
}

// dragngun: two of Sanyo's LC7535 set how loud its speakers are, those of the cabinet and the one of the guns
static void loudnessShow(uint64_t ticks) {
	const uint16_t *const main = board.loudness, *const guns = board.loudness + 2;
	for (unsigned i = 0; i < 2; i++) {
		decoSoundLevel(ticks, i, main[0], main[1]);
	}
	decoSoundLevel(ticks, DECO_OKIS, main[0], main[1]);
	decoSoundLevel(ticks, 2, board.gunSpeakerOff ? main[0] : guns[0], board.gunSpeakerOff ? main[1] : guns[0]);
}

// Steps of 1 dB and of 5 dB, down to 98, which is silence. MAME has them go down in a straight line, and so do we: how much the board's amplifier
// makes up for isn't known, and without it all would be very quiet.
static uint16_t loudnessOf(unsigned bits) {
	enum { SILENT = -98 };
	static const int8_t fine[8] = { SILENT, SILENT, -4, -3, -2, -1, 0, SILENT };
	int const decibels = fine[bits >> 4 & 7] - 75 + 5 * (int) (bits & 15);
	return (uint16_t) (decibels > SILENT ? 256 * (decibels - SILENT) / -SILENT : 0);
}

static void loudnessWrite(uint8_t data) {
	enum { DATA = 1, CLOCK = 2, ENABLE = 4, FIRST_CHIP = 8 };
	bool const rises = data & CLOCK && !board.volumeClock;
	board.volumeClock = (data & CLOCK) != 0;
	if (!rises) {
		return;
	}
	if (!(data & ENABLE)) {                // four bits: for which chip it is
		board.volumeFor = (uint8_t) ((board.volumeCount ? board.volumeFor : 0) >> 1 | (data & DATA) << 3);
		board.volumeCount = (board.volumeCount + 1) & 3;
	} else if ((board.volumeFor & ~1) == FIRST_CHIP) {
		board.volumeBits = (uint16_t) (board.volumeBits >> 1 | (data & DATA) << 15);
		if (++board.volumeCount == 16) {
			uint16_t* const to = board.loudness + 2 * (board.volumeFor & 1);
			to[0] = loudnessOf(board.volumeBits >> 8), to[1] = loudnessOf(board.volumeBits & 0xFF);
			board.volumeFor = board.volumeCount = 0;
			loudnessShow(nowTicks());
		}
	}
}

static uint32_t dragngunRead(uint32_t address, uint32_t mask) {
	enum { GUN = 0x438000, GUNS = 4, FILMS = 0x1400000 };
	(void) mask;
	if (address == GUN) {                  // the ports 4 to 7: how far across both guns point, and how far down
		return board.gunPort >= GUNS ? *hw.port[board.gunPort] : 0;
	} else if (address >= FILMS) {
		uint32_t const at = address - FILMS;
		const uint8_t* const from = hw.films && at + 4 <= hw.films->size ? hw.films->data + at : NULL;
		return from ? from[0] | (uint32_t) from[1] << 8 | (uint32_t) from[2] << 16 | (uint32_t) from[3] << 24 : 0;
	}
	board.noise = 1664525 * board.noise + 1013904223;  // (what plays the films isn't there, and the program waits for its status to change)
	return board.noise >> 16 | board.noise << 16;
}

static void dragngunWrite(uint32_t address, uint32_t data, uint32_t mask) {
	enum { SHOW_ZOOM = 0x230000, LOUDNESS = 0x410000, GUN_SPEAKER = 0x418000, GUN_PORT = 0x430000, ZOOM_BANKS = 0x500000 };
	switch (address & ~0x1Fu) {
	case SHOW_ZOOM:                        // the list is taken over, and is empty after that
		for (unsigned i = 0; i < SPRITE_WORDS; i++) {
			board.shown[0][i] = (uint16_t) hw.zoomList[i], hw.zoomList[i] = 0;
		}
		break;
	case LOUDNESS:
		if (mask & 0xFF) {
			loudnessWrite((uint8_t) data);
		}
		break;
	case GUN_SPEAKER:
		board.gunSpeakerOff = data & 1;
		loudnessShow(nowTicks());
		break;
	case GUN_PORT: board.gunPort = address >> 2 & 7; break;
	case ZOOM_BANKS: board.zoomBanks = data; break;
	default: break;
	}
}

// --- The picture ---

enum { BACK = 1, MIDDLE = 2, FRONT = 4 };

static void lineSimpl156(int y, uint32_t* out) {
	static const uint8_t behind[4] = { 0, FRONT, FRONT | BACK, FRONT | BACK };
	decoFill(out, 0x100);
	decoOver(1, y, out, BACK);
	decoOver(0, y, out, FRONT);
	decoSpritesAmong(0, y, out, behind, 13, 0x200, 31, 4);
}

static void lineHvysmsh(int y, uint32_t* out) {
	memset(out, 0, WIDE * sizeof(out[0]));
	decoUnder(1, y, out, 0);
	decoSprites(0, y, out, 0, 0, 0x200, 31, 256);
	decoOver(0, y, out, 0);
}

static void lineBackfire(int y, uint32_t* out) {  // two screens, each with a playfield of either chip and sprites of its own
	static const uint8_t behind[4] = { 0, FRONT, 0, FRONT };
	enum { SECOND_UNDER = 0, SECOND_OVER = 2 };
	for (unsigned side = hw.firstSide; side < hw.firstSide + hw.sides; side++, out += WIDE) {
		decoFill(out, side ? 0x500 : 0x100);
		if (board.orders[side] == SECOND_UNDER) {
			decoOver(2 + side, y, out, 0);
			decoOver(side, y, out, 0);
		} else if (board.orders[side] == SECOND_OVER) {
			decoOver(side, y, out, 0);
			decoOver(2 + side, y, out, FRONT);
		} else {
			continue;
		}
		decoSpritesAmong(side, y, out, behind, 13, side ? 0x600 : 0x200, 31, 4);
	}
}

static void lineCaptaven(int y, uint32_t* out) {
	static const uint8_t behind[4] = { 0, FRONT, FRONT | MIDDLE, FRONT | MIDDLE | BACK };
	bool const swapped = board.orders[0] & 1;
	decoFill(out, 0);
	decoOver(swapped ? 1 : 2, y, out, BACK);
	decoOver(swapped ? 2 : 1, y, out, MIDDLE);
	decoOver(0, y, out, FRONT);
	decoSpritesAmong(0, y, out, behind, 13, 0, 31, 4);
}

static void lineFghthist(int y, uint32_t* out) {
	bool const swapped = board.orders[0] & 1;
	decoFill(out, 0x300);
	decoOver(3, y, out, 0);
	decoOver(swapped ? 1 : 2, y, out, 0);
	decoOver(swapped ? 2 : 1, y, out, MIDDLE);
	decoOver(0, y, out, FRONT);
	const uint16_t* const from = decoSpriteLine(0, y);
	for (unsigned x = 0; x < WIDE; x++) {
		if (from[x] && !(deco.level[x] & (from[x] & DECO_FIRST_BIT ? FRONT | MIDDLE : FRONT))) {
			out[x] = deco.hues[decoHue(from[x], 0x400, 31, 4)];
		}
	}
}

static Dots eightPlanes(Dots one, Dots two) {  // the second chip's playfields as one
	return ((one & 0x70F) + (((one & 0x30) | (two & 0x0F)) << 4)) & 0x7FF;
}

// Whether none of eight dots has a sprite of either chip or is in the playfield that is seen through
static inline bool noneSeen(const uint16_t* one, const uint16_t* two, const uint16_t* glass) {
	Dots all = dotsLoad(one) | dotsLoad(two);
	uint64_t halves[2];
	all |= glass ? dotsLoad(glass) & DECO16_SOLID : (Dots) { 0 };
	memcpy(halves, &all, sizeof(halves));
	return !(halves[0] | halves[1]);
}

// nslasher: the first sprite chip's dots have 5 planes. The second's are half seen through, as the fader's registers say, and so is one of the
// playfields if there is anything in its register. Two bits of a sprite's color say what it is over: 0 is over everything.
static inline void lineMixed(int y, uint32_t* out, bool tattass) {
	enum { SWAPPED = 1, TOGETHER = 2, FADED_ONES = 4, PLAIN = 0x800, THROUGH = 0x17, PLACE = 13, SOLID = 255 };
	unsigned const order = board.orders[0], plain = !(order & FADED_ONES) != tattass ? PLAIN : 0;
	bool const through = board.ace[THROUGH] && order & (SWAPPED | TOGETHER);
	const uint16_t* glass = NULL;          // that playfield's dots
	decoFill(out, 0x300);
	if (order & TOGETHER) {
		if (decoBoth(1, y, eightPlanes)) {
			decoPut(deco.dots[2], out, BACK);
		}
		decoOver(1, y, out, FRONT);
	} else {
		unsigned const upper = order & SWAPPED ? 2 : 1;
		decoOver(3, y, out, BACK);
		decoOver(3 - upper, y, out, MIDDLE);
		if (!through) {
			decoOver(upper, y, out, FRONT);
		} else if (decoField(upper, y)) {
			glass = deco.dots[upper];
			for (unsigned x = 0; x < WIDE; x++) {
				deco.level[x] |= glass[x] & DECO16_SOLID ? FRONT : 0;
			}
		}
	}
	const uint16_t *const ones = decoSpriteLine(0, y), *const twos = decoSpriteLine(1, y);
	for (unsigned x = 0; x < WIDE; x++) {
		if (!(x & 7) && noneSeen(ones + x, twos + x, glass ? glass + x : NULL)) {
			x += 7;
			continue;
		}
		uint16_t const one = ones[x], two = twos[x];
		unsigned const placeOne = one >> PLACE & 3, placeTwo = two >> PLACE & 3, level = deco.level[x];
		bool const clear = !glass || !(glass[x] & DECO16_SOLID);
		unsigned plainHere = 0;
		if (one && (placeOne < 2 || (placeOne == 2 && (through || level < FRONT)) || level < MIDDLE)) {
			out[x] = deco.hues[plain | (decoHue(one, (board.spriteColors[0] & 7u) << 8, 15, 5) & (PLAIN - 1))];
			plainHere = plain;
		}
		bool const shines = two & DECO_FIRST_BIT, under = !(order & SWAPPED) || level < FRONT;
		bool there = two != 0;
		if (there && placeTwo == 0) {
			there = shines ? (!one || placeOne == 3) && (under || (through && clear)) : !one || placeOne;
		} else if (there && placeTwo == 1 && shines) {
			there = under && (!one || placeOne == 3 || (placeOne == 2 && (tattass || !(order & SWAPPED))));
		}
		if (there) {
			unsigned const color = two >> DECO_COLOR & 15;
			unsigned const seen = tattass ? decoAceLevel(board.ace, two >> 11 & 7) : shines && two & 0x1000 ? SOLID :
				decoAceLevel(board.ace, color & 8 ? 4 + (color & 3) / 2 : color / 2);
			out[x] = decoBlend(out[x], deco.hues[plainHere | (decoHue(two, (board.spriteColors[1] & 7u) << 8, 15, 4) & (PLAIN - 1))], seen);
		}
		if (!clear && (!one || placeOne >= 2) && (!two || placeTwo >= 2 || shines)) {
			unsigned const dot = glass[x] & (DECO_HUES - 1);
			out[x] = decoBlend(out[x], deco.hues[plainHere | dot], decoAceLevel(board.ace, THROUGH + (dot >> 4 & 15) / 2));
		}
	}
	decoOver(0, y, out, 0);
}
static void lineNslasher(int y, uint32_t* out) {
	lineMixed(y, out, false);
}
static void lineTattass(int y, uint32_t* out) {  // (with the fader's other half of the colors, and other registers for the second chip)
	lineMixed(y, out, true);
}

static uint8_t covered[BOTTOM][WIDE];      // dragngun: where the foremost playfield is

static void lineDragngun(int y, uint32_t* out) {
	decoFill(out, 0x400);
	for (unsigned n = 3; n; n--) {
		decoOver(n, y, out, 0);
	}
	decoOver(0, y, out, FRONT);
	memcpy(covered[y], deco.level, sizeof(covered[y]));
}

static uint16_t zoomRead(enum C355Part part, unsigned word) {
	uint32_t address = 0;
	switch (part) {
	case C355_SPRITES: return board.shown[0][word & (SPRITE_WORDS - 1)];
	case C355_LIST: address = 0x228000 + (word & 0xFF) * 4; break;
	case C355_WINDOWS: address = 0x204800 + (word & 0x1FF) * 4; break;
	case C355_SHAPES: address = (word & 0x1000 ? 0x20C000 : 0x208000) + (word & 0x3FF) * 4; break;
	case C355_TILES: address = 0x210000 + (word & 0x3FFF) * 4; break;
	}
	const struct Place* const p = placeAt(address);
	return (uint16_t) board.memory[hw.at[p - hw.machine->places] + (address - p->from) / 4];
}

static uint32_t zoomTile(uint32_t code) {
	uint32_t const bank = board.zoomBanks >> 4 * (code >> 12 & 3) & 15;
	return (bank < 4 || bank >= 12 ? bank ^ 12 : bank) << 12 | (code & 0xFFF);  // (the ROMs of the first four and the last four are the other way round)
}

static int zoomPriority(unsigned word) {
	enum { FLICKERS = 0x80, SHOWN = 7 };
	return word & FLICKERS && board.frames & 1 ? -1 : SHOWN;
}

static void lastDragngun(void) {
	static uint16_t dots[BOTTOM * WIDE];
	c355Draw(&hw.zoom, dots);
	for (int y = TOP; y < BOTTOM; y++) {
		uint32_t* const out = arcPicture + (size_t) (y - TOP) * WIDE;
		for (unsigned x = 0; x < WIDE; x++) {
			uint16_t const dot = dots[(unsigned) y * WIDE + x];
			if (dot != C355_NONE && !covered[y][x]) {
				out[x] = deco.hues[dot & (DECO_HUES - 1)];
			}
		}
	}
}

// --- The boards ---

#define END { 0, 0, NOTHING, NOTHING }
// simpl156's boards have the same big block and the same two MSM6295s, but each at another place.
#define SIMPL156_PLACES(block, effects, music) { \
	{ 0x200000, 0x200003, PORTS, NOTHING }, { 0x201000, 0x201FFF, MEMORY, MEMORY }, { 0x203000, 0x203FFF, SAME, SAME }, \
	{ (block), (block) + 0x7FFF, MEMORY, HALF }, { (block) + 0x10000, (block) + 0x11FFF, MEMORY, SPRITES }, \
	{ (block) + 0x20000, (block) + 0x20FFF, MEMORY, HALF_COLORS }, { (block) + 0x30000, (block) + 0x30003, PORTS + 1, SETTINGS }, \
	{ (block) + 0x40000, (block) + 0x4001F, CONTROLS, CONTROLS }, { (block) + 0x50000, (block) + 0x51FFF, MEMORY, MAPS }, \
	{ (block) + 0x52000, (block) + 0x53FFF, SAME, MAPS }, { (block) + 0x54000, (block) + 0x55FFF, MEMORY, MAPS + 1 }, \
	{ (block) + 0x60000, (block) + 0x61FFF, MEMORY, ROWS }, { (block) + 0x64000, (block) + 0x65FFF, MEMORY, ROWS + 1 }, \
	{ (effects), (effects) + 3, OKI, OKI }, { (music), (music) + 3, OKI + 1, OKI + 1 }, END }
static const struct Place joemacrPlaces[] = SIMPL156_PLACES(0x100000, 0x180000, 0x1C0000);
static const struct Place chainrecPlaces[] = SIMPL156_PLACES(0x400000, 0x480000, 0x3C0000);
static const struct Place magdropPlaces[] = SIMPL156_PLACES(0x380000, 0x400000, 0x340000);
static const struct Place magdroppPlaces[] = SIMPL156_PLACES(0x680000, 0x780000, 0x4C0000);
static const struct Place mitchellPlaces[] = SIMPL156_PLACES(0x180000, 0x100000, 0x140000);

#define HVYSMSH_FIELDS(block) { (block), (block) + 0x1F, CONTROLS, CONTROLS }, { (block) + 0x10000, (block) + 0x11FFF, MEMORY, MAPS }, \
	{ (block) + 0x14000, (block) + 0x15FFF, MEMORY, MAPS + 1 }, { (block) + 0x20000, (block) + 0x20FFF, MEMORY, ROWS }, \
	{ (block) + 0x24000, (block) + 0x24FFF, MEMORY, ROWS + 1 }
static const struct Place hvysmshPlaces[] = { { 0x100000, 0x107FFF, MEMORY, MEMORY }, { 0x120000, 0x120003, PORTS, VOLUME },
	{ 0x120004, 0x120007, NOTHING, SETTINGS }, { 0x12000C, 0x12000F, NOTHING, OKI_FROM }, { 0x140000, 0x140003, OKI, OKI }, { 0x160000, 0x160003, OKI + 1, OKI + 1 },
	HVYSMSH_FIELDS(0x180000), { 0x1C0000, 0x1C0FFF, MEMORY, COLORS }, { 0x1E0000, 0x1E1FFF, MEMORY, SPRITES }, END };
static const struct Place wcvol95Places[] = { HVYSMSH_FIELDS(0x100000), { 0x130000, 0x137FFF, MEMORY, MEMORY }, { 0x140000, 0x140003, PORTS, NOTHING },
	{ 0x150000, 0x150003, NOTHING, SETTINGS }, { 0x160000, 0x161FFF, MEMORY, SPRITES }, { 0x180000, 0x180FFF, MEMORY, HALF_COLORS }, { 0x1A0000, 0x1A0007, OWN, OWN }, END };

static const struct Place backfirePlaces[] = { { 0x100000, 0x10001F, CONTROLS, CONTROLS }, { 0x110000, 0x111FFF, MEMORY, MAPS }, { 0x114000, 0x115FFF, MEMORY, MAPS + 1 },
	{ 0x120000, 0x120FFF, MEMORY, ROWS }, { 0x124000, 0x124FFF, MEMORY, ROWS + 1 }, { 0x130000, 0x13001F, CONTROLS + 1, CONTROLS + 1 },
	{ 0x140000, 0x141FFF, MEMORY, MAPS + 2 }, { 0x144000, 0x145FFF, MEMORY, MAPS + 3 }, { 0x150000, 0x150FFF, MEMORY, ROWS + 2 }, { 0x154000, 0x154FFF, MEMORY, ROWS + 3 },
	{ 0x160000, 0x161FFF, MEMORY, HALF_COLORS }, { 0x170000, 0x177FFF, MEMORY, MEMORY }, { 0x184000, 0x185FFF, MEMORY, SPRITES }, { 0x18C000, 0x18DFFF, MEMORY, SPRITES + 1 },
	{ 0x190000, 0x190003, OWN, NOTHING }, { 0x194000, 0x194003, PORTS + 1, NOTHING }, { 0x1A4000, 0x1A4003, NOTHING, SETTINGS }, { 0x1A8000, 0x1A8003, ORDERS, ORDERS },
	{ 0x1AC000, 0x1AC003, ORDERS + 1, ORDERS + 1 }, { 0x1B0000, 0x1B0003, NOTHING, LET_GO }, { 0x1C0000, 0x1C0007, OWN, OWN }, { 0x1E4000, 0x1E4003, OWN, NOTHING },
	{ 0x1E8000, 0x1E8007, OWN, NOTHING }, END };

#define CAPTAVEN_FIELDS { 0x180000, 0x18001F, CONTROLS, CONTROLS }, { 0x190000, 0x191FFF, MEMORY, MAPS }, { 0x194000, 0x195FFF, MEMORY, MAPS + 1 }, \
	{ 0x1A0000, 0x1A3FFF, MEMORY, WIDE_ROWS }, { 0x1A4000, 0x1A5FFF, MEMORY, WIDE_ROWS + 1 }, { 0x1C0000, 0x1C001F, CONTROLS + 1, CONTROLS + 1 }, \
	{ 0x1D0000, 0x1D1FFF, MEMORY, MAPS + 2 }, { 0x1D4000, 0x1D5FFF, MEMORY, MAPS + 3 }, { 0x1E0000, 0x1E3FFF, MEMORY, WIDE_ROWS + 2 }, { 0x1E4000, 0x1E5FFF, MEMORY, WIDE_ROWS + 3 }
static const struct Place captavenPlaces[] = { { 0x100000, 0x100003, ONES, SHOW }, { 0x100004, 0x100007, ONES, NOTHING }, { 0x110000, 0x111FFF, MEMORY, SPRITES },
	{ 0x120000, 0x127FFF, MEMORY, MEMORY }, { 0x128000, 0x12FFFF, GUARD, GUARD }, { 0x130000, 0x131FFF, MEMORY, COLORS }, { 0x148000, 0x14800F, RASTER, RASTER },
	{ 0x160000, 0x167FFF, MEMORY, MEMORY }, { 0x168000, 0x168003, OWN, NOTHING }, { 0x178000, 0x178003, NOTHING, ORDERS }, CAPTAVEN_FIELDS,
	{ 0x192000, 0x193FFF, SAME, SAME }, END };
static const struct Place dragngunPlaces[] = { { 0x100000, 0x11FFFF, MEMORY, MEMORY }, { 0x120000, 0x127FFF, GUARD, GUARD }, { 0x128000, 0x12800F, RASTER, RASTER },
	{ 0x130000, 0x131FFF, MEMORY, COLORS }, { 0x138008, 0x13800B, NOTHING, SHOW_COLORS }, CAPTAVEN_FIELDS, { 0x204800, 0x204FFF, MEMORY, MEMORY },
	{ 0x208000, 0x208FFF, MEMORY, MEMORY }, { 0x20C000, 0x20CFFF, MEMORY, MEMORY }, { 0x210000, 0x21FFFF, MEMORY, MEMORY }, { 0x220000, 0x221FFF, MEMORY, MEMORY },
	{ 0x228000, 0x2283FF, MEMORY, MEMORY }, { 0x230000, 0x230003, NOTHING, OWN }, { 0x400000, 0x400003, OKI + 2, OKI + 2 }, { 0x410000, 0x410003, NOTHING, OWN },
	{ 0x418000, 0x418003, NOTHING, OWN }, { 0x420000, 0x420003, EEPROM, SETTINGS }, { 0x430000, 0x43001F, NOTHING, OWN }, { 0x438000, 0x438003, OWN, NOTHING },
	{ 0x440000, 0x440003, PORTS + 3, NOTHING }, { 0x500000, 0x500003, NOTHING, OWN }, { 0x1000000, 0x1000007, OWN, NOTHING }, { 0x1000100, 0x1007FFF, MEMORY, MEMORY },
	{ 0x10B0000, 0x10B01FF, MEMORY, MEMORY }, { 0x1400000, 0x1FFFFFF, OWN, NOTHING }, END };

#define FGHTHIST_FIELDS { 0x100000, 0x11FFFF, MEMORY, MEMORY }, { 0x140000, 0x140003, NOTHING, LET_GO }, { 0x182000, 0x183FFF, MEMORY, MAPS }, \
	{ 0x184000, 0x185FFF, MEMORY, MAPS + 1 }, { 0x192000, 0x193FFF, MEMORY, WIDE_ROWS }, { 0x194000, 0x195FFF, MEMORY, WIDE_ROWS + 1 }, { 0x1A0000, 0x1A001F, CONTROLS, CONTROLS }, \
	{ 0x1C2000, 0x1C3FFF, MEMORY, MAPS + 2 }, { 0x1C4000, 0x1C5FFF, MEMORY, MAPS + 3 }, { 0x1D2000, 0x1D3FFF, MEMORY, WIDE_ROWS + 2 }, \
	{ 0x1D4000, 0x1D5FFF, MEMORY, WIDE_ROWS + 3 }, { 0x1E0000, 0x1E001F, CONTROLS + 1, CONTROLS + 1 }, { 0x200000, 0x207FFF, UPPER_GUARD, UPPER_GUARD }
#define FGHTHIST_SPRITES { 0x168000, 0x169FFF, MEMORY, COLORS }, { 0x16C008, 0x16C00B, NOTHING, SHOW_COLORS }, { 0x16C010, 0x16C013, READY, NOTHING }, \
	{ 0x178000, 0x179FFF, MEMORY, SPRITES }, { 0x17C010, 0x17C013, NOTHING, SHOW }, { 0x17C020, 0x17C023, READY, NOTHING }
static const struct Place fghthistPlaces[] = { FGHTHIST_FIELDS, FGHTHIST_SPRITES, { 0x150000, 0x150003, NOTHING, SETTINGS }, END };
static const struct Place fghthistoPlaces[] = { FGHTHIST_FIELDS, FGHTHIST_SPRITES, { 0x120020, 0x12002B, OWN, NOTHING }, { 0x12002C, 0x12002F, NOTHING, SETTINGS },
	{ 0x1201FC, 0x1201FF, NOTHING, LATCH }, END };
#define NSLASHER_FIELDS FGHTHIST_FIELDS, { 0x163000, 0x16309F, FADER, FADER }, \
	{ 0x164000, 0x16400B, NOTHING, OWN }, { 0x168000, 0x169FFF, MEMORY, COLORS }, { 0x16C008, 0x16C00B, NOTHING, SHOW_COLORS }, { 0x170000, 0x171FFF, MEMORY, SPRITES }, \
	{ 0x174010, 0x174013, NOTHING, SHOW }, { 0x178000, 0x179FFF, MEMORY, SPRITES + 1 }, { 0x17C010, 0x17C013, NOTHING, SHOW + 1 }
static const struct Place nslasherPlaces[] = { NSLASHER_FIELDS, { 0x150000, 0x150003, NOTHING, SETTINGS }, END };
static const struct Place tattassPlaces[] = { NSLASHER_FIELDS, { 0x150000, 0x150003, NOTHING, OWN }, { 0x162000, 0x162FFF, MEMORY, MEMORY }, END };

// The banks of tiles, from four of a control word's bits
static uint32_t bankSimpl156(unsigned bits) {
	return (bits & 0x70) << 8;
}
static uint32_t bankBackfire(unsigned bits) {
	return ((bits & 0x10) | (bits & 0x40) >> 1 | (bits & 0x20) << 1) << 8;
}
static uint32_t bankCaptaven(unsigned bits) {
	return (bits & 0x20) << 9;
}
static uint32_t bankNslasher(unsigned bits) {
	return (bits & 0xF0) << 8;
}
static uint32_t bankDragngun(unsigned bits) {
	return (bits & 0xE0) << 7;
}
static void tileCaptaven(uint32_t* code, unsigned* color) {  // with eight planes, a tile's color has two bits more of its number
	*code |= (*color & 3) << 12, *color >>= 2;
}

static const struct DecoPlace hucPlaces[] = { { 0x110000, 0x110001, DECO_OPM }, { 0x120000, 0x120001, DECO_OKI }, { 0x130000, 0x130001, DECO_OKI_2 },
	{ 0x140000, 0x140001, DECO_LATCH } };
static const struct DecoPlace z80Places[] = { { 0xA000, 0xA001, DECO_OPM }, { 0xB000, 0xB000, DECO_OKI }, { 0xC000, 0xC000, DECO_OKI_2 }, { 0xD000, 0xD000, DECO_LATCH } };
static void soundPins(uint8_t pins) {
	for (unsigned i = 0; i < 2; i++) {
		decoSoundOkiBank(i, (pins >> i & 1) * OKI_BANK_SIZE);
	}
}
enum { SOUND_XTAL = 32220000 };
#define PLACES(list) .places = list, .count = sizeof(list) / sizeof(list[0])
#define SOUND_CHIPS .opm = SOUND_XTAL / 9, .oki = { SOUND_XTAL / 32, SOUND_XTAL / 16 }, .stereo = true, .opmAsks = true, .latchIrq = true, .pins = soundPins
#define HUC_SOUND .cpu = DECO_6280, .hertz = SOUND_XTAL / 12, .ramFrom = 0x1F0000, .ramSize = 0x2000, PLACES(hucPlaces), SOUND_CHIPS
#define Z80_SOUND .cpu = DECO_Z80, .hertz = SOUND_XTAL / 9, .portsProgram = true, .ramFrom = 0x8000, .ramSize = 0x800, PLACES(z80Places), SOUND_CHIPS
static const struct DecoSound simpl156Sound = { .cpu = DECO_NOBODY, .oki = { 1000000, 2000000 }, .okiGain = { 0.60, 0.20 } };
static const struct DecoSound mitchellSound = { .cpu = DECO_NOBODY, .oki = { 1000000, 1000000 }, .okiGain = { 0.60, 0.20 } };
static const struct DecoSound hvysmshSound = { .cpu = DECO_NOBODY, .oki = { 1000000, 2000000 }, .okiGain = { 1.0, 0.35 } };
static const struct DecoSound captavenSound = { HUC_SOUND, .opmGain = 0.42, .okiGain = { 1.0, 0.35 } };
static const struct DecoSound dragngunSound = { .cpu = DECO_6280, .hertz = SOUND_XTAL / 12, .ramFrom = 0x1F0000, .ramSize = 0x2000, PLACES(hucPlaces),
	.opm = SOUND_XTAL / 9, .oki = { SOUND_XTAL / 32, SOUND_XTAL / 16, SOUND_XTAL / 32 }, .stereo = true, .opmAsks = true, .latchIrq = true, .pins = soundPins,
	.opmGain = 0.42, .okiGain = { 1.0, 0.35, 1.0 } };
static const struct DecoSound fghthistuSound = { Z80_SOUND, .opmGain = 0.40, .okiGain = { 1.0, 0.35 } };
static const struct DecoSound nslasherSound = { Z80_SOUND, .opmGain = 0.40, .okiGain = { 0.80, 0.10 } };
static const struct DecoSound nslasheruSound = { HUC_SOUND, .opmGain = 0.40, .okiGain = { 0.80, 0.10 } };

// Memories as the boards are wired: a chip for samples whose lowest address line is its line 20
static void afterSimpl156(void) {
	decoSamplesUnlace(arcMemory("okimusic"));
}
static void afterHvysmsh(void) {
	decoSamplesUnlace(arcMemory("oki2"));
}
static void afterYmz(void) {
	decoSamplesUnlace(arcMemory("ymz"));
}
static void prepareNslasher(void) {        // the middle two quarters of the tiles change places
	enum { QUARTER = 0x80000 };
	static const char* const tags[] = { "tiles1", "tiles2" };
	for (unsigned i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
		struct ArcMemory* const m = arcMemory(tags[i]);
		for (uint32_t at = QUARTER; m && m->size >= 4 * QUARTER && at < 2 * QUARTER; at++) {
			uint8_t const byte = m->data[at];
			m->data[at] = m->data[at + QUARTER], m->data[at + QUARTER] = byte;
		}
	}
}
// The board shows films with an Intel DVI processor, which nobody has emulated yet. At its start the program tries that processor out, in a routine at
// 0EE000, and doesn't go on before it has answered: the call is taken out.
static void filmTestLeaveOut(void) {
	enum { CALL = 0xEB000000, KIND = 0xFF000000, NOTHING_DONE = 0xE1A00000, TEST = 0xEE000, AHEAD = 8 };  // (a branch counts from two instructions on)
	static const uint32_t places[] = { 0x1A1B4, 0x1B32C };
	struct ArcMemory* const program = arcMemory("maincpu");
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		uint8_t* const at = program->data + places[i];
		uint32_t const word = at[0] | at[1] << 8 | at[2] << 16 | (uint32_t) at[3] << 24;
		if (word == ((CALL & KIND) | (TEST - AHEAD - places[i]) >> 2)) {
			at[0] = NOTHING_DONE & 0xFF, at[1] = NOTHING_DONE >> 8 & 0xFF, at[2] = NOTHING_DONE >> 16 & 0xFF, at[3] = NOTHING_DONE >> 24;
		}
	}
}

static void afterDragngun(void) {
	filmTestLeaveOut();
	enum { CHARACTERS = 0x10000, FIRST = 0x80000, SECOND = 0x110000 };
	const struct ArcMemory* const from = arcMemory("tiles1");
	struct ArcMemory *const to = arcMemory("tiles2"), *const zoom = arcMemory("c355spr");
	if (from && to && from->size >= 2 * CHARACTERS && to->size >= SECOND + CHARACTERS) {  // the characters are among the second playfield's tiles too
		memcpy(to->data + FIRST, from->data, CHARACTERS);
		memcpy(to->data + SECOND, from->data + CHARACTERS, CHARACTERS);
	}
	for (size_t i = 0; zoom && i < zoom->size / 2; i++) {  // two dots in a byte: the sprites of the upper halves, and then those of the lower ones
		uint8_t const byte = zoom->data[i];
		zoom->data[i + zoom->size / 2] = byte & 15, zoom->data[i] = byte >> 4;
	}
}

#define FIELD(s, l, c, b) { .small = s, .large = l, .smallColors = c, .largeColors = c, .mask = 15, .bank = b }
#define FIELD_8(b, t) { .small = NO_SET, .large = 2, .largeColors = 0x400, .mask = 3, .bank = b, .tile = t }
#define SIMPL156_BOARD .hertz = CRYSTAL, .refresh = 58, .blank = 800, .open = 0xFFFFFFFF, .ports = { "IN0", "IN1" }, .blankHigh = { 0x80 }, .eepromBit = 0x100, \
	.eepromLines = 4, .banked = true, .asks = HELD, .tiles = { { "tiles", SMALL }, { "tiles", LARGE }, { NULL, DECO_NO_TILES }, { "sprites", LARGE } }, \
	.fields = { FIELD(0, 1, 0, bankSimpl156), FIELD(0, 1, 0x100, bankSimpl156) }, .lists = 1, .drawn = 0x500, .opposite = true, .hues = FIVE_BITS, .line = lineSimpl156, \
	.crypts = { { "tiles", DECO_56 } }, .encrypted = true, .ones = true, .after = afterSimpl156, .samples = { "okisfx", "okimusic" }
#define HVYSMSH_BOARD .hertz = CRYSTAL, .refresh = 58, .blank = 529, .ports = { "INPUTS" }, .eepromBit = 0x01000000, .asks = HELD, \
	.tiles = { { "tiles", SMALL }, { "tiles", LARGE }, { NULL, DECO_NO_TILES }, { "sprites", LARGE } }, \
	.fields = { FIELD(0, 1, 0, bankSimpl156), FIELD(0, 1, 0x100, bankSimpl156) }, .lists = 1, .drawn = 0x800, .opposite = true, .line = lineHvysmsh, \
	.crypts = { { "tiles", DECO_56 } }, .encrypted = true
#define FGHTHIST_BOARD .hertz = CRYSTAL / 4, .eepromLines = 4, .ordered = true, .loud = true, .asks = KEPT, \
	.fields = { FIELD(0, 1, 0, bankBackfire), FIELD(0, 1, 0x100, bankBackfire), FIELD(0, 2, 0x200, bankBackfire), FIELD(0, 2, 0x300, bankBackfire) }, \
	.tiles = { { "tiles1", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, { "sprites1", LARGE } }, .lists = 1, .drawn = 0x800, .buffered = true, .opposite = true, \
	.colorsLater = true, .line = lineFghthist, .guard = { .crossed = true, .wires = DECO146_WOVEN, .port = guardPort }, .samples = { "oki1", "oki2" }, \
	.crypts = { { "tiles1", DECO_56 }, { "tiles2", DECO_74 } }
#define FGHTHIST_PORTS .ports = { "IN0", "IN1" }, .blankHigh = { 0, 0x10 }, .guarded = { 0, THE_EEPROM, 1 }
#define NSLASHER_BOARD .hertz = CRYSTAL / 4, .beside = 0xFFFF, .asks = KEPT, \
	.fields = { { 0, 1, 0x800, 0, 15, false, bankNslasher, NULL }, { 0, 1, 0x900, 0x100, 15, false, bankNslasher, NULL }, \
		{ 0, 2, 0xA00, 0x200, 15, false, bankNslasher, NULL }, { 0, 2, 0xB00, 0x300, 15, false, bankNslasher, NULL } }, \
	.tiles = { { "tiles1", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, { "sprites1", DECO_LARGE_5_BYTES }, { "sprites2", LARGE } }, .lists = 2, .drawn = 0x800, \
	.buffered = true, .opposite = true, .hues = FADED, .colorsLater = true, .guard = { .is104 = true, .wires = DECO146_WOVEN, .port = guardPort }, \
	.prepare = prepareNslasher
#define NSLASHER_SOUND .samples = { "oki1", "oki2" }, .eepromLines = 4, .ordered = true, .loud = true, .places = nslasherPlaces, .line = lineNslasher, \
	.write = nslasherWrite, .crypts = { { "tiles1", DECO_56 }, { "tiles2", DECO_74 } }, .encrypted = true
static const struct Machine machines[] = {
	{ .name = "joemacr", SIMPL156_BOARD, .places = joemacrPlaces, .sound = &simpl156Sound },
	{ .name = "chainrec", SIMPL156_BOARD, .places = chainrecPlaces, .sound = &simpl156Sound },
	{ .name = "magdrop", SIMPL156_BOARD, .places = magdropPlaces, .sound = &simpl156Sound },
	{ .name = "magdropp", SIMPL156_BOARD, .places = magdroppPlaces, .sound = &simpl156Sound },
	{ .name = "mitchell156", SIMPL156_BOARD, .places = mitchellPlaces, .sound = &mitchellSound },
	{ .name = "hvysmsh", HVYSMSH_BOARD, .places = hvysmshPlaces, .blankHigh = { 0x00100000 }, .eepromLines = 4, .banked = true, .hues = LONGS, .after = afterHvysmsh,
		.sound = &hvysmshSound, .samples = { "oki1", "oki2" } },
	{ .name = "wcvol95", HVYSMSH_BOARD, .places = wcvol95Places, .blankLow = { 0x00100000 }, .hues = FIVE_BITS, .after = afterYmz, .read = ymzRead, .write = ymzWrite },
	{ .name = "backfire", .hertz = CRYSTAL / 4, .refresh = 60, .blank = 2500, .places = backfirePlaces, .ports = { "IN0", "IN1", "PADDLE0", "PADDLE1" },
		.blankHigh = { 0x00500000 }, .eepromBit = 0x01000000, .asks = KEPT,
		.tiles = { { "tiles1", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE }, { "sprites1", LARGE }, { "sprites2", LARGE } },
		.fields = { FIELD(0, 1, 0, bankBackfire), FIELD(0, 1, 0x400, bankBackfire), FIELD(NO_SET, 2, 0x100, bankBackfire), FIELD(NO_SET, 2, 0x500, bankBackfire) },
		.lists = 2, .drawn = 0x800, .opposite = true, .hues = FIVE_BITS, .screens = true, .line = lineBackfire,
		.crypts = { { "tiles1", DECO_56 }, { "tiles2", DECO_56 } }, .encrypted = true, .after = afterYmz, .read = backfireRead, .write = ymzWrite },
	{ .name = "captaven", .hertz = CRYSTAL / 4, .places = captavenPlaces, .ports = { "IN0", "SYSTEM", "IN1", "DSW1", "DSW2", "DSW3" }, .guarded = { 0, 1, 2 }, .asks = BY_RASTER,
		.tiles = { { "tiles1", SMALL }, { "tiles1", LARGE }, { "tiles2", LARGE_8 }, { "sprites", LARGE } },
		.fields = { FIELD(0, 1, 0x200, NULL), FIELD(0, 1, 0x300, NULL), { NO_SET, 2, 0, 0x400, 3, true, bankCaptaven, tileCaptaven }, { NO_SET, 2, 0, 0, 0, true, NULL, NULL } },
		.lists = 1, .drawn = 0x400, .other = true, .buffered = true, .hues = LONGS, .line = lineCaptaven, .guard = { .wires = DECO146_STRAIGHT, .port = guardPort },
		.sound = &captavenSound, .samples = { "oki1", "oki2" }, .crypts = { { "tiles1", DECO_56 }, { "tiles2", DECO_56 } }, .read = captavenRead },
	{ .name = "dragngun", .hertz = CRYSTAL / 4, .places = dragngunPlaces, .ports = { "INPUTS", "SYSTEM", "DSW", "IN2", "LIGHT0_X", "LIGHT1_X", "LIGHT0_Y", "LIGHT1_Y" },
		.blankHigh = { 0, 0x08 }, .blankLow = { 0, 0, 0, 0x01 }, .guarded = { 0, 1, 2 }, .asks = BY_RASTER,
		.tiles = { { "tiles1", SMALL }, { "tiles2", LARGE }, { "tiles3", LARGE_8 } },
		.fields = { FIELD(0, 1, 0x200, bankNslasher), FIELD(0, 1, 0x300, bankNslasher), { NO_SET, 2, 0, 0x400, 3, false, bankDragngun, NULL }, { NO_SET, 2, 0, 0x400, 3, false, NULL, NULL } },
		.hues = LONGS, .colorsLater = true, .line = lineDragngun, .last = lastDragngun, .guard = { .wires = DECO146_BACKWARDS, .port = guardPort },
		.sound = &dragngunSound, .samples = { "oki1", "oki2", "oki3" }, .crypts = { { "tiles1", DECO_74 }, { "tiles2", DECO_74 }, { "tiles3", DECO_74 } },
		.after = afterDragngun, .read = dragngunRead, .write = dragngunWrite },
	{ .name = "fghthist", FGHTHIST_BOARD, FGHTHIST_PORTS, .places = fghthistPlaces, .sound = &captavenSound },
	{ .name = "fghthistu", FGHTHIST_BOARD, FGHTHIST_PORTS, .places = fghthistPlaces, .sound = &fghthistuSound },
	{ .name = "fghthisto", FGHTHIST_BOARD, FGHTHIST_PORTS, .places = fghthistoPlaces, .open = 0xFFFFFFFF, .beside = 0xFFFF, .sound = &captavenSound, .read = fghthistoRead },
	{ .name = "nslasher", NSLASHER_BOARD, NSLASHER_SOUND, FGHTHIST_PORTS, .sound = &nslasherSound },
	{ .name = "nslasheru", NSLASHER_BOARD, NSLASHER_SOUND, FGHTHIST_PORTS, .sound = &nslasheruSound },
	{ .name = "tattass", NSLASHER_BOARD, FGHTHIST_PORTS, .pinball = true, .places = tattassPlaces, .line = lineTattass, .write = tattassWrite,
		.crypts = { { "tiles1", DECO_56 }, { "tiles2", DECO_56 } } },
};

// Where MAME has the ARM do nothing for a while, each time that a program's loop looks whether the blank's interrupt has come: by set or machine
static const struct Idle {
	const char* name;
	uint32_t at, pc;
} idles[] = {
	{ "prtytime", 0x201AE0, 0x04F0 }, { "gangonta", 0x201AE0, 0x04F0 }, { "charlien", 0x201010, 0xC8C8 }, { "osman", 0x201010, 0x5974 }, { "candance", 0x201010, 0x5974 },
	{ "backfirea", 0x170018, 0xCEE4 }, { "backfire", 0x170018, 0xCE44 }, { "joemacr", 0x201018, 0x0284 }, { "chainrec", 0x201018, 0x02D4 }, { "magdrop", 0x201018, 0x02D4 },
	{ "magdropp", 0x201018, 0x02D4 },
};

// --- Drawing ---

static void huesMake(void) {
	const uint32_t* const from = hw.machine->colorsLater ? board.colorsShown : hw.colors;
	uint32_t const colors = hw.machine->colorsLater ? COLOR_LONGS : hw.colorCount;
	if (hw.machine->hues == FADED) {
		static uint16_t pairs[2 * COLOR_LONGS];
		for (unsigned i = 0; i < COLOR_LONGS; i++) {
			pairs[2 * i] = from[i] >> 16 & 0xFF, pairs[2 * i + 1] = (uint16_t) from[i];
		}
		decoAceColors(board.ace, pairs, deco.hues);
	}
	for (unsigned i = 0; hw.machine->hues != FADED && i < colors; i++) {
		uint32_t const five = (from[i] & 31) << 16 | (from[i] >> 5 & 31) << 8 | (from[i] >> 10 & 31);
		deco.hues[i] = hw.machine->hues == FIVE_BITS ? five << 3 | (five >> 2 & 0x070707) : (from[i] & 0xFF) << 16 | (from[i] & 0xFF00) | (from[i] >> 16 & 0xFF);
	}
	huesOld = false;
}

static void drawTo(int bottom) {
	if (arcPictureSkipped) {
		return;
	}
	const struct Machine* const m = hw.machine;
	int const to = bottom < BOTTOM ? bottom : BOTTOM;
	if (to <= drawn) {
		return;
	}
	deco.turned = board.chip[0].control[0] >> 7 & 1;
	if (huesOld) {
		huesMake();
	}
	for (unsigned n = 0; n < m->lists; n++) {
		deco52Draw(m->buffered ? board.shown[n] : board.sprites[n], m->drawn, &deco.looks[n], deco.turned != m->opposite, board.frames & 1, drawn, to, deco.sprites[n]);
	}
	for (; drawn < to; drawn++) {
		m->line(drawn, arcPicture + (size_t) (drawn - TOP) * WIDE * hw.sides);
	}
}

// --- Loading and running ---

static void clocksSet(void) {
	enum { SOUND_HERTZ = CRYSTAL / 2 };
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE;
	board.ymzClock.hertz = SOUND_HERTZ, board.ymzClock.base = BASE;
}

static void stateLoaded(void) {
	arcArm2Loaded(&board.cpu);
	deco146Loaded(&board.guard);
	clocksSet();
	board.clock.rest %= BASE, board.ymzClock.rest %= BASE;
	if (!hw.machine->sound && !hw.machine->pinball) {
		ymz280bLoaded(&board.ymz);
		arcStreamLoaded(&ymz);
	}
	board.asks &= ASKS_BLANK | ASKS_FIRST | ASKS_SECOND, board.late &= 1, board.gunPort &= 7, board.volumeCount &= 15, board.volumeFor &= 15;
	struct Keeper* const k = &board.keeper;
	k->address %= KEEPER_BYTES, k->doing = k->doing > WRITES ? LISTENS : k->doing, k->clock &= 1, k->out &= 1;
	colorsPlace();
	huesOld = true;
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	decoBsmtUnload();
	memset(&hw, 0, sizeof(hw));
}

static bool isMemory(unsigned part) {
	return part == MEMORY || part == HALF || part == COLORS || part == HALF_COLORS || (part >= MAPS && part < CONTROLS) || (part >= SPRITES && part < SHOW);
}

// Finds a place in the memory for each piece of it, and what the ARM reaches without a call: its program, and memories that fill whole pages
static bool pagesMap(const struct ArcMemory* program) {
	enum { PROGRAM = 0x100000, MORE_PROGRAM = 0x300000 };
	const struct Machine* const m = hw.machine;
	uint32_t next = 0, last = 0, work = 0;
	unsigned count = 0;
	arcArm2Map(&bus, 0, (uint32_t) (program->size < PROGRAM ? program->size : PROGRAM) - 1, program->data, NULL);
	if (program->size >= 2 * PROGRAM) {
		arcArm2Map(&bus, MORE_PROGRAM, MORE_PROGRAM + PROGRAM - 1, program->data + PROGRAM, NULL);
	}
	for (const struct Place* p = m->places; p->to; p++, count++) {
		bool const again = p->read == SAME;
		uint32_t const size = p->to - p->from + 1;
		if (count >= PLACES || (!again && !isMemory(p->write))) {
			continue;
		}
		if (!again) {
			last = next, next += (size + PIECE - 1) / PIECE * PIECE / 4;
			if (next > MEMORY_LONGS) {
				return false;
			}
		}
		hw.at[count] = last;
		uint32_t* const at = &board.memory[last];
		if (!((p->from | size) & (ARC_ARM2_PAGE - 1)) && p->to < ARC_ARM2_TOP) {
			arcArm2Map(&bus, p->from, p->to, at, p->write == MEMORY || p->write == SAME ? at : NULL);
		}
		if ((p->write == MEMORY || p->write == HALF) && size > work) {  // the longest is the work RAM
			work = size;
			arcWork = (struct ArcWork) { (uint8_t*) at, size, p->from };
		}
		if (p->write == COLORS || p->write == HALF_COLORS) {
			hw.colors = at, hw.colorCount = size / 4;
		}
		if (p->from == 0x220000) {
			hw.zoomList = at;
		}
	}
	for (unsigned page = 0; page <= ARC_ARM2_PAGES; page++) {
		uint32_t const from = page * ARC_ARM2_PAGE, to = page < ARC_ARM2_PAGES ? from + ARC_ARM2_PAGE - 1 : UINT32_MAX;
		unsigned n = 0;
		while (n < count && (m->places[n].to < from || m->places[n].from > to)) {
			n++;
		}
		*(page < ARC_ARM2_PAGES ? &hw.first[page] : &hw.high) = (uint8_t) n;
	}
	return count < PLACES;
}

// For the comparison with MAME: the first part of the work RAM, the first list of sprites, the four maps, the colors, and the first map's lines
static void watch(void) {
	static uint8_t nothing[PIECE];
	enum { RAM_SIZE = 0x8000, LINES_SIZE = 0x1000, FIRST_MAP = 2, THE_COLORS = 6, THE_LINES = 7 };
	arcWatched[0] = (struct ArcWork) { arcWork.data, RAM_SIZE, arcWork.address };
	for (unsigned i = 1; i < ARC_WATCHED; i++) {
		arcWatched[i] = (struct ArcWork) { nothing, i == THE_LINES ? LINES_SIZE : PIECE, 0 };
	}
	unsigned count = 0;
	for (const struct Place* p = hw.machine->places; p->to; p++, count++) {
		unsigned const kind = p->write < MAPS ? p->write : p->write & ~7u, n = p->write & 7;
		unsigned const i = kind == SPRITES && !n ? 1 : kind == MAPS ? FIRST_MAP + n : kind == COLORS || kind == HALF_COLORS ? THE_COLORS
			: (kind == ROWS || kind == WIDE_ROWS) && !n ? THE_LINES : 0;
		if (i) {
			arcWatched[i].data = (uint8_t*) &board.memory[hw.at[count]];
		}
	}
	if (hw.zoomList) {
		arcWatched[1].data = (uint8_t*) hw.zoomList;
	}
}

static void idleFind(void) {
	for (unsigned i = 0; arcMameLike && !hw.idleAt && i < 2; i++) {
		for (unsigned k = 0; k < sizeof(idles) / sizeof(idles[0]) && !hw.idleAt; k++) {
			if (!strcmp(idles[k].name, i ? arcGame.set->machine : arcGame.wiredAs->name)) {
				hw.idleAt = idles[k].at, hw.idlePc = idles[k].pc;
			}
		}
	}
	if (hw.idleAt) {                       // that page is read by calls
		uint32_t const page = hw.idleAt & ~(uint32_t) (ARC_ARM2_PAGE - 1);
		arcArm2Map(&bus, page, page + ARC_ARM2_PAGE - 1, NULL, bus.write[page / ARC_ARM2_PAGE]);
	}
}

static void mode(void) {                   // backfire: both screens side by side, or one of them. (MAME's script looks at the first)
	bool const two = hw.machine->screens && !arcMameLike;
	hw.firstSide = two && arcScreens == ARC_SCREENS_SECOND, hw.sides = two && arcScreens == ARC_SCREENS_ALL ? 2 : 1;
	arcOutput.width = (int) (WIDE * hw.sides), arcOutput.aspect = 4.0 / 3.0 * hw.sides;
}

static bool soundLoad(char* problem, size_t size) {
	const struct Machine* const m = hw.machine;
	if (m->pinball) {
		return decoBsmtLoad(BASE, problem, size);
	}
	if (m->sound) {
		struct DecoSound sound = *m->sound;
		const struct ArcMemory* const program = arcMemory("audiocpu");
		for (unsigned i = 0; i < DECO_OKIS; i++) {
			sound.samples[i] = m->samples[i] ? arcMemory(m->samples[i]) : NULL;
		}
		sound.program = program ? program->data : NULL;
		decoSoundLoad(&sound, BASE);
		return true;
	}
	const struct ArcMemory* const samples = arcMemory("ymz");
	hw.samples = (struct Ymz280bRom) { samples ? samples->data : NULL, samples ? (uint32_t) samples->size : 0, NULL };
	arcOutput.soundRate = (double) CRYSTAL / 2 / YMZ280B_SAMPLE;
	arcStreamSet(&ymz, 1.0, 1.0, YMZ280B_GAIN);
	arcStreamPart(&ymz);
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory *const program = arcMemory("maincpu"), *const soundProgram = arcMemory("audiocpu");
	bool good = m && program && program->size >= 0x80000 && (!m->sound || m->sound->cpu == DECO_NOBODY || (soundProgram && soundProgram->size >= 0x10000));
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
	if (good && m->encrypted) {
		deco156Decrypt(program);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = longRead, bus.writeOther = longWrite, bus.acknowledge = acknowledge;
	if (!good || !pagesMap(program)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	idleFind();
	for (unsigned i = 0; i < PORT_COUNT; i++) {
		hw.port[i] = arcPort(m->ports[i] ? m->ports[i] : "");
	}

	deco.chips = board.chip, deco.width = WIDE;
	for (unsigned i = 0; i < 4; i++) {
		const struct Field* const f = &m->fields[i];
		deco.look[i] = (struct Deco16Look) { .small = f->small == NO_SET ? NULL : &hw.tiles[f->small], .large = f->large == NO_SET ? NULL : &hw.tiles[f->large],
			.smallColors = f->smallColors, .largeColors = f->largeColors, .mask = f->mask, .planes = f->large != NO_SET && m->tiles[f->large].kind == LARGE_8 ? 8 : 4,
			.narrow = f->narrow, .rows = i & 1, .bank = f->bank, .tile = f->tile };
	}
	for (unsigned i = 0; i < 2; i++) {
		deco.looks[i] = (struct Deco52Look) { .tiles = &hw.tiles[SPRITE_TILES + i], .width = WIDE, .other = m->other };
	}
	const struct ArcMemory* const zoom = arcMemory("c355spr");
	if (zoom) {
		enum { TILE_DOTS = 256, COLORS_OF_SPRITES = 32 };
		hw.zoom = (struct C355) { .read = zoomRead, .tile = zoomTile, .priority = zoomPriority, .dots = zoom->data, .tiles = (uint32_t) (zoom->size / TILE_DOTS), .clear = 15,
			.colors = COLORS_OF_SPRITES, .step = 16, .cut = true, .right = WIDE - 1, .top = TOP, .bottom = BOTTOM - 1, .width = WIDE };
	}
	hw.films = arcMemory("dvi");

	hw.lines = LINES, hw.length = LINES * LINE * TICKS_DOT, hw.blank = (LINES - HEIGHT) * LINE * TICKS_DOT;
	if (arcMameLike && m->refresh > 0) {
		double const exact = BASE / m->refresh;
		hw.lines = MAME_LINES, hw.length = (uint32_t) exact, hw.remainder = partOfTick(exact);
		hw.blank = (uint32_t) m->blank * (BASE / MICRO);
	}
	arcOutput.height = HEIGHT;
	arcOutput.frameRate = arcMameLike && m->refresh > 0 ? m->refresh : (double) BASE / hw.length;
	mode();

	watch();
	arcStatePart(&board, sizeof(board), stateLoaded);
	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first) {
		memcpy(eeprom.data, first->data, first->size < sizeof(eeprom.data) ? first->size : sizeof(eeprom.data));
	}
	if (m->pinball) {
		memset(kept, 0xFF, sizeof(kept));
		if (first) {
			memcpy(kept, first->data, first->size < sizeof(kept) ? first->size : sizeof(kept));
		}
		arcKept = (struct ArcKept) { kept, sizeof(kept) };
	} else if (m->eepromBit || m->eepromLines || m->last) {
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	}
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), eepromStateLoaded);
	if (!soundLoad(problem, size)) {
		unload();
		return false;
	}
	return true;
}

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	unsigned count = 0;
	for (const struct Place* p = m->places; p->to; p++, count++) {  // what isn't there of the narrower memories reads as ones
		unsigned const kind = p->write < MAPS ? p->write : p->write & ~7u;
		bool const narrow = kind == HALF || kind == MAPS || kind == ROWS || kind == SPRITES;
		for (uint32_t i = 0; narrow && p->read != SAME && i < (p->to - p->from + 1) / 4; i++) {
			board.memory[hw.at[count] + i] = kind == SPRITES && m->ones ? 0xFFFFFFFF : 0xFFFF0000;
		}
		for (uint32_t i = 0; kind == HALF_COLORS && i < hw.colorCount; i++) {
			board.memory[hw.at[count] + i] = m->open & 0xFFFF0000;
		}
	}
	if (m->ones) {
		memset(board.sprites, 0xFF, sizeof(board.sprites));
	}
	deco146Power(&board.guard);
	arcArm2Power(&board.cpu);
	eepromPower(&eeprom, true);
	board.fieldColors = 2 | 3 << 3;
	board.noise = 0x9D14ABD7;
	colorsPlace();
	if (m->pinball) {
		decoBsmtPower();
	} else if (m->sound) {
		decoSoundPower();
	} else {
		ymz280bPower(&board.ymz);
	}
	if (m->last) {
		loudnessShow(0);                   // (silent until the program says how loud)
	}
	huesOld = true;
	board.late = arcMameLike;              // (MAME's screens start at a blank that nobody is told of)
}

static void runTo(uint64_t ticks) {
	arcArm2Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
}

static void frame(void) {
	const struct Machine* const m = hw.machine;
	uint64_t const rest = board.rest + hw.remainder;
	clocksSet();
	hw.ticks = hw.length + (uint32_t) (rest >> 32), board.rest = (uint32_t) rest;
	drawn = TOP;
	if (!board.late) {
		ask(board.asks | ASKS_BLANK);
	}
	board.late = 0;
	if (m->asks == HELD) {
		runTo(hw.blank);
		ask(0);
	}
	for (int line = TOP; m->asks == BY_RASTER && line < BOTTOM; line++) {
		runTo((uint64_t) hw.ticks * (unsigned) (line + (int) hw.lines - BOTTOM) / hw.lines);
		if (board.rasterLine == line && !(board.raster & RASTER_OFF)) {
			ask(board.asks | (board.raster & RASTER_WHICH ? ASKS_SECOND : ASKS_FIRST));
		}
	}
	runTo(hw.ticks);
	drawTo(BOTTOM);
	if (m->last) {
		m->last();
	}
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	if (m->pinball) {
		arcSoundFinish(sums, decoBsmtFrame(hw.ticks, sums));
	} else if (m->sound) {
		arcSoundFinish(sums, decoSoundFrame(hw.ticks, sums));
	} else {
		ymzTo(hw.ticks);
		ymz280bFrame(&board.ymz, arcClockFrame(&board.ymzClock, hw.ticks));
		unsigned const n = ymz.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&ymz, sums, n);
		arcSoundFinish(sums, n);
	}
	eepromFrame(&eeprom, microseconds(hw.ticks));
	board.adc.done -= board.adc.busy ? (int64_t) hw.ticks : 0;
	arcArm2Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
}

const struct ArcBoard decoarmBoard = { "Data East's boards of 1991 to 1996 with an ARM", load, unload, power, frame, mode };
