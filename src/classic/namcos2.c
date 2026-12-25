/* Copyright (c) K.Wilkins, David Haywood, Phil Stroffolino, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcos2.cpp, namcos2.h, namcos2_m.cpp, namcos2_v.cpp, namcos2_sprite.cpp, namcos2_roz.cpp, namco65.cpp, namco68.cpp,
 * namco_c148.cpp and namco_c139.cpp (BSD-3-Clause). */

// Namco's System 2: two 68000s that share a picture, each with a C148 that asks it for its attention with the levels that the program chooses, a 6809
// for the YM2151 and the C140, and a C65 (an HD63705) or a C68 (an M37450) for the switches. What there is besides the six maps differs: sprites and
// a field that turns, a road, the C355's sprites, or two fields of the C169. Most games ask a chip of their own for numbers.

#include "namcos2.h"
#include "namcoroad.h"
#include "namcoroz.h"
#include "namcovideo.h"
#include "turns.h"
#include "../c140.h"
#include "../c355.h"
#include "../cpu37450.h"
#include "../cpu63705.h"
#include "../cpu6809.h"
#include "../sets.h"
#include "../tiles.h"
#include "../ym2151.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAIN, SLAVE, MAINS, SOUND = MAINS, INPUTS, CPUS };
enum {
	SECOND = 49152000, LINE = 384 * 8, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224, UNSEEN = LINES - HEIGHT,
	COLUMN = 73, SEEN = 16,                                          // the first column and line seen, as the C116 counts
	MAIN_CYCLE = 4, SOUND_CYCLE = 24, C65_CYCLE = 96, C68_CYCLE = 24,
	CALLS = SECOND / 120, MIXED = SECOND / 50,                       // from one interrupt of the 6809 to the next; MAME: when it mixes its sound
	FM_HERTZ = 3579545, VOICE = 2304, MAME_VOICES = 21333,           // units to a sample of the C140's, and MAME's samples a second
	SAMPLE = 1024, SAMPLES = FRAME / SAMPLE,
	SHORT = SECOND / 96000,                                          // MAME: the longest turn on one of the boards
	SWITCHES_READ = 200, BLANK_ASKS = 240,                           // lines at whose start the switches are read, and the 68000s told of the blank
	ACCESS = 5,                                                      // the 6809's cycles up to where it reads or writes
	ROM = 0x40000, DATA = 0x200000, DATA_AT = 0x200000, RAM = 0x10000, SLAVE_RAM = 0x40000, KEPT = 0x2000, SHARED = 0x800, SOUND_RAM = 0x2000,
	SOUND_BANK = 0x4000, LINK = 0x4000, C355_RAM = 0x14200, REGISTERS = 0x1800, SHAPES = 128, SIDE = 32,
	FIELD_WORDS = 0x10000, C169_WORDS = 0x8000, FIELD_SIDE = 2048, C65_ROM = 0x2000, C68_ROM = 0x8000, OUTSIDE = 0x8000,
	CLEAR = 0xFF, SHADOW = 0xFFE, DARK = 0x800, NOTHING = 0xFFFF,
};

// --- The boards ---

enum Kind { PLAIN, RACES, GUNS, FLIES, RIDES };   // namcos2's own board, finallap's, sgunner's, metlhawk's, and suzuka8h's
static const struct Machine {
	char name[12];
	enum Kind kind;
	bool isC68, isFirst;                          // the later chip for the switches; and how finallap's shapes are numbered
	bool isLater;                                 // the maps' tiles are numbered as finalap2 has them
	bool fields;                                  // it has a C169
	bool isShort;
	double voices, tones;                         // how loud the C140 and the YM2151 are
} machines[] = {
	{ "base", PLAIN, false, false, false, false, false, .75, .80 }, { "base2", PLAIN, false, false, false, false, false, 1.0, .80 },
	{ "assaultp", PLAIN, false, false, false, false, true, 1.0, .80 }, { "base3", PLAIN, false, false, false, false, false, .45, 1.0 },
	{ "base_c68", PLAIN, true, false, false, false, false, .75, .80 }, { "finallap", RACES, false, true, false, false, false, .75, .80 },
	{ "base_fl", RACES, false, false, false, false, false, .75, .80 }, { "finalap2", RACES, false, false, true, false, false, .75, .80 },
	{ "finalap3", RACES, true, false, true, false, false, .75, .80 }, { "sgunner", GUNS, false, false, false, false, false, .75, .80 },
	{ "sgunner2", GUNS, true, false, false, false, false, .75, .80 }, { "metlhawk", FLIES, false, false, false, true, false, 1.0, .80 },
	{ "suzuka8h", RIDES, true, false, false, false, false, .75, .80 }, { "luckywld", RIDES, true, false, false, true, false, .75, .80 },
};

enum { ANY = -1, SENT = -2, ONCE = -3 };          // a random number, and those that depend on what the program has sent
static const struct Key {
	char init[12];
	int32_t answers[8];
} keys[] = {
	{ "ordyne", { ANY, ANY, 0x1001, 1, 0x110, 0x10, 0xB0, 0xB0 } }, { "sgunner2", { ANY, ANY, ANY, ANY, 0x15A, ANY, ANY, ANY } },
	{ "mirninja", { ANY, ANY, ANY, ANY, ANY, ANY, ANY, 0xB1 } }, { "phelios", { 0xF0, 0xFF0, 0xB2, 0xB2, 0xF, 0xF00F, ANY, 0xB2 } },
	{ "dirtfoxj", { ANY, 0xB4, ANY, ANY, ANY, ANY, ANY, ANY } }, { "finehour", { ANY, ANY, ANY, ANY, ANY, ANY, ANY, 0xBC } },
	{ "burnforc", { ANY, 0xBD, ANY, ANY, ANY, ANY, ANY, ANY } }, { "marvland", { 0x10, 0x110, ANY, ANY, 0xBE, ANY, 0x1001, SENT } },
	{ "dsaber", { ANY, ANY, 0xC0, ANY, ANY, ANY, ANY, ANY } }, { "dsaberj", { ANY, ANY, 0xC0, ANY, ANY, ANY, ANY, ANY } },
	{ "rthun2", { ANY, ANY, 0, ANY, ONCE, ANY, ANY, ONCE } }, { "rthun2j", { ANY, ANY, 0, ANY, ONCE, ANY, ANY, ONCE } },
	{ "cosmogng", { ANY, ANY, ANY, 0x14A, ANY, ANY, ANY, ANY } }, { "sws", { ANY, ANY, ANY, ANY, 0x142, ANY, ANY, ANY } },
	{ "sws92", { ANY, ANY, ANY, 0x14B, ANY, ANY, ANY, ANY } }, { "sws92g", { ANY, ANY, ANY, 0x14C, ANY, ANY, ANY, ANY } },
	{ "sws93", { ANY, ANY, ANY, 0x14E, ANY, ANY, ANY, ANY } }, { "suzuk8h2", { ANY, ANY, 0, 0x14D, ANY, ANY, ANY, ANY } },
	{ "gollygho", { 2, 2, 0, ANY, 0x143, ANY, ANY, ANY } }, { "bubbletr", { 2, 2, 0, ANY, 0x141, ANY, ANY, ANY } },
	{ "", { ANY, ANY, ANY, ANY, ANY, ANY, ANY, ANY } },
};

