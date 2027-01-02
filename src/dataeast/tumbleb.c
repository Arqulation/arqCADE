/* Copyright (c) David Haywood, Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/tumbleb.cpp (BSD-3-Clause). */

// Other makers' boards of 1991 to 1998, after one of Data East's: a 68000, two playfields and a list of sprites like those of Data East's chips 56
// and 52 but plainer, without rows and columns that scroll for themselves. What plays the sound differs: the 68000 itself, a PIC whose program
// nobody could read, or a Z80. On some a second processor hides 512 bytes of the program, which it puts into the 68000's RAM when the board is
// switched on.

#include "tumbleb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu8051.h"
#include "../tiles.h"
#include "deco52.h"
#include "decosound.h"
#include "../slices.h"

enum {
	TOP = 8, BOTTOM = 248, WIDTH = 320, HEIGHT = BOTTOM - TOP,
	LINES = 274, LINE = 442 * 2, HERTZ = 14000000,  // the time goes by halves of a dot
	MICRO = 1000000,
	RAM_WORDS = 0x8800, SPRITE_WORDS = 0x800, MAP_WORDS = 0x1000, COLOR_WORDS = 0x800, HIDDEN = 0x100,
	SMALL = 0, LARGE = 1, SPRITE = 2, TILE_SETS = 3,
};

enum Part {
	NOTHING, RAM, SPRITES, COLORS, FIRST_MAP, SECOND_MAP, CONTROL,
	INPUTS,      // all of the inputs, a word each
	PLAYERS, SWITCHES, SYSTEM, ONES,
	NOISE,       // a number that nobody can foretell
	SAMPLES,     // the MSM6295, at whichever byte of the word
	SAMPLES_LOW, SAMPLES_BANK, OPM,
	PLAYER,      // the PIC that plays the sound
	LATCH, BANK,
	ANSWER,      // what suprtrio's inputs show in four of their bits
};
struct Where {
	uint32_t from, to;
	uint8_t read, write;
};
enum Maps { PLAIN, TILE_FIRST, COLOR_FIRST };           // a tile is a word with its color above its number, or two words
enum Banks { ALL_OF_IT, DOUBLED, ITS_LOWEST, ONE_BIT }; // which bits of the register choose the tiles
enum Colors { BLUE_FIRST, RED_FIRST, FIVE_BITS };       // four bits each, blue uppermost, or red; or five
struct Machine {
	const char* name;
	uint32_t hertz;
	double refresh;           // what MAME has for the picture's rate; 0 for the real one
	uint16_t blank;           // and in microseconds for its blank
	bool real;                // the picture is as Data East's own, 442 by 274 dots at 7 MHz
	const struct Where* places;
	uint32_t programAt;
	uint8_t maps, banks, colors;
	bool tall;                // the map of small tiles is 64 high
	bool backwards;           // the registers have where the picture is, not what it shows; and there are no small tiles, nor another side
	bool lastClear;           // a tile's color 15 is the transparent one, not 0
	int8_t right[2][2];       // what is added to a playfield's scrolling: of each, as it is and turned over
	int8_t down[2];
	uint16_t hiddenAt;        // where in the RAM the second processor puts what it hides
	bool answers;             // the inputs' word has bits that the program waits for
	bool fourCoins;           // the inputs' fourth bit is a coin, not the blank
	uint16_t undumped;        // a ROM of so many bytes that nobody has read: MAME fills it with the first of its random numbers
	void (*prepare)(void);
	const struct DecoSound* sound;
	uint32_t opm;             // the YM2151's clock, if it isn't the one in there
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, hidingClock;
	struct Arc8051 hiding;
	uint16_t ram[RAM_WORDS], sprites[SPRITE_WORDS], map[2][MAP_WORDS], colors[COLOR_WORDS], control[8];
	uint16_t bank;
	uint8_t hidingAt;       // the word that it writes next
	uint8_t hidden;         // it is done
	uint8_t late, answer;
	uint8_t tune, tuneBank, tunePlays;  // the PIC's
	uint8_t spare;
	uint32_t frames, noise, rest;
} board;
static struct {
	const uint32_t *players, *system, *switches;
	const struct Machine* machine;
	struct ArcTiles tiles[TILE_SETS];
	struct Deco52Look sprites;
	struct Arc8051Bus hidingBus;
	struct ArcMemory samples;  // jumpkids' two memories in one
	uint32_t length, remainder, blank, ticks;
	bool began;               // the frame began a part of a tick later
	uint16_t ramAt[16];        // where each part of the RAM is in it
	bool hides;
} hw;
static struct Arc68kBus bus;

// --- The time ---

