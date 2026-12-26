/* Copyright (c) Phil Stroffolino, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namconb1.cpp (BSD-3-Clause). */

// Namco's NB-1 and NB-2: a 68EC020 with System 2's six maps and the C355's sprites, and a C75 (an M37702) for the switches and the C352, with which it
// talks through 32 KiB that both see. The NB-2 has the two fields of a C169 besides, banks for its tiles, and most things at other places. Many games ask
// a chip of their own for a number that only it knows.

#include "namconb1.h"
#include "namcoroz.h"
#include "namcovideo.h"
#include "turns.h"
#include "../namcoc352.h"
#include "../c355.h"
#include "../cpu37702.h"
#include "../sets.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAIN, CHIP, CPUS };
enum {
	SECOND = 48384000, LINE = 384 * 8, LINES = 264, FRAME = LINE * LINES, WIDTH = 288, HEIGHT = 224, UNSEEN = LINES - HEIGHT, SEEN = 16,
	MAIN_CYCLE = 2, CHIP_CYCLE = 6, CALLS = SECOND / 60, VOICE = 576, SAMPLE = 1024, SAMPLES = FRAME / SAMPLE,
	WAITS = 300,                             // the C75's cycles for which it lets the 68EC020 go on alone, once it has something for it
	PROGRAM = 0x100000, RAM = 0x10000, SHARED = 0x8000, MORE_AT = 0x208000, MORE = 0x300000 - MORE_AT, SHAPES = 0x20000, FIELD = 0x20000, KEPT = 0x800,
	CHIP_ROM = 0x4000, CHIP_SHARED = 0x4000, CHIP_VOICES = 0x2000, CHIP_DATA = 0x200000, CHIP_DATA_SIZE = 0x80000, SIGNAL = 0x6000,
	CLEAR = 0xFF, SHADOW = 0xFFE, DARK = 0x800, NOTHING = 0xFFFF, PENS = 0x3000,
};

// --- The boards ---

enum Asks { BLANK, PLACE, OTHER, ASKS };     // what the 68EC020 is asked for: at the picture's end, at a line of its choice, and one that nothing here does
static const struct Layout {
	uint32_t maps, mapsControl, colors, keys, registers, kept, banks;
	uint8_t levels[ASKS], answers[ASKS], runs;    // which registers have the levels, are written as an answer, and let the C75 run
	uint8_t bankWords, column;                // and the picture's first column, as the C116 counts
} layouts[2] = {
	{ 0x640000, 0x660000, 0x700000, 0x6E0000, 0x400000, 0x580000, 0x680000, { 4, 1, 2 }, { 9, 6, 7 }, 0x18, 8, 73 },
	{ 0x680000, 0x6C0000, 0x800000, 0xC00000, 0xF00000, 0xA00000, 0x900008, { 0, 2, 1 }, { 4, 6, 5 }, 0x16, 4, 74 },
};
enum { ODD = 0x640000, TILE_BANKS = 0x940000, FIELD_BANKS = 0x980000, FIELDS = 0x700000, FIELDS_CONTROL = 0x740000, DATA = 0x400000 };  // of the NB-2
enum { GUNS = 0x100000, RANDOM = 0x1E4000, SHARED_AT = 0x200000, SHAPES_AT = 0x600000, PLACES_AT = 0x620000 };

static const struct Key {                    // two of the eight longwords answer: one with the number, one with whatever comes
	char init[12];
	uint8_t which, random, up;
	uint32_t answer;
} keys[] = {
	{ "nebulray", 1, 3, 0, 0x16E }, { "gslgr94u", 0, 1, 16, 0x167 }, { "gslgr94j", 3, 3, 0, 0x171 << 16 }, { "sws95", 0, 1, 16, 0x189 },
	{ "sws96", 0, 4, 16, 0x1AA << 16 }, { "sws97", 2, 5, 16, 0x1B2 << 16 }, { "vshoot", 3, 2, 16, 0x170 << 16 }, { "outfxies", 0, 1, 16, 0x186 },
};

enum Event { CHIP_RUNS, CHIP_HELD };