enum Asks { CALL, EXTERNAL, PLACE, LINKED, BLANK, ASKS };             // what the C148 asks for, in the order of its registers
enum Event { CALL_MAIN, CALL_SLAVE, SOUND_HELD, SOUND_RUNS, OTHERS_HELD, OTHERS_RUN };

static struct {
	struct Arc68k mains[MAINS];
	struct Arc6809 sound;
	struct Arc63705 c65;
	struct Arc37450 c68;
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Later later;
	struct Ym2151 fm;
	struct ArcClock fmClock;
	struct C140 voices;
	struct NamcoC116 colors;
	struct NamcoC123 maps;
	int64_t calls, mixes;          // when the 6809's next interrupt and MAME's sound come
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	struct C148 {
		uint8_t levels[ASKS], bus;
		uint8_t asks, holds;       // a bit for each level that is asked for, and for those that end when they are answered
	} c148[MAINS];
	uint32_t random;               // MAME's own number
	uint16_t ram[RAM / 2], slaveRam[SLAVE_RAM / 2], link[LINK / 2], shapes[C355_RAM / 2];
	uint16_t control[NAMCO_C169_CONTROLS], places[4], shows;  // of the field that turns, of the C355's picture, and what else of the picture is chosen
	uint8_t kept[KEPT], shared[SHARED], soundRam[SOUND_RAM], registers[0x40];
	uint8_t converter, converted, level;  // the C65's converter: how it is set, whether it has an answer, and which
	uint8_t player, soundBank, sent, count, late;
	uint8_t spare[2];
} board;
static uint16_t field[FIELD_WORDS], road[NAMCO_ROAD_WORDS];           // on boards that have them

static struct {
	const struct Machine* machine;
	const int32_t* answers;
	const uint8_t *sound, *said, *inside, *shapes, *turned;            // the ROMs: the 6809's, the voices', the C68's or C65's own, the shapes' and the field's
	const uint16_t* data;
	uint8_t* chip;                 // what inside is, to be freed
	struct ArcTiles made;          // or the shapes, in dots
	uint32_t soundBanks, shapeCount, turnedCount;
	bool early, special;           // the line of an interrupt isn't in the part before it; and finalap3bl's odd word
	bool slips;                    // as MAME's
	const uint32_t *b, *c, *h, *switches, *dials[4], *levels[8];
	struct NamcoC123View maps;
	struct NamcoC169View fields;
	struct NamcoRoadView road;
	struct C355 c355;
	struct C140Wiring voices;
	struct Turns turns;
} hw;
static struct Arc68kBus buses[MAINS];
static struct Arc6809Bus soundBus;
static struct Arc63705Bus c65Bus;
static struct Arc37450Bus c68Bus;
static struct ArcStream voices, tones;
static int running = -1;           // which processor
static int64_t eventAt;            // or the time of what happens
static int line, drawn;            // the frame's next line to begin, and how much of the picture is done

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t units(void) {
	switch (running) {
	case MAIN: case SLAVE: return paced(arc68kNow()) * MAIN_CYCLE;
	case SOUND: return (board.sound.clock + ACCESS) * SOUND_CYCLE;
	case INPUTS: return hw.machine->isC68 ? board.c68.clock * C68_CYCLE : board.c65.clock * C65_CYCLE;
	default: return eventAt;
	}
}
static int64_t now(void) {
	int64_t const at = units();
	return at < 0 ? 0 : at > FRAME ? FRAME : at;
}
static void late(enum Event what) {               // it happens once the others have come as far
	laterAdd(&board.later, units(), what, 0);
	arc68kStop();
}

// --- The C148s ---

static void asksSet(unsigned n) {
	unsigned const asks = board.c148[n].asks;
	arc68kIrq(&board.mains[n], asks ? 31 - __builtin_clz(asks) : 0);
}
static void ask(unsigned n, enum Asks what, bool holds) {
	struct C148* const c = &board.c148[n];
	uint8_t const bit = (uint8_t) (1u << c->levels[what] & 0xFE);
	c->asks |= bit;
	c->holds = (uint8_t) (holds ? c->holds | bit : c->holds & ~bit);
	asksSet(n);
}
static void answered(unsigned n, unsigned level) {
	board.c148[n].asks &= (uint8_t) ~(1u << level), board.c148[n].holds &= (uint8_t) ~(1u << level);
	asksSet(n);
}
static void acknowledge(int level) {
	if (board.c148[running].holds >> level & 1) {
		answered((unsigned) running, (unsigned) level);
	}
}

static uint16_t asksRead(uint32_t at, uint16_t mask) {
	unsigned const n = (unsigned) running, what = at >> 13 & 31;     // (8 KiB for each of them)
	struct C148* const c = &board.c148[n];
	if (what >= 11 && what < 11 + ASKS) {
		answered(n, c->levels[what - 11]);
		arc68kStop();
	}
	return !(mask & 0xFF) ? 0 : what == 2 ? c->bus : what >= 3 && what < 3 + ASKS ? c->levels[what - 3] : what == 16 ? 7 : 0;
}
static void asksWrite(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned const n = (unsigned) running, what = at >> 13 & 31;
	struct C148* const c = &board.c148[n];
	if (what == 8) {
		late(n == MAIN ? CALL_SLAVE : CALL_MAIN);
	} else if (what >= 11 && what < 11 + ASKS) {
		answered(n, c->levels[what - 11]);
		arc68kStop();
	} else if (!(mask & 0xFF)) {
		return;
	} else if (what == 2) {
		c->bus = data & 7;
	} else if (what >= 3 && what < 3 + ASKS) {
		answered(n, c->levels[what - 3]);
		c->levels[what - 3] = data & 7;
		arc68kStop();
	} else if (what == 17 && n == MAIN) {
		late(data & 1 ? SOUND_RUNS : SOUND_HELD);
	} else if (what == 18 && n == MAIN) {
		late(data & 1 ? OTHERS_RUN : OTHERS_HELD);
	}
}

// --- The games' own chips ---

static uint16_t keyRead(unsigned which) {
	int32_t const answer = hw.answers[which];
	if (answer >= 0) {
		return (uint16_t) answer;
	}
	if (answer == SENT) {
		return board.sent ? 0xBE : 1;
	}
	if (answer == ONCE && board.sent) {
		board.sent = 0;
		return 0x13F;
	}
	board.random = 1664525 * board.random + 1013904223;
	return (uint16_t) (board.random >> 16);
}
static void keyWrite(unsigned which, uint16_t data) {
	if (hw.answers[which] == ONCE) {
		board.sent = data == 0x13EC ? 1 : board.sent;
	} else if (hw.answers[7] == SENT) {
		board.sent = which == 5 && data == 0x615E ? 1 : which == 6 && data == 0x1001 ? 0 : board.sent;
	}
}

static uint16_t racesRead(unsigned word) {        // finallap's, which goes through two lists
	static const uint16_t first[8] = { 0x0000, 0x0040, 0x0440, 0x2440, 0x2480, 0xA080, 0x8081, 0x8041 };
	static const uint16_t second[8] = { 0x0040, 0x0060, 0x0060, 0x0860, 0x0864, 0x08E4, 0x08E5, 0x08A5 };
	switch (word) {
	case 0: return 0x0101;
	case 1: return 0x3E55;
	case 2: return second[board.count & 7] >> 8;
	case 3: return second[board.count++ & 7] & 0xFF;
	case 0x1FFFE: return first[board.count & 7] & 0xFF00;
	case 0x1FFFF: return (uint16_t) (first[board.count++ & 7] << 8);
	default: return 0;
	}
}