static uint64_t mameRate(void) {      // its dots or pictures a second
	return hw.machine->refresh > 0 ? (uint64_t) hw.machine->refresh : HERTZ / 2;
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The PIC that plays the sound (what MAME does in its place) ---

static void tuneStart(uint64_t ticks) {
	if (board.tunePlays && !(decoSoundOkiRead(ticks, 0) & 8)) {
		decoSoundOkiWrite(ticks, 0, 0x80 | board.tune);
		decoSoundOkiWrite(ticks, 0, 0x82);
	}
}

static void playerWrite(uint64_t ticks, uint8_t command) {
	enum { STOP = 1, STOP_FOURTH = 0x40, TUNE = 0x38, TUNES_FROM = 0x80000, TUNE_SIZE = 0x8000 };
	if (command == STOP) {
		if (decoSoundOkiRead(ticks, 0) & 8) {
			decoSoundOkiWrite(ticks, 0, STOP_FOURTH);
			board.tunePlays = 0;
		}
	} else if ((command >= 4 && command <= 0x10 && command != 0xE) || command == 0x12) {
		static const uint8_t banks[0x13] = { [4] = 1, [5] = 6, [6] = 2, [7] = 4, [8] = 3, [9] = 4, [10] = 2, [11] = 5, [12] = 6, [13] = 7, [16] = 8 };
		if (board.tunePlays != command) {
			board.tunePlays = command;
			decoSoundOkiWrite(ticks, 0, STOP_FOURTH);
			board.tuneBank = banks[command], board.tune = command == 0xF ? 0x33 : command == 0x12 ? 0x34 : TUNE;
			decoSoundOkiFrom(ticks, 0, TUNES_FROM + board.tuneBank * TUNE_SIZE);
			tuneStart(ticks);
		}
	} else {
		unsigned const sample = command >= 0x29 && command <= 0x30 ? command - 0x17u : command >= 0x32 && command <= 0x4A ? command - 0x18u : 0;
		uint8_t const busy = decoSoundOkiRead(ticks, 0);
		for (unsigned voice = 0; sample && voice < 3; voice++) {
			if (!(busy >> voice & 1)) {
				decoSoundOkiWrite(ticks, 0, (uint8_t) (0x80 | sample));
				decoSoundOkiWrite(ticks, 0, (uint8_t) (0x10 << voice | 2));
				break;
			}
		}
	}
}

// --- The 68000's memory ---

static const struct Where* whereIs(uint32_t address, unsigned* index) {
	const struct Where* const places = hw.machine->places;
	for (unsigned i = 0; places[i].to; i++) {
		if (address >= places[i].from && address <= places[i].to) {
			*index = i;
			return &places[i];
		}
	}
	return NULL;
}

static uint16_t* wordOf(unsigned part, unsigned index, uint32_t word) {
	switch (part) {
	case RAM: return &board.ram[(hw.ramAt[index] + word) % RAM_WORDS];
	case SPRITES: return &board.sprites[word % SPRITE_WORDS];
	case COLORS: return &board.colors[word % COLOR_WORDS];
	case FIRST_MAP: case SECOND_MAP: return &board.map[part - FIRST_MAP][word % MAP_WORDS];
	case CONTROL: return &board.control[word & 7];
	default: return NULL;
	}
}

static uint16_t systemRead(void) {
	enum { BLANK = 8, ANSWERS = 0xF0 };
	uint32_t const word = *hw.system;
	if (hw.machine->backwards) {
		return (uint16_t) ((word & ~(uint32_t) ANSWERS) | (uint32_t) board.answer << 4);
	}
	if (hw.machine->fourCoins) {
		return (uint16_t) word;
	}
	bool const blank = !isOverPart(&board.clock, readCycle68k(), hw.blank, hw.began, 2, mameRate())
		|| isTherePart(&board.clock, readCycle68k(), hw.ticks, board.rest != 0, 2, mameRate());  // (an instruction may end after the frame)
	return (uint16_t) ((word & ~(uint32_t) BLANK) | (blank ? BLANK : 0));
}

static uint16_t noise(void) {  // (MAME's numbers, in MAME's order)
	board.noise = board.noise * 1664525 + 1013904223;
	return (uint16_t) (board.noise >> 16);
}

static uint16_t wordRead(uint32_t address, uint16_t mask) {
	unsigned index = 0;
	const struct Where* const w = whereIs(address, &index);
	if (!w) {
		return 0;
	}
	uint32_t const word = (address - w->from) >> 1;
	switch (w->read) {
	case INPUTS:
		if (word == 4 && hw.machine->answers && mask == 0xFFFF) {  // (its interrupts end only once these bits are so)
			return (systemRead() & (uint16_t) ~0x3F0) | 0x1A0;
		}
		return (uint16_t) (word == 0 ? *hw.players : word == 1 ? *hw.switches : word == 4 ? systemRead() : 0);
	case PLAYERS: return (uint16_t) *hw.players;
	case SWITCHES: return (uint16_t) *hw.switches;
	case SYSTEM: return systemRead();
	case ONES: return 0xFFFF;
	case NOISE:
		return noise();
	case SAMPLES_LOW: return mask & 0xFF ? decoSoundOkiRead(nowTicks(), 0) : 0;
	case OPM: return mask & 0xFF ? decoSoundOpmRead(nowTicks(), word & 1) : 0;
	default: {
		const uint16_t* const plain = wordOf(w->read, index, word);
		return plain ? *plain : 0;
	}
	}
}

static void bankWrite(uint16_t data) {
	switch (hw.machine->banks) {
	case DOUBLED: board.bank = (uint16_t) (data << 1); break;
	case ITS_LOWEST: board.bank = (uint16_t) (data << 14); break;
	case ONE_BIT: board.bank = data & 0x4000; break;
	default: board.bank = data; break;
	}
}

static void wordWrite(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned index = 0;
	const struct Where* const w = whereIs(address, &index);
	if (!w) {
		return;
	}
	uint32_t const word = (address - w->from) >> 1;
	uint8_t const byte = (uint8_t) (mask & 0xFF ? data : data >> 8);
	switch (w->write) {
	case SAMPLES: decoSoundOkiWrite(nowTicks(), 0, byte); break;
	case SAMPLES_LOW:
		if (mask & 0xFF) {
			decoSoundOkiWrite(nowTicks(), 0, byte);
		}
		break;
	case SAMPLES_BANK:
		if (mask & 0xFF) {
			decoSoundOkiFrom(nowTicks(), 0, (byte >> 4 & 3) * 0x40000u);
		}
		break;
	case OPM:
		if (mask & 0xFF) {
			decoSoundOpmWrite(nowTicks(), word & 1, byte);
		}
		break;
	case PLAYER: playerWrite(nowTicks(), byte); break;
	case LATCH: decoSoundLatch(nowTicks(), byte); break;
	case BANK: bankWrite(data & mask); break;
	case ANSWER:
		if (mask & 0xFF) {
			board.answer = byte & 15;
		}
		break;
	default: {
		uint16_t* const plain = wordOf(w->write, index, word);
		if (plain) {
			*plain = (uint16_t) ((*plain & ~mask) | (data & mask));
		}
		break;
	}
	}
}

// --- The second processor, which hides a part of the program ---

static void hidingOut(unsigned port, uint8_t data) {
	uint16_t* const word = &board.ram[(hw.machine->hiddenAt >> 1) + board.hidingAt];
	switch (port) {
	case 0: *word = (uint16_t) ((*word & 0xFF00) | data); break;
	case 1: *word = (uint16_t) ((*word & 0x00FF) | data << 8); break;
	case 2: board.hidingAt = data; break;
	default: board.hidden |= !(data & 0x80); break;  // when all is written it does nothing but toggle this one
	}
}

// --- The sound's own places ---

static void semicomBank(uint32_t address, uint8_t data) {
	if (address < 0x10000 && arcMemory("oki")->size > 0x40000) {
		decoSoundOkiBank(0, data * 0x10000u + 0x10000);  // the upper quarter of what it reads
	}
}

static void jumpkidsBank(uint32_t address, uint8_t data) {
	if (address < 0x10000) {
		decoSoundOkiBank(0, (data & 3) * 0x20000u + 0x20000);  // the upper half, out of the second memory
	}
}

static const struct DecoPlace semicomPlaces[] = { { 0xF000, 0xF001, DECO_OPM }, { 0xF002, 0xF002, DECO_OKI }, { 0xF008, 0xF008, DECO_LATCH },
	{ 0xF00E, 0xF00E, DECO_BOARD } };
static const struct DecoPlace jumpkidsPlaces[] = { { 0x9000, 0x9000, DECO_BOARD }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };

static const struct DecoSound plainSound = { .cpu = DECO_NOBODY, .oki = { 800000 }, .okiGain = { 0.70 } };
static const struct DecoSound tunesSound = { .cpu = DECO_NOBODY, .oki = { 800000 }, .okiGain = { 0.70 }, .okiFixed = { 0x38000 } };
static const struct DecoSound pangpangSound = { .cpu = DECO_NOBODY, .oki = { 1000000 }, .okiGain = { 0.70 }, .okiFixed = { 0x38000 } };
static const struct DecoSound fncywldSound = { .cpu = DECO_NOBODY, .opm = 4000000, .opmGain = 0.10, .oki = { 1000000 }, .okiGain = { 1.0 } };
static const struct DecoSound jumpkidsSound = { .cpu = DECO_Z80, .hertz = 4000000, .ramFrom = 0x8000, .ramSize = 0x800, .latchIrq = true,
	.places = jumpkidsPlaces, .count = 3, .oki = { 1000000 }, .okiGain = { 0.70 }, .okiFixed = { 0x20000 }, .write = jumpkidsBank };
static const struct DecoSound semicomSound = { .cpu = DECO_Z80, .hertz = 3750000, .programTo = 0xCFFF, .ramFrom = 0xD000, .ramSize = 0x800,
	.places = semicomPlaces, .count = 4, .opm = 3750000, .opmGain = 0.10, .opmAsks = true, .oki = { 1024000 }, .okiGain = { 1.0 }, .okiFixed = { 0x30000 },
	.write = semicomBank };
static const struct DecoSound suprtrioSound = { .cpu = DECO_Z80, .hertz = 4000000, .programTo = 0xCFFF, .ramFrom = 0xD000, .ramSize = 0x800,
	.places = semicomPlaces + 1, .count = 3, .oki = { 1000000 }, .okiGain = { 0.50 }, .okiFixed = { 0x30000 }, .write = semicomBank };

// --- The memories, before anything is made of them ---

// The tiles have their halves the other way round, and so have the two halves of the memory
static void turnRound(const char* tag) {
	struct ArcMemory* const m = arcMemory(tag);
	size_t const half = m ? m->size / 2 : 0;
	for (size_t i = 0; i < 2 * half; i++) {
		if (!(i & 0x20) && i + 0x20 < 2 * half) {
			uint8_t const other = m->data[i + 0x20];
			m->data[i + 0x20] = m->data[i], m->data[i] = other;
		}
	}
	for (size_t i = 0; i < half; i++) {
		uint8_t const other = m->data[i + half];
		m->data[i + half] = m->data[i], m->data[i] = other;
	}
}

static void prepareTiles(void) {
	turnRound("tilegfx");
}

static void prepareSprites(void) {
	turnRound("sprgfx");
}

static void prepareJumpkids(void) {
	turnRound("tilegfx");
	const struct ArcMemory *const first = arcMemory("oki"), *const second = arcMemory("oki2");
	if (first && second) {
		hw.samples.size = first->size + second->size;
		hw.samples.data = malloc(hw.samples.size);
		if (hw.samples.data) {
			memcpy(hw.samples.data, first->data, first->size);
			memcpy(hw.samples.data + first->size, second->data, second->size);
		}
	}
}

// Words change their places within eight
static void wordsMove(const char* tag, size_t bytes, unsigned always, unsigned even, unsigned fourth, unsigned odd) {
	struct ArcMemory* const m = arcMemory(tag);
	if (!m || m->size < bytes) {
		return;
	}
	enum { GROUP = 16 };  // words
	uint8_t was[2 * GROUP];
	for (size_t at = 0; at < bytes; at += 2 * GROUP) {
		memcpy(was, m->data + at, sizeof(was));
		for (unsigned i = 0; i < GROUP; i++) {
			unsigned const from = i ^ always ^ (i & 1 ? odd : even) ^ (i & 3 ? 0 : fourth);
			memcpy(m->data + at + 2 * i, was + 2 * from, 2);
		}
	}
}

static void prepareSuprtrio(void) {
	wordsMove("maincpu", 0x80000, 6, 2, 8, 0);
	wordsMove("tilegfx", 0x100000, 2, 0, 0, 4);
}

// --- The boards ---

#define PROGRAMS_RAM { 0x120000, 0x123FFF, RAM, RAM }
#define THE_COLORS { 0x140000, 0x1407FF, COLORS, COLORS }
#define THE_SPRITES { 0x160000, 0x1607FF, SPRITES, SPRITES }
#define THE_INPUTS { 0x180000, 0x18000F, INPUTS, NOTHING }
#define MORE_RAM { 0x1A0000, 0x1A07FF, RAM, RAM }
#define THE_CONTROL { 0x300000, 0x30000F, NOTHING, CONTROL }
#define THE_MAPS { 0x320000, 0x320FFF, NOTHING, FIRST_MAP }, { 0x322000, 0x322FFF, NOTHING, SECOND_MAP }
#define THE_END { 0, 0, NOTHING, NOTHING }

static const struct Where tumblebPlaces[] = { PROGRAMS_RAM, THE_COLORS, THE_SPRITES, THE_INPUTS, MORE_RAM, THE_CONTROL, THE_MAPS,
	{ 0x100000, 0x100001, ONES, SAMPLES }, THE_END };
static const struct Where tumblebaPlaces[] = { PROGRAMS_RAM, THE_COLORS, { 0x1A0000, 0x1A07FF, SPRITES, SPRITES }, { 0x180004, 0x180005, NOTHING, SAMPLES_BANK },
	{ 0x180006, 0x180007, NOTHING, SAMPLES_LOW }, THE_INPUTS, { 0x1A1000, 0x1A1FFF, RAM, RAM }, { 0x200000, 0x200FFF, RAM, RAM }, THE_MAPS, THE_END };
static const struct Where tumbleb2Places[] = { PROGRAMS_RAM, THE_COLORS, THE_SPRITES, THE_INPUTS, MORE_RAM, THE_CONTROL, THE_MAPS,
	{ 0x100000, 0x100001, ONES, PLAYER }, THE_END };
static const struct Where jumpkidsPlacesMain[] = { PROGRAMS_RAM, THE_COLORS, THE_SPRITES, THE_INPUTS, MORE_RAM, THE_CONTROL, THE_MAPS,
	{ 0x100000, 0x100001, NOTHING, LATCH }, THE_END };
static const struct Where pangpangPlaces[] = { PROGRAMS_RAM, THE_COLORS, THE_SPRITES, THE_INPUTS, MORE_RAM, THE_CONTROL,
	{ 0x320000, 0x321FFF, FIRST_MAP, FIRST_MAP }, { 0x340000, 0x341FFF, SECOND_MAP, SECOND_MAP }, { 0x100000, 0x100001, NOTHING, PLAYER }, THE_END };
#define UNICO { 0x140000, 0x140FFF, COLORS, COLORS }, THE_SPRITES, THE_INPUTS, MORE_RAM, THE_CONTROL, \
	{ 0x320000, 0x321FFF, FIRST_MAP, FIRST_MAP }, { 0x322000, 0x323FFF, SECOND_MAP, SECOND_MAP }, \
	{ 0x100000, 0x100003, OPM, OPM }, { 0x100004, 0x100005, SAMPLES_LOW, SAMPLES_LOW }, THE_END
static const struct Where fncywldPlaces[] = { { 0xFF0000, 0xFFFFFF, RAM, RAM }, UNICO };
static const struct Where magipurPlaces[] = { { 0x000000, 0x00FFFF, RAM, RAM }, UNICO };
static const struct Where semicomPlacesMain[] = { PROGRAMS_RAM, THE_COLORS, { 0x160000, 0x160FFF, SPRITES, SPRITES }, THE_INPUTS,
	{ 0x1A0000, 0x1A0FFF, RAM, RAM }, { 0x341000, 0x342FFF, RAM, RAM }, THE_CONTROL, { 0x320000, 0x321FFF, NOTHING, FIRST_MAP },
	{ 0x322000, 0x322FFF, NOTHING, SECOND_MAP }, { 0x100000, 0x100001, NOISE, LATCH }, { 0x100002, 0x100003, NOISE, BANK },
	{ 0x100004, 0x10000F, NOISE, NOTHING }, THE_END };
static const struct Where suprtrioPlaces[] = { { 0xF00000, 0xF07FFF, RAM, RAM }, { 0x700000, 0x700FFF, SPRITES, SPRITES },
	{ 0xA00000, 0xA0000F, CONTROL, CONTROL }, { 0xA20000, 0xA20FFF, FIRST_MAP, FIRST_MAP }, { 0xA22000, 0xA22FFF, SECOND_MAP, SECOND_MAP },
	{ 0xCF0000, 0xCF05FF, COLORS, COLORS }, { 0xE00000, 0xE00001, PLAYERS, BANK }, { 0xE40000, 0xE40001, SYSTEM, NOTHING },
	{ 0xE80002, 0xE80003, SWITCHES, NOTHING }, { 0xEC0000, 0xEC0001, NOTHING, LATCH }, { 0xEE0000, 0xEE0001, NOTHING, ANSWER }, THE_END };

#define MOVED .right = { { -5, -3 }, { -1, 1 } }
#define TUMBLEB .hertz = 14000000, .refresh = 58, .blank = 529, .real = true, .colors = BLUE_FIRST, MOVED
#define UNICO_BOARD .hertz = 12000000, .refresh = 60, .blank = 529, .maps = TILE_FIRST, .colors = RED_FIRST, .lastClear = true, MOVED, \
	.prepare = prepareTiles, .sound = &fncywldSound
#define SEMICOM .hertz = 15000000, .refresh = 60, .blank = 2400, .places = semicomPlacesMain, .prepare = prepareTiles, .sound = &semicomSound
#define MOVED_DOWN .right = { { -5, -5 }, { -1, -1 } }, .down = { 0, 2 }

static const struct Machine machines[] = {
	{ .name = "tumblepb", TUMBLEB, .places = tumblebPlaces, .prepare = prepareTiles, .sound = &plainSound },
	{ .name = "tumblepba", TUMBLEB, .places = tumblebaPlaces, .prepare = prepareSprites, .sound = &plainSound },
	{ .name = "tumbleb2", TUMBLEB, .places = tumbleb2Places, .prepare = prepareTiles, .sound = &tunesSound },
	{ .name = "jumpkids", .hertz = 12000000, .refresh = 60, .blank = 529, .colors = BLUE_FIRST, MOVED, .places = jumpkidsPlacesMain,
		.prepare = prepareJumpkids, .sound = &jumpkidsSound },
	{ .name = "pangpang", .hertz = 14000000, .refresh = 58, .blank = 1529, .real = true, .colors = BLUE_FIRST, MOVED, .maps = COLOR_FIRST,
		.places = pangpangPlaces, .prepare = prepareTiles, .sound = &pangpangSound },
	{ .name = "suprtrio", .hertz = 14000000, .real = true, .colors = FIVE_BITS, .backwards = true, .right = { { -6, -6 }, { -2, -2 } },
		.places = suprtrioPlaces, .banks = ITS_LOWEST, .prepare = prepareSuprtrio, .sound = &suprtrioSound },
	{ .name = "fncywld", UNICO_BOARD, .places = fncywldPlaces },
	{ .name = "magipur", UNICO_BOARD, .places = magipurPlaces, .programAt = 0xF00000 },
	{ .name = "htchctch", SEMICOM, .colors = FIVE_BITS, MOVED },
	{ .name = "htchctch_mcu", SEMICOM, .colors = FIVE_BITS, MOVED },
	{ .name = "chokchok", SEMICOM, .colors = BLUE_FIRST, .banks = DOUBLED, MOVED },
	{ .name = "cookbib", SEMICOM, .colors = FIVE_BITS, MOVED_DOWN },
	{ .name = "cookbib_mcu", SEMICOM, .colors = FIVE_BITS, MOVED_DOWN, .hiddenAt = 0x200 },
	{ .name = "metlsavr", SEMICOM, .colors = BLUE_FIRST, .banks = DOUBLED, MOVED_DOWN, .opm = 3579545 },
	{ .name = "bcstory", SEMICOM, .colors = FIVE_BITS, .right = { { 8, -3 }, { 8, 1 } }, .answers = true },
	{ .name = "semibase", SEMICOM, .colors = FIVE_BITS, .right = { { -2, -2 }, { -1, -1 } }, .answers = true, .fourCoins = true, .undumped = 0x2000 },
	{ .name = "sdfight", SEMICOM, .colors = FIVE_BITS, .right = { { -5, -5 }, { -1, -1 } }, .down = { -16, 0 }, .tall = true },
	// (Three boards of one machine that differ in what the set's own start does)
	{ .name = "carket", SEMICOM, .colors = FIVE_BITS, .banks = DOUBLED, MOVED },
	{ .name = "wlstar", SEMICOM, .colors = FIVE_BITS, .banks = ONE_BIT, MOVED_DOWN },
	{ .name = "wondl96", SEMICOM, .colors = FIVE_BITS, .banks = ONE_BIT, MOVED_DOWN, .hiddenAt = 0x200 },
};

// --- The picture ---

static uint32_t hues[COLOR_WORDS];
static uint16_t spriteDots[DECO52_LINES * WIDTH];

static void huesMake(void) {
	unsigned const turn = hw.machine->lastClear ? 15 : 0;  // (its tiles are loaded with their colors the other way round)
	for (unsigned i = 0; i < COLOR_WORDS; i++) {
		uint32_t const word = board.colors[i ^ turn];
		if (hw.machine->colors == FIVE_BITS) {
			uint32_t const five = (word & 31) << 16 | (word >> 5 & 31) << 8 | (word >> 10 & 31);
			hues[i] = five << 3 | (five >> 2 & 0x070707);
		} else {
			uint32_t const first = word & 15, second = word >> 4 & 15, third = word >> 8 & 15;
			hues[i] = (hw.machine->colors == BLUE_FIRST ? first << 16 | second << 8 | third : third << 16 | second << 8 | first) * 17;
		}
	}
}

static void fieldDraw(unsigned field, bool turned, int y, uint32_t* out) {
	const struct Machine* const m = hw.machine;
	bool const small = !field && !m->backwards && board.control[6] & 0x80;
	const struct ArcTiles* const tiles = &hw.tiles[small ? SMALL : LARGE];
	if (!tiles->count) {
		return;
	}
	unsigned const size = small ? 8 : 16, wide = 64 * size, high = (small && m->tall ? 64 : 32) * size;
	unsigned const unico = m->maps == TILE_FIRST, colors = unico ? (field || small ? 0x400 : 0x200) : field ? 0x200 : 0x100;
	const uint16_t* const map = board.map[field];
	uint16_t const right = board.control[field ? 3 : 1], down = board.control[field ? 4 : 2];
	unsigned const x0 = (m->backwards ? 0u - right : right) + (unsigned) m->right[field][turned];
	unsigned const line = ((unsigned) (turned ? 255 - y : y) + (m->backwards ? 0u - down : down) + (unsigned) m->down[field]) % high;
	unsigned const row = line / size, within = line % size;
	for (unsigned x = 0; x < WIDTH;) {
		unsigned const at = (x0 + x) % wide, column = at / size, first = at % size;
		unsigned const tile = small ? row * 64 + column : (column & 31) + row * 32 + (column & 32) * 32;
		uint32_t code;
		unsigned color;
		if (m->maps == PLAIN) {
			uint16_t const word = map[tile % MAP_WORDS];
			code = (word & 0xFFFu) | (small ? board.bank : board.bank >> 2), color = word >> 12;
		} else {
			uint16_t const one = map[2 * tile % MAP_WORDS], two = map[(2 * tile + 1) % MAP_WORDS];
			code = unico ? one & 0x1FFF : field ? (two & 0xFFFu) + 0x1000 : two & 0x1FFFu;
			color = unico ? two & 31 : one >> 12;
		}
		const uint8_t* const dots = tiles->dots + ((size_t) (code % tiles->count) * size + within) * size;
		const uint32_t* const its = hues + colors + color * 16;
		for (unsigned i = first; i < size && x < WIDTH; i++, x++) {
			if (dots[i] || field) {
				out[turned ? WIDTH - 1 - x : x] = its[dots[i]];
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	bool const turned = !hw.machine->backwards && board.control[0] & 0x80;
	unsigned const mask = hw.machine->maps == TILE_FIRST ? 31 : 15;
	huesMake();
	deco52Draw(board.sprites, hw.machine->places == semicomPlacesMain || hw.machine->backwards ? 0x800 : 0x400, &hw.sprites, turned, board.frames & 1, TOP,
		BOTTOM, spriteDots);
	for (int y = TOP; y < BOTTOM; y++) {
		uint32_t* const out = arcPicture + (size_t) (y - TOP) * WIDTH;
		const uint16_t* const sprites = spriteDots + (size_t) y * WIDTH;
		fieldDraw(1, turned, y, out);
		fieldDraw(0, turned, y, out);
		for (unsigned x = 0; x < WIDTH; x++) {
			if (sprites[x]) {
				out[x] = hues[(sprites[x] >> 8 & mask) * 16 + (sprites[x] & 15)];
			}
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.hidingClock.hertz = 15000000 / ARC_8051_DIVIDER, board.hidingClock.base = HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	arc8051Loaded(&board.hiding);
	clocksSet();
	board.clock.rest %= board.clock.base, board.hidingClock.rest %= board.hidingClock.base;
	board.late &= 1, board.hidden &= 1;
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	free(hw.samples.data);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tilegfx"), *const sprites = arcMemory("sprgfx");
	if (!tiles || !sprites) {
		return false;
	}
	uint32_t const bits = (uint32_t) tiles->size * 8, half = bits / 2;
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { half + 8, half, 8, 0 } };
	struct ArcLayout large = { .width = 16, .height = 16, .planes = 4, .count = half / 512, .step = 512, .plane = { half + 8, half, 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i < 8 ? 256 + i : i - 8, large.y[i] = i * 16;
		if (i < 8) {
			small.x[i] = i, small.y[i] = i * 16;
		}
	}
	struct ArcLayout its = large;
	uint32_t const spritesHalf = (uint32_t) sprites->size * 4;
	its.count = spritesHalf / 512, its.plane[0] = spritesHalf + 8, its.plane[1] = spritesHalf;
	if (hw.machine->backwards) {  // suprtrio: each plane has a quarter of the memory, with some of a tile's lines in each other's places
		static const uint8_t lines[16] = { 1, 0, 2, 3, 5, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
		uint32_t const quarter = bits / 4;
		large = (struct ArcLayout) { .width = 16, .height = 16, .planes = 4, .count = quarter / 256, .step = 256,
			.plane = { 2 * quarter, 0, 3 * quarter, quarter } };
		for (unsigned i = 0; i < 16; i++) {
			large.x[i] = i < 8 ? i : 128 + i - 8, large.y[i] = lines[i] * 8u;
		}
	}
	if (!arcTilesLoad(&hw.tiles[SMALL], tiles, &small) || !arcTilesLoad(&hw.tiles[LARGE], tiles, &large) || !arcTilesLoad(&hw.tiles[SPRITE], sprites, &its)) {
		return false;
	}
	for (unsigned set = 0; hw.machine->lastClear && set < TILE_SETS; set++) {
		size_t const dots = (size_t) hw.tiles[set].count * (set == SMALL ? 64 : 256);
		for (size_t i = 0; i < dots; i++) {
			hw.tiles[set].dots[i] ^= 15;
		}
	}
	return true;
}

static void pagesMap(const struct ArcMemory* program) {
	const struct Where* const places = hw.machine->places;
	uint32_t at = 0;
	for (unsigned i = 0; places[i].to; i++) {
		const struct Where* const w = &places[i];
		uint32_t const words = (w->to - w->from + 1) >> 1;
		if (w->read == RAM) {
			hw.ramAt[i] = (uint16_t) at, at += words;
		}
		uint32_t const pages = ((words << 1) >> ARC_68K_PAGE) << ARC_68K_PAGE;
		if (!pages || w->from & ((1 << ARC_68K_PAGE) - 1)) {
			continue;
		}
		uint16_t *const read = wordOf(w->read, i, 0), *const write = wordOf(w->write, i, 0);
		if (read || write) {
			arc68kMap(&bus, w->from, w->from + pages - 1, read, write);
		}
	}
	uint32_t const from = hw.machine->programAt;
	arc68kMap(&bus, from, from + (uint32_t) program->size - 1, program->data, NULL);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const char* const set = arcGame.wiredAs->name;
	// Three sets have a board of their own in the way of its register, which MAME sees to with the set, not with the machine
	const char* const name = !strcmp(set, "carket") || !strcmp(set, "wlstar") || !strcmp(set, "wondl96") ? set : arcGame.set->machine;
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const hidden = arcMemory("protection");
	if (!m || !program || program->size < 0x80000 || !arcMemory("oki")) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	m->prepare();
	const struct ArcMemory* const audio = arcMemory("audiocpu");
	if (!tilesLoad() || (m->sound->cpu != DECO_NOBODY && (!audio || audio->size < 0x10000))) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	hw.players = arcPort("PLAYERS"), hw.system = arcPort("SYSTEM"), hw.switches = arcPort("DSW");
	hw.sprites = (struct Deco52Look) { .tiles = &hw.tiles[SPRITE], .width = WIDTH, .copy = true };
	hw.hides = hidden && hidden->size >= 0x2000;
	if (hw.hides) {
		hw.hidingBus = (struct Arc8051Bus) { .rom = hidden->data, .mask = 0x1FFF, .out = hidingOut };
	}

	bool const real = m->real && (!arcMameLike || !(m->refresh > 0));
	hw.length = LINES * LINE, hw.blank = (LINES - HEIGHT) * LINE;
	if (!real) {
		double const exact = HERTZ / m->refresh;
		hw.length = (uint32_t) exact, hw.remainder = partOfTick(exact);
		hw.blank = (uint32_t) ((uint64_t) m->blank * HERTZ / MICRO);
	}

	memset(&bus, 0, sizeof(bus));
	bus.acknowledge = acknowledge, bus.readOther = wordRead, bus.writeOther = wordWrite;
	arcWordsToHost(program->data, program->size);
	pagesMap(program);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = real ? (double) HERTZ / hw.length : m->refresh;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), 0x4000, 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprites, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[0], 0x2000, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[1], 0x2000, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.colors, 0x1000, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct DecoSound sound = *m->sound;
	sound.program = audio ? audio->data : NULL;
	sound.samples[0] = hw.samples.data ? &hw.samples : arcMemory("oki");
	sound.opm = m->opm ? m->opm : sound.opm;
	decoSoundLoad(&sound, HERTZ);
	return true;
}

// --- Running ---

static void power(void) {
	enum { HIDDEN_BYTES = 0x200, VECTORS = 0x80 };
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.noise = 0x9D14ABD7;
	for (unsigned i = 0; i < hw.machine->undumped; i++) {
		noise();
	}
	const struct ArcMemory* const shown = arcMemory("user1");  // what the second processor would write, where only that is known
	for (unsigned i = 0; shown && i < HIDDEN_BYTES / 2 && 2 * i + 1 < shown->size; i++) {
		board.ram[i] = (uint16_t) (shown->data[2 * i] << 8 | shown->data[2 * i + 1]);
	}
	if (hw.machine->programAt) {  // magipur: its 68000 starts from its RAM, so something fills that before
		memcpy(board.ram, arcMemory("maincpu")->data, VECTORS);
	}
	board.hidden = !hw.hides;
	arc8051Reset(&board.hiding);
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void runTo(uint64_t ticks) {
	if (!board.hidden) {
		arc8051Run(&board.hiding, &hw.hidingBus, arcCycles(&board.hidingClock, ticks));
	}
	arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, ticks, mameRate()));
}

// From one blank's start to the next
static void frame(void) {
	uint64_t const rest = (uint64_t) board.rest + hw.remainder;
	hw.began = board.rest != 0;
	clocksSet();
	hw.ticks = hw.length + (uint32_t) (rest >> 32), board.rest = (uint32_t) rest;
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);
		if (hw.machine->sound->okiFixed[0] == 0x38000) {
			tuneStart(0);
		}
	}
	board.late = 0;
	for (unsigned line = 1; !board.hidden && line < LINES; line++) {
		runTo((uint64_t) hw.ticks * line / LINES);
	}
	runTo(hw.ticks);
	draw();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(hw.ticks, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	int64_t const passed = arcClockFrame(&board.hidingClock, hw.ticks);
	board.hiding.clock -= board.hidden ? 0 : passed;
}

static void mode(void) {
}

const struct ArcBoard tumblebBoard = { "boards after Data East's of 1991, by other makers", load, unload, power, frame, mode };