static struct {
	struct Arc68020 cpu;
	struct M37702 chip;
	int64_t at[CPUS];                        // the same clocks, as if they ran at their own pace
	struct Later later;
	struct C352 voices;
	struct NamcoC116 colors;
	struct NamcoC123 maps;
	int64_t calls, wakes;                    // when the C75 is next called, and when it goes on again
	uint32_t random;                         // MAME's own number
	uint16_t count;                          // the last number that came
	uint8_t levels[ASKS], asks;              // asks: a bit for each level that is asked for
	uint8_t port, late;
	uint16_t ram[RAM / 2], shared[SHARED / 2], more[MORE / 2], shapes[2][SHAPES / 2], places[4];  // shapes: now, and as the last blank found them
	uint16_t banks[2][8], tileBanks[8], fieldBanks[8], odd[8], control[NAMCO_C169_CONTROLS];
	uint8_t kept[KEPT];
	uint8_t spare[4];
} board;
static uint16_t field[FIELD / 2];            // the NB-2's

static struct {
	const struct Layout* layout;
	const struct Key* key;
	bool isSecond, isOutfoxies, hasGuns, early;   // early: the line of an interrupt isn't in the part before it
	const uint8_t* said;
	uint8_t* chip;
	uint32_t saidSize;
	const uint32_t *players[4], *others, *guns[4];  // guns: the second's line and column, then the first's
	struct NamcoC123View maps;
	struct NamcoC169View fields;
	struct C355 c355;
	struct Turns turns;
} hw;
static struct Arc68020Bus bus;
static struct M37702Bus chipBus;
static struct ArcStream voices;
static int running = -1;                     // which processor
static int64_t eventAt;                      // or the time of what happens
static int line, drawn;                      // the frame's next line to begin, and how much of the picture is done
static bool waits;                           // the C75 has just given its signal

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}
static int64_t units(void) {
	return running == MAIN ? paced(arc68020Now()) * MAIN_CYCLE : running == CHIP ? board.chip.clock * CHIP_CYCLE : eventAt;
}

// --- The 68EC020's bus ---

static void asksSet(void) {
	board.cpu.irq = board.asks ? 31 - __builtin_clz(board.asks) : 0;
}
static uint8_t askBit(enum Asks what) {
	return (uint8_t) (1u << board.levels[what] & 0xFE);      // (there are seven levels, whatever the register holds)
}
static void ask(enum Asks what) {
	board.asks |= askBit(what);
	asksSet();
}
static void answered(enum Asks what) {
	board.asks &= (uint8_t) ~askBit(what);
	asksSet();
	arc68020Stop();
}

static uint32_t randomNext(void) {
	board.random = 1664525 * board.random + 1013904223;
	return board.random >> 16 | board.random << 16;
}
static uint32_t keyRead(unsigned which) {
	uint16_t const before = board.count;
	do {
		board.count = (uint16_t) randomNext();
	} while (board.count == before);
	return !hw.key ? 0 : (which == hw.key->which ? hw.key->answer : 0) | (which == hw.key->random ? (uint32_t) board.count << hw.key->up : 0);
}
static uint32_t gunRead(unsigned which) {
	unsigned const at = *hw.guns[which >> 1] & 0xFF, far = which & 2 ? 0x26 + at * 288 / 314 : 0xF + at * 224 / 255;
	return (far & 0xFF) << 24;
}

// The words from an address on that aren't plain memory but keep what is written, or NULL
static uint16_t* wordsAt(uint32_t at) {
	const struct Layout* const l = hw.layout;
	unsigned const word = at >> 1;
	if (at >> 3 == PLACES_AT >> 3) {
		return &board.places[word & 3];
	} else if (at >> 6 == l->mapsControl >> 6) {
		return &board.maps.control[word & (NAMCO_C123_CONTROLS - 1)];
	} else if (at >= l->banks && at < l->banks + 2u * l->bankWords) {
		return &board.banks[0][word & (l->bankWords - 1u)];
	} else if (!hw.isSecond) {
		return NULL;
	}
	return at >> 5 == FIELDS_CONTROL >> 5 ? &board.control[word & (NAMCO_C169_CONTROLS - 1)] : at >> 4 == TILE_BANKS >> 4 ? &board.tileBanks[word & 7]
		: at >> 4 == FIELD_BANKS >> 4 ? &board.fieldBanks[word & 7] : at >> 4 == ODD >> 4 ? &board.odd[word & 7] : NULL;
}
static uint8_t* byteAt(uint32_t at) {        // the same for what has bytes
	return at >= hw.layout->kept && at < hw.layout->kept + KEPT ? &board.kept[at - hw.layout->kept] : NULL;
}