// --- The 68000s' bus ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// The word at an address that isn't plain memory, or NULL: in what a board of this kind has
static uint16_t* ownWord(uint32_t at) {
	unsigned const word = at >> 1;
	switch (hw.machine->kind) {
	case PLAIN: return at >> 4 == 0xCC0000 >> 4 ? &board.control[word & 7] : at >> 1 == 0xC40000 >> 1 ? &board.shows : NULL;
	case RACES: return at >> 1 == 0x840000 >> 1 ? &board.shows : NULL;
	case FLIES: return at >> 5 == 0xD00000 >> 5 ? &board.control[word & 15] : at >> 1 == 0xE00000 >> 1 ? &board.shows : NULL;
	case GUNS: case RIDES:
		return at >= 0x800000 && at < 0x800000 + C355_RAM ? &board.shapes[(at - 0x800000) >> 1] : hw.machine->kind == GUNS ? NULL
			: at >> 3 == 0x900000 >> 3 ? &board.places[word & 3] : hw.machine->fields && at >> 5 == 0xD00000 >> 5 ? &board.control[word & 15] : NULL;
	}
	return NULL;
}
static int ownKey(uint32_t at) {                  // which of the key's words, or −1
	uint32_t const start = hw.machine->kind == PLAIN ? 0xD00000 : hw.machine->kind == GUNS ? 0xA00000 : 0xF00000;
	return hw.machine->kind == RACES || hw.machine->kind == FLIES || at < start || at >= start + (hw.machine->kind == RIDES ? 8 : 16) ? -1
		: (int) (at >> 1 & 7);
}

static uint16_t spaceRead(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFF;
	switch (at >> 16) {
	case 0x18: return running == MAIN && at < 0x180000 + 2 * KEPT ? board.kept[at >> 1 & (KEPT - 1)] : 0;
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: return asksRead(at & 0x3FFFF, mask);
	case 0x30: case 0x31: case 0x32: case 0x33: return racesRead(at >> 1 & 0x1FFFF);
	case 0x3F: return at >> 1 == 0x3FFFF0 >> 1 ? 0x4D00 : hw.data[(at - DATA_AT) >> 1];
	case 0x42: return at < 0x420040 ? board.maps.control[at >> 1 & (NAMCO_C123_CONTROLS - 1)] : 0;
	case 0x44: {
		unsigned const where = at >> 1 & (NAMCO_C116_RAM - 1), which = where & 15;
		return namcoC116IsRam(where) ? namcoC116Read(&board.colors, where) : which < 12 ? namcoC116Read(&board.colors, REGISTERS | which) : 0xFF;
	}
	case 0x46: return board.shared[at >> 1 & (SHARED - 1)];
	case 0x4A: return at >> 1 == 0x4A0000 >> 1 ? 4 : 0;
	default: break;
	}
	const uint16_t* const own = ownWord(at);
	int const key = own ? -1 : ownKey(at);
	return own ? *own : key < 0 ? 0 : keyRead((unsigned) key);
}

static void spaceWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFF;
	bool const low = mask & 0xFF;
	switch (at >> 16) {
	case 0x18:
		if (running == MAIN && at < 0x180000 + 2 * KEPT && low) {
			board.kept[at >> 1 & (KEPT - 1)] = (uint8_t) data;
		}
		return;
	case 0x1C: case 0x1D: case 0x1E: case 0x1F: asksWrite(at & 0x3FFFF, data, mask); return;
	case 0x42:
		if (at < 0x420040) {
			put(&board.maps.control[at >> 1 & (NAMCO_C123_CONTROLS - 1)], data, mask);
		}
		return;
	case 0x44:
		if (low) {
			namcoC116Write(&board.colors, at >> 1, (uint8_t) data);
		}
		return;
	case 0x46:
		if (low) {
			board.shared[at >> 1 & (SHARED - 1)] = (uint8_t) data;
		}
		return;
	default: break;
	}
	uint16_t* const own = ownWord(at);
	int const key = own ? -1 : ownKey(at);
	if (own) {
		put(own, data, mask);
		if (at >> 13 == 0x810000 >> 13 || at >> 13 == 0x814000 >> 13) {   // (two of the C355's tables are written in two places)
			put(own - (at < 0x814000 ? 0x10000 : 0x12000) / 2, data, mask);
		}
	} else if (key >= 0) {
		keyWrite((unsigned) key, data);
	}
}

static void mainsMap(void) {
	for (unsigned n = 0; n < MAINS; n++) {
		struct Arc68kBus* const b = &buses[n];
		struct ArcMemory* const program = arcMemory(n ? "slave" : "maincpu");
		arc68kMap(b, 0x000000, ROM - 1, program->data, NULL);
		arc68kMap(b, 0x100000, 0x100000 + (n ? SLAVE_RAM : RAM) - 1, n ? board.slaveRam : board.ram, n ? board.slaveRam : board.ram);
		arc68kMap(b, DATA_AT, DATA_AT + DATA - 1, hw.data, NULL);
		arc68kMap(b, 0x400000, 0x40FFFF, board.maps.ram, board.maps.ram);
		arc68kMap(b, 0x410000, 0x41FFFF, board.maps.ram, board.maps.ram);
		arc68kMap(b, 0x480000, 0x480000 + LINK - 1, board.link, board.link);
		switch (hw.machine->kind) {
		case PLAIN:
			arc68kMap(b, 0xC00000, 0xC03FFF, board.shapes, board.shapes);
			arc68kMap(b, 0xC80000, 0xC9FFFF, field, field);
			break;
		case RACES:
			arc68kMap(b, 0x300000, 0x33FFFF, NULL, NULL);
			arc68kMap(b, 0x800000, 0x80FFFF, board.shapes, board.shapes);
			arc68kMap(b, 0x880000, 0x89FFFF, road, road);
			if (hw.special) {
				arc68kMap(b, 0x3FF000, 0x3FFFFF, NULL, NULL);
			}
			break;
		case FLIES:
			arc68kMap(b, 0xC00000, 0xC03FFF, board.shapes, board.shapes);
			arc68kMap(b, 0xC40000, 0xC4FFFF, field, field);
			break;
		case GUNS: case RIDES:
			arc68kMap(b, 0x800000, 0x80FFFF, board.shapes, board.shapes);
			arc68kMap(b, 0x810000, 0x813FFF, board.shapes + 0x10000 / 2, NULL);
			if (hw.machine->kind == RIDES) {
				arc68kMap(b, 0xA00000, 0xA1FFFF, road, road);
				if (hw.machine->fields) {
					arc68kMap(b, 0xC00000, 0xC0FFFF, field, field);
				}
			}
			break;
		}
	}
}

// --- Sound ---

static void voicesTo(int64_t at) {
	c140To(&board.voices, &hw.voices, at / VOICE, &voices);
}
static uint16_t voiceRead(uint32_t at) {          // twelve bits: eight of one ROM or of another, and half a byte of a third
	uint32_t const word = at & 0x7FFFF;
	unsigned const low = at >> 20 & 1 ? 0 : hw.said[word * 2 + 1];
	return (uint16_t) (hw.said[((at >> 21 & 1) << 19 | word) * 2] << 8 | (low << (at >> 19 & 1 ? 0 : 4) & 0xF0));
}
static void voicesAsk(void) {
	board.sound.firq = c140Asks(&board.voices, units());
}

