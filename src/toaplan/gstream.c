/* Copyright (c) David Haywood
 * Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's promat/gstream.cpp and f32/f-32.cpp (BSD-3-Clause). */

// Two makers' boards with a Hyperstone E1-32X that does everything itself, but for the sound chips' part:
// Oriental Soft's of 2000 and 2002 (gstream, x2222): three maps of 32x32 tiles and a list of 16x16 sprites, two MSM6295s.
// F2 System's F-E1-32-009 of 1999 (mosaicf2): a picture of 16 bits a dot that the program fills, a YM2151 and an MSM6295.

#include "gstream.h"
#include "../e132.h"
#include "../eeprom.h"
#include "dots.h"
#include "side.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 320, MOST_LINES = 240, FRAMES = 60, TICKS = 12000000, FRAME = TICKS / FRAMES, MICROSECOND = TICKS / 1000000, NO_BLANK = 1,
	RAM = 0x400000, VIDEO = 0x40000, KEPT = 0x2000, MAPS = 3, MAP = 0x200, TILE = 32, SPRITE = 16, LISTED = 832, COLORS = 0x3800, SHOWN_COLORS = 0x1C00,
	BANK = 0x40000, MUSIC = 14318181,
	VIDEO_AT = 0x80000000, SCROLL_AT = 0x4F000000, COLORS_AT = 0x4F400000, KEPT_AT = 0xFFC00000,
};
enum Kind { GSTREAM, X2222, MOSAIC };
static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz;
	uint32_t ram, second;                    // the bytes at 0, and at 40000000
	uint32_t blank;                          // ticks of a frame; the times are MAME's guesses
	uint32_t variables;                      // where the program has them in its memory, for the comparison with MAME
	uint16_t height;
} machines[] = {
	{ "gstream", GSTREAM, 16000000 * 4, RAM, 0, NO_BLANK, 0xC0000, 240 },
	{ "x2222", X2222, 16000000 * 4, RAM, RAM, NO_BLANK, 0x70000, 240 },
	{ "mosaicf2", MOSAIC, 20000000 * 4, RAM / 2, VIDEO, 2500 * MICROSECOND, 0, 224 },
};

static struct {
	const struct Machine* machine;
	const uint8_t *sprites, *tiles[MAPS];
	uint32_t spriteDots, tileDots[MAPS];     // a power of two each
	const uint32_t *inputs[2], *others[2], *switches;
} hw;
static struct {
	struct E132 cpu;
	struct ArcClock clock;
	uint16_t video[0x2000];
	uint16_t color[COLORS];
	uint16_t kept[KEPT / 2];
	uint16_t scroll[2 * MAPS];               // across and down
	uint8_t bank[2];
	uint8_t blank, odd, late;
	uint8_t select, bit, beat;               // the EEPROM's lines
} board;
static uint16_t ram[RAM / 2], second[RAM / 2];
static struct E132Bus bus;
static struct Eeprom settings;

static uint32_t now(void) {
	return (uint32_t) arcTicks(&board.clock, e132Now());
}

// --- The memories that are smaller than the processor's pages ---

static uint16_t* smallAt(uint32_t address) {
	if (address >> 14 == VIDEO_AT >> 14) {
		return &board.video[(address & 0x3FFF) / 2];
	}
	if (address >> 13 == KEPT_AT >> 13) {
		return &board.kept[(address & (KEPT - 1)) / 2];
	}
	return hw.machine->kind == GSTREAM && address - COLORS_AT < sizeof(board.color) ? &board.color[(address - COLORS_AT) / 2] : NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	const uint16_t* const word = hw.machine->kind == MOSAIC ? NULL : smallAt(address);
	return word ? *word : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	// Which way of which map each of the registers from 4F000000 on moves, 2 MiB apart, or 1 MiB
	static const int8_t large[8] = { 4, 5, -1, -1, 0, 1, 2, 3 }, small[16] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 5, 4, 3, 2, 1, 0 };
	uint16_t* const word = hw.machine->kind == MOSAIC ? NULL : smallAt(address);
	if (word) {
		*word = (uint16_t) ((*word & ~mask) | (data & mask));
	} else if (hw.machine->kind != MOSAIC && address >> 24 == SCROLL_AT >> 24 && !(address & 0xFFFFF)) {
		int const n = hw.machine->kind == X2222 ? small[address >> 20 & 15] : address & 0x100000 ? -1 : large[address >> 21 & 7];
		if (n >= 0) {
			board.scroll[n] = data;
		}
	}
}