static uint32_t spaceRead(uint32_t at, uint32_t mask) {
	at &= 0xFFFFFC;
	const struct Layout* const l = hw.layout;
	const uint16_t* const words = wordsAt(at);
	const uint8_t* const bytes = byteAt(at);
	if (words) {
		return (uint32_t) words[0] << 16 | words[1];
	} else if (bytes) {
		return (uint32_t) bytes[0] << 24 | (uint32_t) bytes[1] << 16 | (uint32_t) bytes[2] << 8 | bytes[3];
	} else if (at >> 15 == l->colors >> 15) {
		uint32_t data = 0;
		for (unsigned i = 0; i < 4; i++) {
			data = data << 8 | (mask >> (24 - 8 * i) & 0xFF ? namcoC116Read(&board.colors, (at & 0x7FFF) + i) : 0);
		}
		return data;
	}
	return at >> 5 == l->registers >> 5 ? 0xFFFFFFFF : at == RANDOM ? randomNext() : at >> 5 == l->keys >> 5 ? keyRead(at >> 2 & 7)
		: hw.hasGuns && at >> 5 == GUNS >> 5 ? gunRead(at >> 2 & 7) : 0;
}

static void registerWrite(unsigned which, uint8_t data) {
	for (unsigned i = 0; i < ASKS; i++) {
		if (which == hw.layout->levels[i]) {
			answered((enum Asks) i);
			board.levels[i] = data & 15;
		} else if (which == hw.layout->answers[i]) {
			answered((enum Asks) i);
		}
	}
	if (which == hw.layout->runs) {              // (once the C75 has come as far)
		laterAdd(&board.later, units(), data & 1 ? CHIP_RUNS : CHIP_HELD, 0);
		arc68020Stop();
	}
}
static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}
static void putBoth(uint16_t* to, uint32_t data, uint32_t mask) {
	put(to, (uint16_t) (data >> 16), (uint16_t) (mask >> 16)), put(to + 1, (uint16_t) data, (uint16_t) mask);
}
static void spaceWrite(uint32_t at, uint32_t data, uint32_t mask) {
	at &= 0xFFFFFC;
	const struct Layout* const l = hw.layout;
	uint16_t* const words = wordsAt(at);
	if (words) {
		putBoth(words, data, mask);
		return;
	} else if (at >> 17 == SHAPES_AT >> 17) {    // (two of the C355's tables are written in two places)
		uint16_t* const to = &board.shapes[0][(at & (SHAPES - 1)) >> 1];
		putBoth(to, data, mask);
		if (at >> 13 == 0x610000 >> 13) {
			putBoth(to - 0x10000 / 2, data, mask);
		} else if (at >> 10 == 0x614000 >> 10) {
			putBoth(to - 0x12000 / 2, data, mask);
		}
		return;
	}
	uint8_t* const bytes = byteAt(at);
	for (unsigned i = 0; i < 4; i++) {
		if (!(mask >> (24 - 8 * i) & 0xFF)) {
			continue;
		}
		uint8_t const byte = (uint8_t) (data >> (24 - 8 * i));
		if (bytes) {
			bytes[i] = byte;
		} else if (at >> 15 == l->colors >> 15) {
			namcoC116Write(&board.colors, (at & 0x7FFF) + i, byte);
		} else if (at >> 5 == l->registers >> 5) {
			registerWrite((at & 0x1F) + i, byte);
		}
	}
}

// --- The C75 ---