static int64_t fmCycles(int64_t at) {
	return arcCycles(&board.fmClock, (uint64_t) at);
}

static uint8_t soundRead(uint16_t at) {
	switch (at >> 12) {
	case 4: return at < 0x4002 ? ym2151Read(&board.fm, at & 1, fmCycles(now())) : 0;
	case 5: case 6:
		voicesTo(now());
		return c140Read(&board.voices, &hw.voices, at);
	default: return 0;
	}
}
static void soundBankSet(void) {
	arc6809Map(&soundBus, 0x0000, SOUND_BANK - 1, hw.sound + board.soundBank % hw.soundBanks * SOUND_BANK, NULL);
}
static void soundWrite(uint16_t at, uint8_t data) {
	if (at >> 1 == 0x4000 >> 1) {
		int64_t const cycles = fmCycles(now());
		ym2151To(&board.fm, cycles, &tones);
		ym2151Write(&board.fm, at & 1, data);
	} else if (at >> 12 == 5 || at >> 12 == 6) {
		uint8_t const before = board.sound.firq;
		voicesTo(now());
		c140Write(&board.voices, &hw.voices, at, data, units());
		voicesAsk();
		if (board.sound.firq != before) {
			arc6809Stop();
		}
	} else if (at >> 1 == 0xC000 >> 1) {
		board.soundBank = data >> 4;
		soundBankSet();
	}
}

// --- The chip for the switches ---

static uint8_t common(uint16_t at) {
	return at == 0x2000 ? (uint8_t) *hw.switches : at >> 2 == 0x3000 >> 2 ? (uint8_t) *hw.dials[at & 3] : 0;
}

static uint8_t c65Read(uint16_t at) {
	if (at >= sizeof(board.registers)) {
		return common(at);
	}
	switch (at) {
	case 0x00: return 0;
	case 0x01: return (uint8_t) *hw.b;
	case 0x02: return (uint8_t) *hw.c;
	case 0x03: {
		unsigned high = 0;
		for (unsigned i = 0; i < 8; i++) {
			high |= (*hw.levels[i] >> 7 & 1) << i;
		}
		return (uint8_t) high;
	}
	case 0x07: return (uint8_t) *hw.h;
	case 0x10:                                    // (its answer is only gone after this was read and then the answer)
		board.converted = board.converted ? 1 : 0;
		return (uint8_t) (board.converted << 7 | (board.converter & 0x3F));
	case 0x11:
		board.converted = board.converted == 1 ? 0 : board.converted;
		return board.level;
	default: return board.registers[at];
	}
}
static void c65Write(uint16_t at, uint8_t data) {
	if (at >> 11 == 0x5000 >> 11) {
		board.shared[at & (SHARED - 1)] = data;
	} else if (at == 0x10) {
		board.converter = data;
		if (data & 0x40) {
			board.converted = 2, board.level = (uint8_t) *hw.levels[data >> 2 & 7];
			if (data & 0x20) {
				arc63705Ask(&board.c65, ARC_63705_CONVERTED);
			}
		}
	} else if (at < sizeof(board.registers) && at != 0x03 && at != 0x11) {
		board.registers[at] = data;
	}
}

static uint8_t c68Read(uint16_t at) {
	if (at >> 12 == 6) {
		arc37450Pin(&board.c68, ARC_37450_INT1, false, board.c68.clock);
		return 0;
	}
	return common(at);
}
static void c68Write(uint16_t at, uint8_t data) {
	if (at >> 11 == 0x5000 >> 11) {
		board.shared[at & (SHARED - 1)] = data;
	}
}
static uint8_t c68In(unsigned port) {
	if (port == 3) {
		uint8_t const c = (uint8_t) *hw.c;
		return (uint8_t) (c << 4 | c >> 4);
	}
	if (port != 5) {
		return 0;
	}
	static const uint8_t from[8] = { 14, 0, 2, 4, 12, 10, 8, 6 };     // for one player; the other has the bit after each of them
	unsigned const all = (*hw.h & 0xFF) << 8 | (*hw.b & 0xFF);
	unsigned value = 0;
	for (unsigned i = 0; i < 8; i++) {
		value |= (all >> (from[i] + !board.player) & 1) << i;
	}
	return (uint8_t) value;
}
static void c68Out(unsigned port, uint8_t data) {
	if (port == 3) {
		board.player = data >> 7;
	}
}
static uint8_t c68Level(unsigned input) {
	return (uint8_t) *hw.levels[input & 7];
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT], objects[WIDTH * HEIGHT];
static uint8_t layers[WIDTH * HEIGHT];            // which layer each dot is of
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static uint32_t tileOf(uint16_t code) {
	return (code >> 11 & 7u) << 13 | (code >> 14 & 3u) << 11 | (code & 0x7FFu);
}
static uint32_t tileLater(uint16_t code) {
	return (code >> 11 & 7u) << 12 | (code >> 14 & 1u) << 11 | (code & 0x7FFu);
}
static uint32_t turnedFlies(uint16_t code, unsigned which) {
	(void) which;
	return (code >> 9 & 7u) << 10 | (code >> 12 & 1u) << 9 | (code & 0x1FFu);
}
static uint32_t turnedRides(uint16_t code, unsigned which) {
	(void) which;
	unsigned const tile = (code >> 12 & 3u) << 9 | (code & 0x1FFu), part = code >> 9 & 7;
	return part == 0 ? tile + 0x1C00 : part == 1 ? tile | 0x800 : tile;
}

// The C102: a field of 2048 by 2048 dots, turned, tilted and as large as the program likes
static void fieldDraw(struct ArcCanvas* c, uint8_t mark) {
	const int16_t* const w = (const int16_t*) board.control;
	uint16_t const how = board.control[7], color = board.shows & 0x0F00;
	uint32_t const side = how == 0x44EE ? 256 : FIELD_SIDE;
	bool const again = how != 0x4488 && how != 0x44CC && how != 0x44EE;
	enum { AHEAD = 38 };                          // dots of the picture between where its numbers count from and what is seen
	uint32_t const startX = (uint32_t) (w[4] * 16 + AHEAD * w[0]) << 8, startY = (uint32_t) (w[5] * 16 + AHEAD * w[1]) << 8;
	uint32_t const acrossX = (uint32_t) w[0] << 8, acrossY = (uint32_t) w[1] << 8, downX = (uint32_t) w[2] << 8, downY = (uint32_t) w[3] << 8;
	for (int y = c->top; y < c->bottom; y++) {
		uint32_t atX = startX + (uint32_t) c->left * acrossX + (uint32_t) y * downX, atY = startY + (uint32_t) c->left * acrossY + (uint32_t) y * downY;
		for (int x = c->left; x < c->right; x++, atX += acrossX, atY += acrossY) {
			uint32_t fromX = (uint32_t) ((int32_t) atX >> 16), fromY = (uint32_t) ((int32_t) atY >> 16);
			if (again) {
				fromX &= FIELD_SIDE - 1, fromY &= FIELD_SIDE - 1;
			} else if (fromX >= side || fromY >= side) {
				if (!arcMameLike || fromX != side || fromY >= side) {
					continue;
				}
				fromY += fromX == FIELD_SIDE;     // (MAME takes the dot behind the last one of a line, too, which is the next line's first)
				fromX &= FIELD_SIDE - 1;
				if (fromY == FIELD_SIDE) {
					continue;
				}
			}
			uint8_t const dot = hw.turned[(size_t) (field[(fromY >> 3) << 8 | fromX >> 3] % hw.turnedCount) * 64 + (fromY & 7) * 8 + (fromX & 7)];
			if (dot != CLEAR) {
				c->dots[y * WIDTH + x] = color + dot, layers[y * WIDTH + x] = mark;
			}
		}
	}
}