// --- The ports ---

static bool settingsOut(void) {
	return eepromOut(&settings, (int32_t) (now() / MICROSECOND));
}

static void settingsSet(void) {
	int32_t const at = (int32_t) (now() / MICROSECOND);
	eepromSet(&settings, board.select, board.beat, board.bit, at);
	if (arcMameLike && settings.busy > at + 1) {
		settings.busy = at + 1;              // (it is as fast as that there)
	}
}

static uint32_t gstreamIn(uint32_t port) {
	uint32_t const one = *hw.inputs[0], two = *hw.inputs[1];
	switch (port) {
	case 0x1000: e132Steady(); return one;
	case 0x1004: e132Steady(); return (two & 0x7FFF) | (one & 0x8000);
	case 0x1008: e132Steady(); return 0xFFB0 | (one >> 9 & 1) | (two >> 8 & 2) | (one >> 8 & 4) | (two >> 7 & 8) | (one >> 9 & 0x40);  // both players' coins and starts, and the test switch
	case 0x1014: return sideOkiRead(now(), 0);
	case 0x1018: return sideOkiRead(now(), 1);
	default: return 0;
	}
}

static void gstreamOut(uint32_t port, uint32_t data) {
	uint32_t const at = now();
	switch (port) {
	case 0x100C:                             // two bits for each bit of the banks: what they mean apart isn't known
		sideOkiTo(at, 0), sideOkiTo(at, 1);
		board.bank[0] = (uint8_t) ((data >> 6 & ~(data >> 7) & 1) << 1 | (data >> 2 & data >> 3 & 1));
		board.bank[1] = (uint8_t) ((data >> 4 & ~(data >> 5) & 1) << 1 | (data & data >> 1 & 1));
		break;
	case 0x1014: sideOkiWrite(at, 0, (uint8_t) data); break;
	case 0x1018: sideOkiWrite(at, 1, (uint8_t) data); break;
	default: break;
	}
}

static uint32_t bankPlace(unsigned n, uint32_t at) {
	return board.bank[n] * BANK + at;
}

static uint32_t x2222In(uint32_t port) {
	switch (port) {
	case 0x1000: e132Steady(); return *hw.inputs[0];
	case 0x1001: e132Steady(); return *hw.inputs[1];
	case 0x1002: e132Steady(); return *hw.others[0];
	case 0x1004: e132Steady(); return *hw.switches;
	case 0x100D:                             // the program waits for a change of the highest bit: most likely the sound's side, of which nothing is known
		board.odd ^= 1;
		return (*hw.others[1] & 0x7F) | (board.odd ? 0 : 0x80);
	default: return 0;
	}
}

static uint32_t mosaicIn(uint32_t port) {
	switch (port) {
	case 0x1000: return sideOkiRead(now(), 0);
	case 0x1204: return sideChipRead(now(), 0, 1);
	case 0x1400: e132Steady(); return *hw.inputs[0];
	case 0x1480:
		if (arcMameLike && (e132Pc() == 0x379DE || e132Pc() == 0x379CC)) {
			e132Wait(100);                   // (MAME lets its program wait with fewer rounds)
		}
		e132Steady();
		return (*hw.inputs[1] & ~0x8000u) | (board.blank ? 0 : 0x8000);
	case 0x1500: return settingsOut();
	default: return 0;
	}
}

static void mosaicOut(uint32_t port, uint32_t data) {
	switch (port) {
	case 0x1800: sideOkiWrite(now(), 0, (uint8_t) data); break;
	case 0x1A00: sideChipWrite(now(), 0, 1, (uint8_t) data); break;
	case 0x1A04: sideChipWrite(now(), 0, 0, (uint8_t) data); break;
	case 0x1C00: board.beat = data & 1, settingsSet(); break;
	case 0x1C80: board.select = data & 1, settingsSet(); break;
	case 0x1D00: board.bit = data & 1, settingsSet(); break;
	default: break;
	}
}