static void voicesTo(int64_t at) {
	arcC352To(&board.voices, hw.said, hw.saidSize, at / VOICE, &(struct ArcC352Out) { &voices, NULL });
}
static uint16_t chipRead(uint32_t at, uint16_t mask) {
	(void) mask;
	if (at >> 12 != CHIP_VOICES >> 12) {
		return 0;
	}
	voicesTo(units());
	return arcC352Read(&board.voices, (at & 0xFFF) >> 1);
}
static void chipWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >> 12 == CHIP_VOICES >> 12) {
		voicesTo(units());
		arcC352Write(&board.voices, (at & 0xFFF) >> 1, data, mask);
	} else if (at >> 8 == SIGNAL >> 8) {
		put(&board.shared[(at - CHIP_SHARED) >> 1], data, mask);
		if (at == SIGNAL && data & 0x80) {       // its program leaves the 68EC020 a very short time to see this
			waits = true;
			arc37702Stop();
		}
	}
}
static uint8_t chipIn(unsigned port) {
	if (port == 6) {
		return board.port;
	}
	if (port != 7) {
		return 0xFF;
	}
	switch (board.port & 0xF0) {
	case 0x00: return (uint8_t) *hw.players[3];
	case 0x20: return (uint8_t) *hw.others;
	case 0x40: return (uint8_t) *hw.players[0];
	case 0x60: return (uint8_t) *hw.players[1];
	default: return 0xFF;
	}
}
static void chipOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	board.port = port == 6 ? data : board.port;
}
static uint16_t chipLevel(unsigned input) {      // the third player's switches, for which there was no port left
	static const uint8_t bits[8] = { 6, 5, 4, 0, 1, 2, 3, 7 };
	return *hw.players[2] >> bits[input & 7] & 1 ? 0x80 : 0;
}

// --- The picture ---

static uint16_t dots[WIDTH * HEIGHT], objects[WIDTH * HEIGHT];
static uint8_t layers[WIDTH * HEIGHT];           // which layer each dot is of
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static unsigned bankByte(const uint16_t* words, unsigned which) {
	return words[which >> 1] >> (which & 1 ? 0 : 8) & 0xFF;
}
// The later board's tiles have banks; those of its first game have some address lines crossed, in the dots but not in the outlines
static uint32_t mapBanked(uint16_t code) {
	return (uint32_t) bankByte(board.tileBanks, 8u + (code >> 13)) << 13 | (code & 0x1FFFu);
}
static uint32_t crossed(uint32_t code, unsigned a, unsigned b) {
	uint32_t const differ = (code >> a ^ code >> b) & 1;
	return code ^ (differ << a | differ << b);
}
static uint32_t mapCrossed(uint16_t code) {
	return crossed(code, 6, 8);
}
static uint32_t fieldBanked(uint16_t code, unsigned which) {
	return (uint32_t) bankByte(board.fieldBanks, which * 8 + (code >> 11 & 7u)) << 11 | (code & 0x7FFu);
}
static uint32_t fieldCrossed(uint16_t code, unsigned which) {
	return crossed(fieldBanked(code, which), 4, 6);
}
static uint32_t shapeTile(uint32_t code) {
	unsigned const which = code >> 11 & 7;
	if (!hw.isSecond) {
		return (uint32_t) board.banks[1][which] << 11 | (code & 0x7FF);
	}
	unsigned const bank = bankByte(board.banks[1], which), six = (bank >> 1 & 0x20) | (bank & 0x1F);
	return (hw.isOutfoxies ? crossed(six, 1, 2) : six) << 11 | (code & 0x7FF);
}

// The C355's tables, which are drawn as far to the left and above as the program says
static int away(unsigned which) {
	return ((board.places[which] & 0x1FF) ^ 0x100) - 0x100;
}
static uint16_t shapesRead(enum C355Part part, unsigned word) {
	enum { AWAY_X = 0x26, AWAY_Y = 0x19 };
	static const uint32_t starts[5] = { [C355_SPRITES] = 0, [C355_LIST] = 0x2000 / 2, [C355_WINDOWS] = 0x2400 / 2, [C355_SHAPES] = 0x4000 / 2, [C355_TILES] = 0x8000 / 2 };
	const uint16_t* const from = &board.shapes[1][starts[part]];
	uint16_t const it = from[part == C355_TILES ? word % ((SHAPES - 0x8000) / 2) : word];
	if (part == C355_SPRITES && (word & 6) == 2) {
		return (uint16_t) (it - (word & 1 ? away(0) + AWAY_Y : away(1) + AWAY_X));
	}
	if (part == C355_WINDOWS) {                  // (left, right, top, bottom: ones above 0, or none at all)
		int const far = word & 2 ? away(0) + AWAY_Y : away(1) + AWAY_X;
		return !(word & 1) && from[word | 1] < far ? NOTHING : it < far ? 0 : (uint16_t) (it - far);
	}
	return it;
}
static int shapePriority(unsigned word) {
	return word >> 4 & 15;
}