struct Shape {
	const uint8_t* dots;
	int across, down;                             // from one of its dots to the next
	int side, x, y;
	bool flipX, flipY;
	unsigned wide, high;                          // in 1/65536 of how large it is in the ROM
	uint16_t color;                               // with its priority in the upper four bits
};
static void shapeDraw(const struct ArcCanvas* c, const struct Shape* s) {
	int const wide = (int) ((s->wide * (unsigned) s->side + 0x8000) >> 16), high = (int) ((s->high * (unsigned) s->side + 0x8000) >> 16);
	if (!wide || !high) {
		return;
	}
	int const stepX = (s->side << 16) / wide, stepY = (s->side << 16) / high;
	int const left = s->x > c->left ? s->x : c->left, right = s->x + wide < c->right ? s->x + wide : c->right;
	int const top = s->y > c->top ? s->y : c->top, bottom = s->y + high < c->bottom ? s->y + high : c->bottom;
	for (int y = top; y < bottom; y++) {
		const uint8_t* const from = s->dots + ((s->flipY ? high - 1 - (y - s->y) : y - s->y) * stepY >> 16) * s->down;
		int at = (s->flipX ? wide - 1 - (left - s->x) : left - s->x) * stepX;
		for (int x = left; x < right; x++, at += s->flipX ? -stepX : stepX) {
			uint8_t const dot = from[(at >> 16) * s->across];
			if (dot != CLEAR) {
				objects[y * WIDTH + x] = (uint16_t) (s->color + dot);
			}
		}
	}
}

enum { SHAPE_X = 0x50 - 7, SHAPE_Y = 0x1FF - 0x50 + 2 };                  // where the sprites count from
static void shapesDraw(const struct ArcCanvas* c) {
	bool const isFirst = hw.machine->isFirst;
	for (unsigned i = 0; i < SHAPES; i++) {
		const uint16_t* const w = &board.shapes[(board.shows & 15u) * SHAPES * 4 + i * 4];
		bool const isBig = isFirst ? w[1] >> 13 & 1 : w[0] >> 9 & 1;
		unsigned const high = (w[0] >> 10) + 1u, wide = (w[3] >> 10) >> !isBig, code = w[1] >> 2 & (isFirst ? 0x7FFu : 0xFFFu);
		if (high == 1 || !wide) {
			continue;
		}
		int const side = isBig ? SIDE : SIDE / 2;
		unsigned const place = isBig ? 0 : (w[1] >> 1 & 1u) * (SIDE / 2) * SIDE + (w[1] & 1u) * (SIDE / 2);
		unsigned const priority = w[3] & (hw.machine->kind == PLAIN ? 7 : 15);
		struct Shape const s = {
			.dots = hw.shapes + (size_t) (code % hw.shapeCount) * SIDE * SIDE + place, .across = 1, .down = SIDE, .side = side,
			.x = (w[2] & 0x7FF) - SHAPE_X, .y = SHAPE_Y - (w[0] & 0x1FF), .flipX = w[1] >> 14 & 1, .flipY = w[1] >> 15,
			.wide = (wide << 16) / (unsigned) side, .high = (high << 16) / (unsigned) side, .color = (uint16_t) (priority << 12 | (w[3] >> 4 & 15u) << 8),
		};
		shapeDraw(c, &s);
	}
}
static void shapesFly(const struct ArcCanvas* c) {                        // metlhawk's, which can lie on their side
	for (unsigned i = 0; i < SHAPES; i++) {
		const uint16_t* const w = &board.shapes[i * 8];
		bool const isBig = w[6] >> 3 & 1, lies = w[6] & 1;
		unsigned const high = (w[0] >> 10) + 1u, wide = w[3] >> 10;
		if (high == 1 || !wide) {
			continue;
		}
		int const side = isBig ? SIDE : SIDE / 2, across = lies ? SIDE : 1, down = lies ? 1 : SIDE;
		int const place = isBig ? 0 : (w[1] >> 1 & 1) * (SIDE / 2) * down + (w[1] & 1) * (SIDE / 2) * across;
		int const left = isBig && wide < SIDE ? (int) (SIDE - wide) / 8 : 0, above = isBig && high < SIDE ? (int) (SIDE - high) / 12 : 0;
		struct Shape const s = {
			.dots = hw.shapes + (size_t) ((w[1] >> 2 & 0xFFFu) % hw.shapeCount) * SIDE * SIDE + place, .across = across, .down = down, .side = side,
			.x = (w[3] & 0x3FF) - SHAPE_X - left, .y = SHAPE_Y - (w[0] & 0x1FF) + above, .flipX = w[6] >> 1 & 1, .flipY = w[6] >> 2 & 1,
			.wide = (wide << 16) / SIDE, .high = (high << 16) / (unsigned) side, .color = (uint16_t) ((w[7] & 15u) << 12 | (w[7] >> 4 & 15u) << 8),
		};
		shapeDraw(c, &s);
	}
}

// The C355's tables, which are drawn as far to the left and above as the program says
static int away(unsigned which) {
	return ((board.places[which] & 0x1FF) ^ 0x100) - 0x100;
}
static uint16_t shapesRead(enum C355Part part, unsigned word) {
	enum { AWAY_X = 0x26, AWAY_Y = 0x19 };
	static const uint32_t starts[5] = { [C355_SPRITES] = 0, [C355_LIST] = 0x2000 / 2, [C355_WINDOWS] = 0x2400 / 2, [C355_SHAPES] = 0x4000 / 2, [C355_TILES] = 0x8000 / 2 };
	uint16_t const it = board.shapes[starts[part] + (part == C355_TILES ? word & 0x3FFF : word)];
	if (part == C355_SPRITES && (word & 6) == 2) {
		return (uint16_t) (it - (word & 1 ? away(0) + AWAY_Y : away(1) + AWAY_X));
	}
	if (part == C355_WINDOWS) {                   // (left, right, top, bottom: ones above 0, or none at all)
		int const far = word & 2 ? away(0) + AWAY_Y : away(1) + AWAY_X;
		return !(word & 1) && board.shapes[starts[part] + (word | 1)] < far ? NOTHING : it < far ? 0 : (uint16_t) (it - far);
	}
	return it;
}
static int shapePriority(unsigned word) {
	return word >> 4 & 15;
}
static void listDraw(int left, int right, int top, int bottom) {          // what is between them, without the last ones
	hw.c355.left = left, hw.c355.right = right - 1, hw.c355.top = top, hw.c355.bottom = bottom - 1;
	c355Draw(&hw.c355, objects);
}