static void taken(unsigned line) {
	e132Line(&board.cpu, line, false);
}

// --- The picture ---

static uint32_t colorOf(uint16_t w) {          // blue in the five highest bits, six bits of green
	unsigned const red = w & 31, green = w >> 5 & 63, blue = w >> 11;
	return (red << 3 | red >> 2) << 16 | (green << 2 | green >> 4) << 8 | (blue << 3 | blue >> 2);
}

// The picture before its colors are looked up, with room for the parts of tiles and sprites that lie beside it. 0: nothing is there
static uint16_t shown[MOST_LINES][TILE + WIDTH + TILE];

static inline void eightOver(uint16_t* to, Dots d, uint16_t color) {
	dotsStore(to, dotsPick((Dots) (d != 0), d + color, dotsLoad(to)));
}

// The dots of x2222 are colors already, 16 bits each
static void mapDraw(unsigned map, bool direct) {
	const uint16_t* const cells = board.video + map * MAP;
	unsigned const right = (board.scroll[2 * map] + (direct ? 0u : 2u)) & 0x1FF, down = board.scroll[2 * map + 1];
	for (unsigned y = 0; y < hw.machine->height; y++) {
		unsigned const line = (y + down) & 0x1FF;
		uint16_t* to = shown[y] + TILE - right % TILE;
		for (unsigned x = 0; x < WIDTH + TILE; x += TILE) {
			uint16_t const cell = cells[(line / TILE * 16 + ((right + x) & 0x1FF) / TILE) * 2];
			uint32_t const dots = ((uint32_t) (cell & 0xFFF) * TILE * TILE + line % TILE * TILE) & (hw.tileDots[map] - 1);
			uint16_t const color = (uint16_t) (0x1000 + map * 0x400 + (cell >> 14) * 0x100);
			for (unsigned i = 0; i < TILE; i += 8, to += 8) {
				if (direct) {
					uint16_t eight[8];
					memcpy(eight, hw.tiles[map] + 2 * (size_t) (dots + i), sizeof(eight));
					eightOver(to, dotsLoad(eight), 0);
				} else {
					eightOver(to, dotsWide(hw.tiles[map] + dots + i), color);
				}
			}
		}
	}
}

// (x2222's sprites are in four ROMs that lie behind each other, a dot in each in turn)
static void spriteDraw(const uint16_t* s, int right, int down, bool direct) {
	uint32_t const dots = ((uint32_t) s[1] * SPRITE * SPRITE) & (hw.spriteDots - 1);
	uint16_t const color = (uint16_t) ((s[7] & 31) * 0x100);
	int const side = SPRITE, width = WIDTH;
	if (right <= -side || right >= width) {
		return;
	}
	for (int y = down < 0 ? -down : 0; y < side && down + y < hw.machine->height; y++) {
		uint32_t const at = dots + (uint32_t) (y * side);
		uint16_t* const to = shown[down + y] + TILE + right;
		if (direct) {
			uint16_t line[SPRITE];
			for (unsigned x = 0; x < SPRITE; x++) {
				const uint8_t* const from = hw.sprites + (size_t) (x & 3) * (hw.spriteDots / 2) + (size_t) ((at + x) >> 2) * 2;
				line[x] = (uint16_t) (from[0] | from[1] << 8);
			}
			eightOver(to, dotsLoad(line), 0), eightOver(to + 8, dotsLoad(line + 8), 0);
		} else {
			eightOver(to, dotsWide(hw.sprites + at), color), eightOver(to + 8, dotsWide(hw.sprites + at + 8), color);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	if (hw.machine->kind == MOSAIC) {
		for (unsigned y = 0; y < hw.machine->height; y++) {
			for (unsigned x = 0; x < WIDTH; x++) {
				unsigned const w = second[y * 512 + x], red = w >> 10 & 31, green = w >> 5 & 31, blue = w & 31;
				arcPicture[y * WIDTH + x] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
			}
		}
		return;
	}
	bool const direct = hw.machine->kind == X2222;
	memset(shown, 0, sizeof(shown));
	for (unsigned map = MAPS; map--;) {
		mapDraw(map, direct);
	}
	for (unsigned n = 0; n < LISTED; n++) {    // (as many as there is time for by MAME's reckoning; the lower halves of the maps' words are among them)
		const uint16_t* const s = board.video + n * 8;
		int const x = (s[3] & 0x1FF) - (direct ? 0 : 2), y = s[5] & 0xFF;
		spriteDraw(s, x, y, direct);
		spriteDraw(s, x, y - 0x100, direct);
		spriteDraw(s, x - 0x200, y, direct);
		spriteDraw(s, x - 0x200, y - 0x100, direct);
	}
	static uint32_t colors[0x2000];
	for (unsigned i = 1; i < SHOWN_COLORS && !direct; i++) {
		colors[i] = colorOf(board.color[i]);
	}
	for (unsigned y = 0; y < hw.machine->height; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint16_t const dot = shown[y][TILE + x];
			arcPicture[y * WIDTH + x] = direct ? colorOf(dot) : colors[dot];
		}
	}
}

// --- Loading ---

static bool wordsTo(const char* tag, uint32_t at, uint32_t size) {
	struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size != size) {
		return false;
	}
	arcWordsToHost(from->data, from->size);
	e132Map(&bus, at, at + (size - 1), from->data, NULL);
	return true;
}