static void drawTo(int bottom) {                 // the lines up to this one, without it
	int const top = drawn;
	if (bottom <= top) {
		return;
	}
	drawn = bottom;
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		dots[i] = NAMCO_C116_BLACK, layers[i] = 0;
	}
	struct ArcCanvas* const c = &canvas;
	bool const some = namcoC116Window(&board.colors, c, hw.layout->column, SEEN);
	c->top = c->top > top ? c->top : top, c->bottom = c->bottom < bottom ? c->bottom : bottom;
	if (!some || c->top >= c->bottom) {
		return;
	}
	bool const turned = board.maps.control[1] >> 15;
	unsigned const fine = hw.isSecond;
	for (unsigned layer = 0; layer < 8u << fine; layer++) {
		if (fine) {
			namcoC169Draw(c, layers, (uint8_t) layer, field, board.control, &hw.fields, layer);
		}
		if (!fine || !(layer & 1)) {
			namcoC123Draw(c, layers, (uint8_t) layer, &board.maps, &hw.maps, layer >> fine, turned);
		}
	}
	for (int y = c->top; y < c->bottom; y++) {
		for (int i = y * WIDTH + c->left; i < y * WIDTH + c->right; i++) {
			uint16_t const object = objects[i], number = object & 0xFFF;
			if (object != NOTHING && layers[i] <= object >> 12 && (number & 0xFF) != CLEAR) {
				dots[i] = number == SHADOW ? dots[i] | DARK : number;
				layers[i] = object >> 12;
			}
		}
	}
}

static void blankBegins(void) {                  // the sprites for the next picture are drawn, from what they were a frame ago
	c355Draw(&hw.c355, objects);
	memcpy(board.shapes[1], board.shapes[0], sizeof(board.shapes[0]));
	memcpy(board.banks[1], board.banks[0], sizeof(board.banks[0]));
}

// --- Turns ---

static void lineBegins(void) {
	int const which = (line + HEIGHT) % LINES;   // as the picture counts
	if (which == HEIGHT) {
		ask(BLANK);
	}
	if (which == board.colors.registers[5] - 32) {
		if (which < HEIGHT) {
			drawTo(which + !hw.early);
		}
		ask(PLACE);
	}
	line++;
}