static void objectsMix(const struct ArcCanvas* c) {
	bool const all = hw.machine->kind == GUNS || hw.machine->kind == RIDES;  // whose shadows fall on every color
	for (int y = c->top; y < c->bottom; y++) {
		for (int i = y * WIDTH + c->left; i < y * WIDTH + c->right; i++) {
			uint16_t const object = objects[i], number = object & 0xFFF;
			if (object == NOTHING || layers[i] > object >> 12 || (number & 0xFF) == CLEAR) {
				continue;
			}
			c->dots[i] = number != SHADOW ? number : c->dots[i] == NAMCO_C116_BLACK || !(all || c->dots[i] & 0x1000) ? NAMCO_C116_BLACK : c->dots[i] | DARK;
			layers[i] = object >> 12;
		}
	}
}

static void drawTo(int bottom) {                  // the lines up to this one, without it
	int const top = drawn;
	if (bottom <= top) {
		return;
	}
	drawn = bottom;
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		dots[i] = NAMCO_C116_BLACK, layers[i] = 0;
	}
	struct ArcCanvas* const c = &canvas;
	bool const some = namcoC116Window(&board.colors, c, COLUMN, SEEN);
	c->top = c->top > top ? c->top : top, c->bottom = c->bottom < bottom ? c->bottom : bottom;
	if (!some || c->top >= c->bottom) {
		return;
	}
	bool const turned = board.maps.control[1] >> 15, fine = hw.machine->kind != PLAIN && hw.machine->kind != GUNS;
	for (unsigned layer = 0; layer < (fine ? 16 : 8); layer++) {
		if (!fine || !(layer & 1)) {
			namcoC123Draw(c, layers, (uint8_t) layer, &board.maps, &hw.maps, layer >> fine, turned);
		}
		if (hw.machine->kind == PLAIN && (board.shows >> 12 & 7) == layer) {
			fieldDraw(c, (uint8_t) layer);
		}
		if (hw.machine->kind == RACES || hw.machine->kind == RIDES) {
			namcoRoadDraw(c, layers, (uint8_t) layer, road, &hw.road, layer);
		}
		if (hw.machine->fields) {
			namcoC169Draw(c, layers, (uint8_t) layer, field, board.control, &hw.fields, layer);
		}
	}
	if (hw.machine->kind == GUNS) {
		listDraw(c->left, c->right, c->top, c->bottom);
	} else if (hw.machine->kind != RIDES) {
		for (int y = c->top; y < c->bottom; y++) {
			memset(objects + y * WIDTH + c->left, 0xFF, (size_t) (c->right - c->left) * sizeof(objects[0]));
		}
		if (hw.machine->kind == FLIES) {
			shapesFly(c);
		} else {
			shapesDraw(c);
		}
	}
	objectsMix(c);
}

// --- Turns ---

static void lineBegins(void) {
	int const which = (line + HEIGHT) % LINES;    // as the picture counts
	if (which == SWITCHES_READ) {
		if (hw.machine->isC68) {
			arc37450Pin(&board.c68, ARC_37450_INT1, true, board.c68.clock);
		} else {
			arc63705Ask(&board.c65, ARC_63705_PIN);
		}
	}
	if (which == BLANK_ASKS) {
		ask(MAIN, BLANK, true), ask(SLAVE, BLANK, true);
	}
	if (which == ((board.colors.registers[5] - 32) & 0xFF)) {
		ask(MAIN, PLACE, false), ask(SLAVE, PLACE, false);
		if (which < HEIGHT) {
			drawTo(which + !hw.early);
		}
	}
	line++;
}

static int64_t lineAt(void) {
	return line < LINES ? (int64_t) line * LINE : INT64_MAX;
}

static int64_t next(void) {
	int64_t const times[5] = { laterNext(&board.later), lineAt(), board.calls, c140Next(&board.voices), board.mixes };
	int64_t first = times[0];
	for (unsigned i = 1; i < 5; i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void hold(unsigned which, bool held) {
	switch (which) {
	case SLAVE:
		if (board.mains[SLAVE].held && !held) {
			arc68kReset(&board.mains[SLAVE], &buses[SLAVE]);
		}
		board.mains[SLAVE].held = held;
		break;
	case SOUND:
		if (board.sound.held && !held) {
			arc6809Reset(&board.sound, &soundBus);
		}
		board.sound.held = held;
		break;
	default:
		if (hw.machine->isC68) {
			if (board.c68.held && !held) {
				arc37450Reset(&board.c68);
			}
			board.c68.held = held;
		} else {
			if (board.c65.held && !held) {
				arc63705Reset(&board.c65, &c65Bus);
			}
			board.c65.held = held;
		}
		break;
	}
}

static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		eventAt = at;
		if (laterTake(&board.later, at, &one)) {
			switch ((enum Event) one.what) {
			case CALL_MAIN: ask(MAIN, CALL, false); break;
			case CALL_SLAVE: ask(SLAVE, CALL, false); break;
			case SOUND_HELD: case SOUND_RUNS: hold(SOUND, one.what == SOUND_HELD); break;
			case OTHERS_HELD: case OTHERS_RUN: hold(SLAVE, one.what == OTHERS_HELD), hold(INPUTS, one.what == OTHERS_HELD); break;
			}
		} else if (lineAt() <= at) {
			lineBegins();
		} else if (board.calls <= at) {
			if (!board.sound.held) {
				arc6809Ask(&board.sound, 1, 0);
			}
			board.calls += CALLS;
		} else if (c140Next(&board.voices) <= at) {
			voicesTo(now());
			voicesAsk();
		} else {
			board.mixes += turnsMixed(SECOND, &board.mixedPart);
		}
	}
}

static void runMains(unsigned n, int64_t until) {
	running = (int) n;
	arc68kRun(&board.mains[n], &buses[n], (until * arcCpuPercent + 99) / 100);
	board.at[n] = paced(board.mains[n].clock);
	running = -1;
}
static void runMain(int64_t until) {
	runMains(MAIN, until);
}
static void runSlave(int64_t until) {
	runMains(SLAVE, until);
}
static void runSound(int64_t until) {
	running = SOUND;
	arc6809Run(&board.sound, &soundBus, until);
	board.at[SOUND] = board.sound.clock;
	running = -1;
}
static void runC65(int64_t until) {
	running = INPUTS;
	arc63705Run(&board.c65, &c65Bus, until);
	board.at[INPUTS] = board.c65.clock;
	running = -1;
}
static void runC68(int64_t until) {
	running = INPUTS;
	arc37450Run(&board.c68, &c68Bus, until);
	board.at[INPUTS] = board.c68.clock;
	running = -1;
}

// --- The board ---

static void fmClockSet(void) {
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = SECOND;
}

static void loadedState(void) {
	for (unsigned n = 0; n < MAINS; n++) {
		arc68kLoaded(&board.mains[n]);
		board.mains[n].held &= 1;
		board.at[n] = paced(board.mains[n].clock);
		for (unsigned i = 0; i < ASKS; i++) {
			board.c148[n].levels[i] &= 7;
		}
		board.c148[n].bus &= 7, board.c148[n].asks &= 0xFE, board.c148[n].holds &= 0xFE;
		asksSet(n);
	}
	arc6809Loaded(&board.sound);
	board.at[SOUND] = board.sound.clock;
	if (hw.machine->isC68) {
		arc37450Loaded(&board.c68);
		board.at[INPUTS] = board.c68.clock;
	} else {
		arc63705Loaded(&board.c65);
		board.at[INPUTS] = board.c65.clock;
	}
	laterLoaded(&board.later);
	ym2151Loaded(&board.fm);
	fmClockSet();
	board.fmClock.rest %= board.fmClock.base;
	c140Loaded(&board.voices);
	arcStreamLoaded(&voices);
	arcStreamLoaded(&tones);
	board.calls = board.calls < 0 || board.calls > CALLS ? CALLS : board.calls;
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.converted = board.converted < 3 ? board.converted : 0, board.player &= 1, board.soundBank &= 15, board.sent &= 1, board.late &= 1;
	soundBankSet();
}