static bool dotsAre(const char* tag, unsigned bytes, const uint8_t** to, uint32_t* dots) {
	const struct ArcMemory* const from = arcMemory(tag);
	*to = from ? from->data : NULL;
	*dots = from ? (uint32_t) (from->size / bytes) : 0;
	return *dots && !(*dots & (*dots - 1));
}

// x2222's maps are in two ROMs each that lie beside each other, two bytes of either in turn: they are put together to words
static void wordsJoin(const char* tag) {
	struct ArcMemory* const all = arcMemory(tag);
	for (size_t at = 0; at + 3 < all->size; at += 4) {
		uint8_t* const four = all->data + at;
		uint16_t const two[2] = { (uint16_t) (four[0] | four[2] << 8), (uint16_t) (four[1] | four[3] << 8) };
		memcpy(four, two, sizeof(two));
	}
}

static bool picturesLoad(void) {
	static const char* const tiles[2][MAPS] = { { "gfx2", "gfx3", "gfx4" }, { "bg1", "bg2", "bg3" } };
	bool const direct = hw.machine->kind == X2222;
	bool there = dotsAre(direct ? "sprites" : "gfx1", direct ? 2 : 1, &hw.sprites, &hw.spriteDots);
	for (unsigned map = 0; map < MAPS; map++) {
		there &= dotsAre(tiles[direct][map], direct ? 2 : 1, &hw.tiles[map], &hw.tileDots[map]);
	}
	for (unsigned map = 0; map < MAPS && there && direct; map++) {
		wordsJoin(tiles[direct][map]);
	}
	return there;
}

static bool memoriesLoad(void) {
	switch (hw.machine->kind) {
	case GSTREAM: return wordsTo("maincpu", 0xFFF80000, 0x80000) && wordsTo("maindata", 0x4E000000, 0x200000) && picturesLoad();
	case X2222: return wordsTo("maincpu", 0xFFF00000, 0x100000) && picturesLoad();
	default: return wordsTo("user1", 0xFFF00000, 0x100000) && wordsTo("user2", 0x80000000, 0x1000000);
	}
}