static int64_t lineAt(void) {
	return line < LINES ? (int64_t) line * LINE : INT64_MAX;
}
static int64_t next(void) {
	int64_t const times[4] = { laterNext(&board.later), lineAt(), board.calls, board.wakes };
	int64_t first = times[0];
	for (unsigned i = 1; i < 4; i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}
static void happen(int64_t until) {
	struct LaterOne one;
	for (int64_t at = next(); at <= until; at = next()) {
		eventAt = at;
		if (laterTake(&board.later, at, &one)) {
			board.chip.held = one.what == CHIP_HELD;
			if (one.what == CHIP_RUNS) {
				arc37702Reset(&board.chip, &chipBus);
			}
		} else if (lineAt() <= at) {
			lineBegins();
		} else if (board.calls <= at) {
			arc37702Ask(&board.chip, M37702_INT0), arc37702Ask(&board.chip, M37702_INT2);
			board.calls += CALLS;
		} else {
			board.wakes = INT64_MAX;
		}
	}
}

static void runMain(int64_t until) {
	running = MAIN;
	arc68020Run(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	board.at[MAIN] = paced(board.cpu.clock);
	running = -1;
}
static void runChip(int64_t until) {
	running = CHIP;
	arc37702Run(&board.chip, &chipBus, until);
	if (waits) {
		board.chip.clock += WAITS, board.wakes = board.chip.clock * CHIP_CYCLE;
		waits = false;
	}
	board.at[CHIP] = board.chip.clock;
	running = -1;
}

// --- The board ---

static void loadedState(void) {
	arc68020Loaded(&board.cpu);
	arc37702Loaded(&board.chip);
	board.at[MAIN] = paced(board.cpu.clock), board.at[CHIP] = board.chip.clock;
	laterLoaded(&board.later);
	arcC352Loaded(&board.voices);
	arcStreamLoaded(&voices);
	board.calls = board.calls < 0 || board.calls > CALLS ? CALLS : board.calls;
	board.wakes = board.wakes < 0 || (board.wakes > FRAME && board.wakes != INT64_MAX) ? INT64_MAX : board.wakes;
	for (unsigned i = 0; i < ASKS; i++) {
		board.levels[i] &= 15;
	}
	board.asks &= 0xFE, board.late &= 1;
	memset(board.spare, 0, sizeof(board.spare));
	asksSet();
}

static void unload(void) {
	free(hw.chip);
	hw.chip = NULL;
}

static bool pictureLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("c123tmap"), *const masks = arcMemory("c123tmap:mask"), *const shapes = arcMemory("c355spr");
	if (!tiles || tiles->size < 64 || !masks || masks->size < 8 || !shapes || shapes->size < 256) {
		return false;
	}
	hw.maps = (struct NamcoC123View) { tiles->data, masks->data, tiles->size / 64, masks->size / 8, !hw.isSecond ? NULL : hw.isOutfoxies ? mapCrossed : mapBanked,
		hw.isSecond && !hw.isOutfoxies ? mapBanked : NULL, 0x1000, false, false };
	hw.c355 = (struct C355) { .read = shapesRead, .tile = shapeTile, .priority = shapePriority, .dots = shapes->data, .tiles = shapes->size / 256, .clear = CLEAR,
		.colors = 16, .step = 256, .right = WIDTH - 1, .bottom = HEIGHT - 1, .width = WIDTH };
	if (hw.isSecond) {
		const struct ArcMemory *const from = arcMemory("c169roz"), *const outline = arcMemory("c169roz:mask");
		if (!from || from->size < 256 || !outline || outline->size < 32) {
			return false;
		}
		hw.fields = (struct NamcoC169View) { from->data, outline->data, from->size / 256, outline->size / 32, hw.isOutfoxies ? fieldCrossed : fieldBanked, FIELD / 2,
			0x1800, 15, fieldBanked };
	}
	return true;
}

static void switchesLoad(void) {
	static const char *const players[4] = { "P1", "P2", "P3", "P4" }, *const guns[4] = { "LIGHT1_Y", "LIGHT1_X", "LIGHT0_Y", "LIGHT0_X" };
	for (unsigned i = 0; i < 4; i++) {
		hw.players[i] = arcPort(players[i]), hw.guns[i] = arcPort(guns[i]);
	}
	hw.others = arcPort("MISC");
}

static void map(struct ArcMemory* program, struct ArcMemory* data) {
	const struct Layout* const l = hw.layout;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = spaceRead, bus.writeOther = spaceWrite;
	arc68020Map(&bus, 0x000000, PROGRAM - 1, program->data, NULL);
	arc68020Map(&bus, 0x1C0000, 0x1C0000 + RAM - 1, board.ram, board.ram);
	arc68020Map(&bus, SHARED_AT, SHARED_AT + SHARED - 1, board.shared, board.shared);
	arc68020Map(&bus, MORE_AT, MORE_AT + MORE - 1, board.more, board.more);
	arc68020Map(&bus, SHAPES_AT, SHAPES_AT + SHAPES - 1, board.shapes[0], board.shapes[0]);
	arc68020Map(&bus, 0x610000, 0x611FFF, board.shapes[0] + 0x10000 / 2, NULL);
	arc68020Map(&bus, 0x614000, 0x614FFF, board.shapes[0] + 0x14000 / 2, NULL);
	arc68020Map(&bus, l->maps, l->maps + 0xFFFF, board.maps.ram, board.maps.ram);
	if (hw.isSecond) {
		arc68020Map(&bus, DATA, DATA + 0xFFFFF, data->data, NULL);
		arc68020Map(&bus, FIELDS, FIELDS + FIELD - 1, field, field);
	}
	memset(&chipBus, 0, sizeof(chipBus));
	chipBus.readOther = chipRead, chipBus.writeOther = chipWrite, chipBus.in = chipIn, chipBus.out = chipOut, chipBus.level = chipLevel;
	arc37702Map(&chipBus, CHIP_SHARED, CHIP_SHARED + SHARED - 1, (const uint8_t*) board.shared, (uint8_t*) board.shared);
	arc37702Map(&chipBus, SIGNAL, SIGNAL + 0xFF, (const uint8_t*) board.shared + (SIGNAL - CHIP_SHARED), NULL);
	arc37702Map(&chipBus, 0x10000 - CHIP_ROM, 0xFFFF, hw.chip, NULL);
	arc37702Map(&chipBus, CHIP_DATA, CHIP_DATA + CHIP_DATA_SIZE - 1, arcMemory("c75data")->data, NULL);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory *const program = arcMemory("maincpu"), *const data = arcMemory("data");
	const struct ArcMemory *const said = arcMemory("c352"), *const chipData = arcMemory("c75data");
	hw.isSecond = !strcmp(set->machine, "outfxies") || !strcmp(set->machine, "machbrkr"), hw.isOutfoxies = !strcmp(set->machine, "outfxies");
	hw.hasGuns = !strcmp(set->machine, "gunbulet"), hw.early = !strcmp(set->init, "nebulray");
	hw.layout = &layouts[hw.isSecond];
	bool const fine = (hw.isSecond || hw.hasGuns || !strcmp(set->machine, "namconb1")) && program && program->size >= PROGRAM && said && said->size
		&& chipData && chipData->size >= CHIP_DATA_SIZE && (!hw.isSecond || (data && data->size >= 0x100000)) && pictureLoad();
	if (!fine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.chip = arcChipFile("namcoc75", 0x42F539A5, CHIP_ROM);
	if (!hw.chip) {
		snprintf(problem, size, "namcoc75.zip is missing: the program inside the chip that makes the sound");
		return false;
	}
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		hw.key = strcmp(set->init, keys[i].init) ? hw.key : &keys[i];
	}
	arcWordsToHost(program->data, program->size);
	if (hw.isSecond) {
		arcWordsToHost(data->data, data->size);
	}
	hw.said = said->data, hw.saidSize = (uint32_t) said->size;
	switchesLoad();
	map(program, data);

	hw.turns.cpus[MAIN] = (struct TurnsCpu) { runMain, &board.at[MAIN], MAIN_CYCLE, NULL, 0 };
	hw.turns.cpus[CHIP] = (struct TurnsCpu) { runChip, &board.at[CHIP], CHIP_CYCLE, &board.chip.held, 0 };
	hw.turns.count = CPUS, hw.turns.longest = LINE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) SECOND / FRAME, arcOutput.soundRate = SECOND / SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0x1C0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, SHARED, SHARED_AT };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.shapes[0], SHAPES, SHAPES_AT };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.maps.ram, sizeof(board.maps.ram), hw.layout->maps };
	arcStatePart(&board, sizeof(board), loadedState);
	if (hw.isSecond) {
		arcStatePart(field, sizeof(field), NULL);
	}
	arcStatePart(objects, sizeof(objects), NULL);
	arcStreamPart(&voices);
	memset(board.kept, 0xFF, KEPT);
	const struct ArcMemory* const first = arcMemory("eeprom");       // (what the guns' boards were delivered with: where the guns point, and the settings)
	if (first && first->size >= KEPT) {
		memcpy(board.kept, first->data, KEPT);
	}
	return true;
}