static void unload(void) {
	arcTilesFree(&hw.made);
	free(hw.chip);
	hw.chip = NULL;
}

static bool shapesLoad(void) {
	const struct Machine* const m = hw.machine;
	bool const isList = m->kind == GUNS || m->kind == RIDES;
	struct ArcMemory* const from = arcMemory(isList ? "c355spr" : "sprite");
	if (!from || from->size < SIDE * SIDE) {
		return false;
	}
	hw.shapes = from->data, hw.shapeCount = from->size / (SIDE * SIDE);
	if (isList) {
		hw.c355 = (struct C355) { .read = shapesRead, .priority = shapePriority, .dots = from->data, .tiles = from->size / 256, .clear = CLEAR, .colors = 16, .step = 256,
			.width = WIDTH };
		return true;
	}
	if (m->kind == FLIES) {                       // the chips' wires: of each four lines of four dots, three have their dots turned by one, two and three places
		for (uint32_t i = 0; i + 4 * SIDE <= from->size; i += 4 * SIDE) {
			for (unsigned k = 0; k < SIDE; k += 4) {
				uint8_t four[4][4];
				for (unsigned row = 0; row < 4; row++) {
					for (unsigned x = 0; x < 4; x++) {
						four[row][(x + row) & 3] = from->data[i + k + row * SIDE + x];
					}
				}
				static const uint8_t to[4] = { 0, 3, 2, 1 };  // where each line goes
				for (unsigned row = 0; row < 4; row++) {
					memcpy(from->data + i + k + to[row] * SIDE, four[row], 4);
				}
			}
		}
		return true;
	}
	struct ArcLayout shape = { .width = SIDE, .height = SIDE, .planes = 8, .count = hw.shapeCount, .step = SIDE * SIDE * 8 };
	for (unsigned i = 0; i < SIDE; i++) {
		shape.x[i] = (i & 3) + (i >> 2) * 32, shape.y[i] = i * SIDE * 8;
		if (i < 8) {
			shape.plane[i] = i * 4;
		}
	}
	bool const fine = arcTilesLoad(&hw.made, from, &shape);
	hw.shapes = hw.made.dots;
	return fine;
}

static bool fieldsLoad(void) {
	const struct Machine* const m = hw.machine;
	if (m->kind == PLAIN) {
		const struct ArcMemory* const from = arcMemory("s2roz");
		hw.turned = from ? from->data : NULL, hw.turnedCount = from ? from->size / 64 : 0;
		return hw.turnedCount;
	}
	if (m->kind == RACES || m->kind == RIDES) {
		const struct ArcMemory* const clut = arcMemory("c45_road:clut");
		if (!clut || clut->size < 256) {
			return false;
		}
		for (unsigned i = 0; i < 256; i++) {
			hw.road.pens[i] = 0xF00 | clut->data[i];
		}
		hw.road.left = -72;
	}
	if (m->fields) {
		const struct ArcMemory* const from = arcMemory("c169roz");
		struct ArcMemory* const outline = arcMemory("c169roz:mask");
		if (!from || from->size < 256 || !outline || outline->size < 32) {
			return false;
		}
		for (uint32_t i = 0; m->kind == RIDES && i < outline->size; i++) {  // (its bits are the other way round)
			unsigned const b = outline->data[i], c = b >> 4 | b << 4, d = (c >> 2 & 0x33) | (c << 2 & 0xCC);
			outline->data[i] = (uint8_t) ((d >> 1 & 0x55) | (d << 1 & 0xAA));
		}
		hw.fields = (struct NamcoC169View) { from->data, outline->data, from->size / 256, outline->size / 32, m->kind == FLIES ? turnedFlies : turnedRides, C169_WORDS, 0, 15, NULL };
	}
	return true;
}