static void stateLoaded(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = TICKS;
	board.clock.rest %= TICKS;
	board.bank[0] &= 3, board.bank[1] &= 3;
	board.odd &= 1, board.blank &= 1, board.late &= 1;
	e132Loaded(&board.cpu);
	eepromLoaded(&settings);
	sideLoaded();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const struct Side sounds[] = {
		[GSTREAM] = { .ticks = TICKS, .place = bankPlace, .oki = { { "oki1", 1000000, true, 1.0 }, { "oki2", 1000000, true, 1.0 } } },
		[X2222] = { .ticks = TICKS },            // (its sound's ROM isn't dumped)
		[MOSAIC] = { .ticks = TICKS, .chip = SIDE_2151, .chips = 1, .chipHertz = MUSIC / 4, .gain = 1.0, .stereo = true, .both = true, .oki = { { "oki", MUSIC / 8, true, 1.0 } } },
	};
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	memset(&bus, 0, sizeof(bus));
	if (!hw.machine || !memoriesLoad() || !sideLoad(&sounds[hw.machine->kind])) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	const struct Machine* const m = hw.machine;
	static const char* const inputs[][2] = { { "IN0", "IN1" }, { "P1", "P2" }, { "P1", "SYSTEM_P2" } };
	hw.inputs[0] = arcPort(inputs[m->kind][0]), hw.inputs[1] = arcPort(inputs[m->kind][1]);
	hw.others[0] = arcPort("SYS"), hw.others[1] = arcPort("IN4"), hw.switches = arcPort("DSW");
	bus.kind = E132_32X;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	bus.in = m->kind == GSTREAM ? gstreamIn : m->kind == X2222 ? x2222In : mosaicIn;
	bus.out = m->kind == GSTREAM ? gstreamOut : m->kind == MOSAIC ? mosaicOut : NULL;
	e132Map(&bus, 0, m->ram - 1, ram, ram);
	if (m->second) {
		e132Map(&bus, 0x40000000, 0x40000000 + m->second - 1, second, second);
	}
	arcOutput.width = WIDTH, arcOutput.height = m->height, arcOutput.frameRate = FRAMES, arcOutput.aspect = 4.0 / 3.0;

	const struct ArcMemory* const first = arcMemory("nvram");  // as it was read from a board
	memset(board.kept, 0xFF, sizeof(board.kept));
	memset(settings.data, 0xFF, sizeof(settings.data));
	if (first && first->size == KEPT) {
		for (size_t i = 0; i < KEPT / 2; i++) {
			const uint8_t* const two = first->data + ((2 * i) ^ 2);  // (each four bytes the other way round)
			board.kept[i] = (uint16_t) (two[1] << 8 | two[0]);
		}
	}
	arcKept = m->kind == GSTREAM ? (struct ArcKept) { (uint8_t*) board.kept, KEPT } : m->kind == MOSAIC ? (struct ArcKept) { settings.data, sizeof(settings.data) } : (struct ArcKept) { NULL, 0 };
	arcWork = (struct ArcWork) { ARC_BIG(ram), m->ram, 0 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) ram + m->variables, 0x20000, m->variables };
	arcWatched[1] = (struct ArcWork) { m->kind == MOSAIC ? (uint8_t*) second : (uint8_t*) board.video, sizeof(board.video), VIDEO_AT };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), COLORS_AT };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.kept, KEPT, KEPT_AT };
	arcStatePart(ram, m->ram, NULL);
	if (m->second) {
		arcStatePart(second, m->second, NULL);
	}
	arcStatePart(&settings, sizeof(settings), NULL);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	static uint16_t kept[KEPT / 2];
	memcpy(kept, board.kept, sizeof(kept));
	memset(&board, 0, sizeof(board));
	if (hw.machine->kind == GSTREAM) {
		memcpy(board.kept, kept, sizeof(kept));
	}
	memset(ram, 0, sizeof(ram));
	memset(second, 0, sizeof(second));
	arcClockSet(&board.clock, (uint64_t) hw.machine->hertz * arcCpuPercent / 100, TICKS);
	eepromPower(&settings, EEPROM_WORDS);
	sidePower();
	e132Power(&board.cpu, &bus);
	board.late = arcMameLike;                // (its screens start at a blank that nobody is told of)
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100;
	if (!board.late) {
		e132Line(&board.cpu, E132_INT1, true);
	}
	board.late = 0;
	board.blank = 1;
	e132Run(&board.cpu, &bus, arcCycles(&board.clock, hw.machine->blank));
	board.blank = 0;
	e132Run(&board.cpu, &bus, arcCycles(&board.clock, FRAME));
	unsigned const n = sideFrame(FRAME, sums);
	draw();
	arcSoundFinish(sums, n);
	eepromFrame(&settings, FRAME / MICROSECOND);
	e132Frame(&board.cpu, arcClockFrame(&board.clock, FRAME));
}

static void mode(void) {
}

const struct ArcBoard gstreamBoard = { "Boards with an E1-32X alone", load, unload, power, frame, mode };