static void power(void) {
	static uint8_t before[KEPT];
	memcpy(before, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memset(field, 0, sizeof(field));
	memset(objects, 0xFF, sizeof(objects));
	memcpy(board.kept, before, KEPT);
	waits = false;
	running = MAIN;
	arc68020Power(&board.cpu, &bus);
	running = CHIP;
	arc37702Power(&board.chip, &chipBus);
	running = -1;
	arcC352Power(&board.voices);
	arcStreamSet(&voices, (double) SECOND / VOICE, arcOutput.soundRate, 1.0);
	board.wakes = INT64_MAX, board.random = 0x9D14ABD7;
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	static uint32_t colors[PENS];
	line = board.late ? UNSEEN : 0, drawn = 0, eventAt = 0;
	if (!board.late) {
		blankBegins();
	}
	board.late = 0;
	turnsRun(&hw.turns, 0, FRAME);
	eventAt = FRAME;
	drawTo(HEIGHT);
	namcoC116Colors(&board.colors, colors);
	arcCanvasShow(&canvas, 0, 0, colors);
	voicesTo(FRAME);

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	arcC352Frame(&board.voices, FRAME / VOICE);
	arc68020Frame(&board.cpu, (int64_t) FRAME / MAIN_CYCLE * arcCpuPercent / 100);
	arc37702Frame(&board.chip, FRAME / CHIP_CYCLE);
	board.at[MAIN] = paced(board.cpu.clock), board.at[CHIP] = board.chip.clock;
	laterFrame(&board.later, FRAME);
	board.calls -= FRAME, board.wakes -= board.wakes == INT64_MAX ? 0 : FRAME;
}

static void mode(void) {
}

const struct ArcBoard namconb1Board = { "Namco's NB-1", load, unload, power, frame, mode };