static void switchesLoad(void) {
	static const char *const dials[4] = { "MCUDI0", "MCUDI1", "MCUDI2", "MCUDI3" }, *const levels[8] = { "AN0", "AN1", "AN2", "AN3", "AN4", "AN5", "AN6", "AN7" };
	hw.b = arcPort("MCUB"), hw.c = arcPort("MCUC"), hw.h = arcPort("MCUH"), hw.switches = arcPort("DSW");
	for (unsigned i = 0; i < 8; i++) {
		hw.levels[i] = arcPort(levels[i]);
		if (i < 4) {
			hw.dials[i] = arcPort(dials[i]);
		}
	}
	if (hw.machine->isC68) {
		c68Bus = (struct Arc37450Bus) { .readOther = c68Read, .writeOther = c68Write, .in = c68In, .out = c68Out, .level = c68Level };
		for (unsigned i = 0; i < C68_ROM >> 8; i++) {
			c68Bus.read[OUTSIDE >> 8 | i] = hw.inside + (i << 8);
		}
	} else {
		const struct ArcMemory* const outside = arcMemory("c65mcu:external");
		c65Bus = (struct Arc63705Bus) { .readOther = c65Read, .writeOther = c65Write };
		for (unsigned i = 1; i < C65_ROM >> 8; i++) {
			c65Bus.read[i] = hw.inside + (i << 8);
		}
		for (unsigned i = 0; outside && i < outside->size >> 8 && i < 0x80; i++) {
			c65Bus.read[OUTSIDE >> 8 | i] = outside->data + (i << 8);
		}
	}
	for (unsigned i = 0; i < SHARED >> 8; i++) {
		c65Bus.read[0x50 + i] = c68Bus.read[0x50 + i] = board.shared + (i << 8);
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	memset(buses, 0, sizeof(buses));
	memset(&soundBus, 0, sizeof(soundBus));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	struct ArcMemory *const first = arcMemory("maincpu"), *const second = arcMemory("slave"), *const data = arcMemory("data_rom");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const said = arcMemory("c140");
	const struct ArcMemory *const tiles = arcMemory("c123tmap"), *const masks = arcMemory("c123tmap:mask");
	bool fine = hw.machine && first && first->size >= ROM && second && second->size >= ROM && data && data->size >= DATA && sound && sound->size >= SOUND_BANK;
	fine = fine && said && said->size >= 0x200000 && tiles && tiles->size >= 64 && masks && masks->size >= 8 && shapesLoad() && fieldsLoad();
	if (!fine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		unload();
		return false;
	}
	bool const isC68 = hw.machine->isC68;
	hw.chip = isC68 ? arcChipFile("namcoc68", 0xCA64550A, C68_ROM) : arcChipFile("namcoc65", 0xA342A97E, C65_ROM);
	if (!hw.chip) {
		snprintf(problem, size, "%s.zip is missing: the program inside the chip that reads the switches", isC68 ? "namcoc68" : "namcoc65");
		unload();
		return false;
	}
	arcWordsToHost(first->data, first->size);
	arcWordsToHost(second->data, second->size);
	arcWordsToHost(data->data, data->size);
	hw.inside = hw.chip, hw.data = (const uint16_t*) data->data, hw.sound = sound->data, hw.soundBanks = sound->size / SOUND_BANK, hw.said = said->data;
	hw.early = !strcmp(set->init, "burnforc") || !strcmp(set->init, "suzuk8h2"), hw.special = !strcmp(set->init, "finalap3bl");
	unsigned key = 0;
	while (keys[key].init[0] && strcmp(keys[key].init, set->init)) {
		key++;
	}
	hw.answers = keys[key].answers;
	hw.maps = (struct NamcoC123View) { tiles->data, masks->data, tiles->size / 64, masks->size / 8, hw.machine->isLater ? tileLater : tileOf, NULL, 0x1000, false, false };

	mainsMap();
	for (unsigned n = 0; n < MAINS; n++) {
		buses[n].readOther = spaceRead, buses[n].writeOther = spaceWrite, buses[n].acknowledge = acknowledge;
	}
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6809Map(&soundBus, 0x7000, 0x77FF, board.shared, board.shared);
	arc6809Map(&soundBus, 0x7800, 0x7FFF, board.shared, board.shared);
	arc6809Map(&soundBus, 0x8000, 0x9FFF, board.soundRam, board.soundRam);
	arc6809Map(&soundBus, 0xC000, 0xFFFF, hw.sound, NULL);
	switchesLoad();

	const uint8_t* const helds[CPUS] = { NULL, &board.mains[SLAVE].held, &board.sound.held, isC68 ? &board.c68.held : &board.c65.held };
	static void (*const runs[CPUS])(int64_t) = { runMain, runSlave, runSound, runC65 };
	static const int32_t cycles[CPUS] = { MAIN_CYCLE, MAIN_CYCLE, SOUND_CYCLE, C65_CYCLE };
	for (unsigned i = 0; i < CPUS; i++) {
		bool const isOther = i == INPUTS && isC68;
		hw.turns.cpus[i] = (struct TurnsCpu) { isOther ? runC68 : runs[i], &board.at[i], isOther ? C68_CYCLE : cycles[i], helds[i], 0 };
	}
	hw.turns.count = CPUS, hw.turns.longest = hw.machine->isShort ? SHORT : LINE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) SECOND / FRAME, arcOutput.soundRate = SECOND / SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0x100000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.slaveRam, SLAVE_RAM, 0x100000 };
	arcWatched[2] = (struct ArcWork) { board.shared, SHARED, 0x460000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.maps.ram, 0x10000, 0x400000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shapes, 0x4000, 0x800000 };
	arcWatched[5] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x8000 };
	arcStatePart(&board, sizeof(board), loadedState);
	if (hw.machine->kind == PLAIN || hw.machine->fields) {
		arcStatePart(field, hw.machine->kind == PLAIN ? sizeof(field) : C169_WORDS * sizeof(field[0]), NULL);
	}
	if (hw.machine->kind == RACES || hw.machine->kind == RIDES) {
		arcStatePart(road, sizeof(road), NULL);
	}
	arcStreamPart(&voices);
	arcStreamPart(&tones);
	const struct ArcMemory* const kept = arcMemory("nvram");
	memset(board.kept, 0xFF, KEPT);
	if (kept) {
		memcpy(board.kept, kept->data, kept->size < KEPT ? kept->size : KEPT);
	}
	return true;
}

// MAME puts metlhawk's dots in order with one of each sixteen forgotten: there the line below is seen twice
static void slip(void) {
	uint8_t* const its = arcMemory("sprite")->data;
	for (uint32_t i = SIDE; i + SIDE < hw.shapeCount * SIDE * SIDE; i += 4 * SIDE) {
		for (unsigned x = 3; x < SIDE; x += 4) {
			its[i + x] = its[i + SIDE + x];
		}
	}
	hw.slips = true;
}

static void power(void) {
	static uint8_t before[KEPT];
	if (arcMameLike && hw.machine->kind == FLIES && !hw.slips) {
		slip();
	}
	memcpy(before, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memset(field, 0, sizeof(field));
	memset(road, 0, sizeof(road));
	memcpy(board.kept, before, KEPT);
	hw.voices = arcMameLike ? (struct C140Wiring) { false, voiceRead, SECOND, MAME_VOICES, false } : (struct C140Wiring) { false, voiceRead, VOICE, 1, false };
	fmClockSet();
	soundBankSet();
	for (unsigned n = 0; n < MAINS; n++) {
		running = (int) n;
		arc68kPower(&board.mains[n], &buses[n]);
	}
	running = SOUND;
	arc6809Power(&board.sound, &soundBus);
	running = INPUTS;
	if (hw.machine->isC68) {
		arc37450Power(&board.c68);
	} else {
		arc63705Power(&board.c65, &c65Bus);
	}
	running = -1;
	board.level = 0xAA;
	hold(SLAVE, true), hold(SOUND, true), hold(INPUTS, true);
	ym2151Power(&board.fm);
	c140Power(&board.voices);
	arcStreamSet(&voices, (double) SECOND / VOICE, arcOutput.soundRate, hw.machine->voices);
	arcStreamSet(&tones, (double) FM_HERTZ / YM2151_SAMPLE, arcOutput.soundRate, hw.machine->tones);
	board.calls = CALLS, board.mixes = MIXED, board.random = 0x9D14ABD7;
	board.late = arcMameLike;                     // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	static uint32_t colors[NAMCO_C116_COLORS + 1];
	line = board.late ? UNSEEN : 0, drawn = 0, eventAt = 0;
	if (hw.machine->kind == RIDES) {              // its sprites are those of the time when the blank began
		if (board.late) {
			memset(objects, 0xFF, sizeof(objects));
		} else {
			listDraw(0, WIDTH, 0, HEIGHT);
		}
	}
	board.late = 0;
	turnsRun(&hw.turns, 0, FRAME);
	eventAt = FRAME;
	drawTo(HEIGHT);
	namcoC116Colors(&board.colors, colors);
	arcCanvasShow(&canvas, 0, 0, colors);
	voicesTo(FRAME);
	ym2151To(&board.fm, fmCycles(FRAME), &tones);

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcStreamMix(&tones, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	ym2151Frame(&board.fm, arcClockFrame(&board.fmClock, FRAME));
	c140Frame(&board.voices, FRAME / VOICE, FRAME);
	for (unsigned n = 0; n < MAINS; n++) {
		arc68kFrame(&board.mains[n], (int64_t) FRAME / MAIN_CYCLE * arcCpuPercent / 100);
		board.at[n] = paced(board.mains[n].clock);
	}
	board.sound.clock -= FRAME / SOUND_CYCLE, board.at[SOUND] = board.sound.clock;
	if (hw.machine->isC68) {
		arc37450Frame(&board.c68, FRAME / C68_CYCLE);
		board.at[INPUTS] = board.c68.clock;
	} else {
		arc63705Frame(&board.c65, FRAME / C65_CYCLE);
		board.at[INPUTS] = board.c65.clock;
	}
	laterFrame(&board.later, FRAME);
	board.calls -= FRAME, board.mixes -= FRAME;
}

static void mode(void) {
}

const struct ArcBoard namcos2Board = { "Namco's System 2", load, unload, power, frame, mode };
