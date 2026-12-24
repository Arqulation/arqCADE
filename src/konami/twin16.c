/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/twin16.cpp and twin16_v.cpp (BSD-3-Clause). */

#include "twin16.h"
#include "small.h"

#include <string.h>

// Everything on the picture's side comes from 18.432 MHz: dots of 6.144 MHz, 384 to a line and 264 lines. Times are in dots.
enum { MAIN_HERTZ = 9216000, SOUND_HERTZ = 3579545, SPEECH_HERTZ = 640000 };
enum { FIRST = 16, BLANK = 240, WIDTH = 320 };
enum { MAIN, SOUND, SUB };                            // processors: fround has no second 68000
enum { SYSTEM, P1, P2, P3, DSW1, DSW2, DSW3 };        // ports
enum { ON_BLANK = 5, FROM_OTHER = 6 };                // interrupts
enum { SHARED = 0x2000, WORK = 0x2000, COLORS = 0x800, MAP = 0x1000, FRONT = 0x2000, SPRITES = 0x2000, LIST = 0x1800, LIST_SIZE = 0x800 };  // words
enum { TILES = 0x20000, SHAPES = 0x10000, BATTERY_BANKS = 32, BATTERY = 0x200 };
enum { SOUND_RAM = 0x800 };                           // small.ram

static struct {
	uint16_t shared[SHARED], work[WORK], subWork[WORK];  // in the 68000s' words, as all of these
	uint16_t colors[COLORS], maps[2][MAP], front[FRONT];
	uint16_t sprites[SPRITES], made[LIST_SIZE], shown[LIST_SIZE];  // its list, that of the picture before, and what is on the screen
	uint16_t tiles[TILES], shapes[SHAPES];            // the tiles' dots, and those of the sprites that a program makes
	int64_t busyUntil;                                // the sprites' chip, in dots of the present frame
	uint16_t control, subControl, picture;            // the registers of the two 68000s, and of the picture
	uint16_t across[3], down[3];                      // where the sprites and the two maps begin
	uint8_t banks[4];                                 // fround's: which part of its tiles each quarter of the numbers means
	uint8_t bank, waits, latch;                       // of the battery RAM; that a list hasn't been made since the last picture
	uint8_t spare;
} board;
static uint16_t battery[BATTERY_BANKS * BATTERY];     // cuebrickj's, a part of its state

static struct {
	const uint16_t* front;                            // the front map's tiles
	const uint16_t* sprites;                          // ROMs, and how many words they have
	const uint16_t* tiles;
	uint32_t frontSize, spritesSize, tilesSize;
} hw;

enum Control { SPRITES_STAY = 0x40, BLANK_ASKS = 0x20, SUB_ASKED = 0x10, SOUND_ASKED = 0x08 };
enum SubControl { SHAPES_BANK = 4, SUB_BLANK_ASKS = 2, MAIN_ASKED = 1 };
enum Picture { TURN_Y = 1, TURN_X = 2, PRI_0 = 4, PRI_1 = 8, TILES_TURN = 0x20 };

static bool alone(void) {                             // fround's board
	return hw.tiles != NULL;
}

// --- The sprites' list ---

// A program writes either the list that is shown, or a longer one of places in its whole world, from which the chip makes the other. How long that
// takes is a guess: four lines.
static void listMake(void) {
	enum { STEP = 0x28, ON = 0x8000, WORDS = 4 };
	uint16_t* const list = board.sprites + LIST;
	board.busyUntil = (int64_t) smallNow() < board.busyUntil ? board.busyUntil : (int64_t) smallNow() + 4 * SMALL_DOTS;
	memset(list, 0xFF, LIST_SIZE * sizeof(list[0]));
	for (const uint16_t* s = board.sprites; s < list; s += STEP) {
		if (s[0] & ON) {
			uint16_t* const to = list + (s[0] & 0xFF) * WORDS;
			uint16_t const x = (uint16_t) (s[4] << 8 | s[5] >> 8), y = (uint16_t) (s[6] << 8 | s[7] >> 8);
			to[0] = s[3], to[1] = (uint16_t) (x - board.across[0]), to[2] = (uint16_t) (y - board.down[0]), to[3] = ON | (s[2] & 0x3FF);
		}
	}
	board.waits = 0;
}

static void listShow(void) {
	uint16_t* const list = board.sprites + LIST;
	board.busyUntil = board.busyUntil > 0 ? board.busyUntil : 4 * SMALL_DOTS;
	if (board.control & SPRITES_STAY) {
		memcpy(board.shown, list, sizeof(board.shown));
		return;
	}
	if (board.waits) {
		listMake();
	}
	board.waits = 1;
	memcpy(board.shown, board.made, sizeof(board.shown));
	memcpy(board.made, list, sizeof(board.made));
}

// --- The 68000s ---

static uint16_t withMask(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static void controlWrite(uint16_t data, uint16_t mask) {
	uint16_t const old = board.control, now = withMask(old, data, mask), rises = now & ~old;
	board.control = now;
	if (rises & SOUND_ASKED) {
		smallTo(SOUND);
		smallIrqOnce(SOUND);
	}
	if (old & ~now & SPRITES_STAY) {
		listMake();
	}
	if ((rises & SUB_ASKED) && !alone()) {
		smallLevelOnce(SUB, FROM_OTHER);
	}
}

static void pictureWrite(unsigned at, uint16_t data, uint16_t mask) {
	if (at == 0) {
		board.picture = withMask(board.picture, data, mask);
		smallHw.turnX = board.picture & TURN_X, smallHw.turnY = board.picture & TURN_Y;
	} else if (at < 7) {
		uint16_t* const place = at & 1 ? &board.across[at / 2] : &board.down[at / 2 - 1];
		*place = withMask(*place, data, mask);
	}
}

static void banksWrite(uint16_t data, uint16_t mask) {
	for (unsigned i = 0; i < 4; i++) {
		board.banks[i] = mask >> (4 * i) & 15 ? data >> (4 * i) & 15 : board.banks[i];
	}
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address & ~1u) {
	case 0x0A0000: return (uint16_t) smallPort(SYSTEM);
	case 0x0A0002: return (uint16_t) smallPort(P1);
	case 0x0A0004: return (uint16_t) smallPort(P2);
	case 0x0A0006: return alone() ? 0 : (uint16_t) smallPort(P3);
	case 0x0A0010: return (uint16_t) smallPort(DSW2);
	case 0x0A0012: return (uint16_t) smallPort(DSW1);
	case 0x0A0018: return (uint16_t) smallPort(DSW3);
	case 0x0C000E: return (int64_t) smallNow() < board.busyUntil;
	default: break;
	}
	bool const kept = arcKept.size && address >= 0x0B0000 && address < 0x0B0400;
	return kept ? battery[board.bank % BATTERY_BANKS * BATTERY + (address & 0x3FF) / 2] : 0;
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF;
	if (address >= 0x080000 && address < 0x081000) {  // (two RAMs of eight bits, both on the lower half)
		uint16_t* const color = &board.colors[(address & 0xFFF) / 2];
		*color = low ? data & 0xFF : *color;
	} else if (address >= 0x0C0000 && address < 0x0C0010) {
		pictureWrite((address & 15) / 2, data, mask);
	} else if (arcKept.size && address >= 0x0B0000 && address < 0x0B0400) {
		uint16_t* const word = &battery[board.bank % BATTERY_BANKS * BATTERY + (address & 0x3FF) / 2];
		*word = withMask(*word, data, mask);
	}
	switch (address & ~1u) {
	case 0x0A0000: controlWrite(data, mask); break;
	case 0x0A0008:
		smallTo(SOUND);
		board.latch = low ? (uint8_t) data : board.latch;
		break;
	case 0x0A0010: smallWatchdog(); break;
	case 0x0B0400: board.bank = mask & 0xFF00 ? data >> 8 : board.bank; break;
	case 0x0E0000:
		if (alone()) {
			banksWrite(data, mask);
		}
		break;
	default: break;
	}
}

static void shapesMap(void) {
	enum { BANKED = 0x80000 };                        // words
	unsigned const bank = board.subControl & SHAPES_BANK ? 0x40000 : 0;
	smallMap16(SUB, 0x700000, 0x77FFFF, hw.spritesSize >= 2 * BANKED ? hw.sprites + BANKED + bank : NULL, NULL);
}

static void subWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if ((address & ~1u) == 0x0A0000) {
		uint16_t const old = board.subControl, now = withMask(old, data, mask);
		board.subControl = now;
		if (now & ~old & MAIN_ASKED) {
			smallLevelOnce(MAIN, FROM_OTHER);
		}
		if ((now ^ old) & SHAPES_BANK) {
			shapesMap();
		}
	}
}

static void line(unsigned n) {
	if (n != BLANK) {
		return;
	}
	board.busyUntil -= (int64_t) smallHw.lines * smallHw.dots;
	listShow();
	if (board.control & BLANK_ASKS) {
		smallLevelOnce(MAIN, ON_BLANK);
	}
	if (!alone() && (board.subControl & SUB_BLANK_ASKS)) {
		smallLevelOnce(SUB, ON_BLANK);
	}
}

// --- The sound side ---

enum { FM, PCM, SPEECH };

static void volumeOut(unsigned port, uint8_t data) {
	(void) port;
	smallSoundVolume(PCM, 0, (uint8_t) ((data >> 4) * 0x11), 0);
	smallSoundVolume(PCM, 1, 0, (uint8_t) ((data & 15) * 0x11));
}

static uint8_t soundRead(uint16_t address) {
	if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		return smallSoundRead(PCM, address & 15);
	}
	switch (address) {
	case 0xA000: return board.latch;
	case 0xC000: case 0xC001: return smallSoundRead(FM, address & 1);
	case 0xF000: return !smallSoundRead(SPEECH, 0);
	default: return 0;
	}
}

static void soundWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		smallSoundWrite(PCM, address & 15, data);
		return;
	}
	switch (address) {
	case 0x9000: smallSoundWrite(SPEECH, 2, data >> 1 & 1); break;
	case 0xC000: case 0xC001: smallSoundWrite(FM, address & 1, data); break;
	case 0xD000: smallSoundWrite(SPEECH, 0, data); break;
	case 0xE000: smallSoundWrite(SPEECH, 1, !(data & 1)); break;
	default: break;
	}
}

// --- The picture ---

// What a map's dot does to the sprites over it. A sprite's dot takes its place even where it is hidden, and so does its shadow: there is never
// another sprite's beneath.
enum Mark { HIDES = 1, NO_SHADOW = 2, TAKEN = 4 };
enum { ALL_TILES = 3, ONLY_PLAIN = 1, ONLY_MARKED = 2 };  // those whose highest color bit is 0, and is 1

static uint32_t eight(const uint16_t* words) {        // dots, the first in the highest four bits
	return (uint32_t) words[0] << 16 | words[1];
}

static uint32_t tileRow(unsigned number, unsigned row) {
	enum { WORDS = 16, HIGHEST = 0x7FF };
	if (alone()) {
		uint32_t const at = ((uint32_t) board.banks[number >> 11] << 11 | (number & HIGHEST)) * WORDS + 2 * row;
		return at + 1 < hw.tilesSize ? eight(hw.tiles + at) : 0;
	}
	return eight(board.tiles + number * WORDS + 2 * row);
}

// opaque: a dot of number 0 is drawn too, though it leaves no mark
static void mapDraw(struct KonamiPicture* p, unsigned n, unsigned which, bool opaque, uint8_t mark) {
	enum { SIDE = 512, COLUMNS = 64 };
	unsigned const x = (unsigned) (board.across[n + 1] + p->left) % SIDE, turn = board.picture & TILES_TURN ? 7 : 0;
	for (int y = p->from; y < p->to; y++) {
		unsigned const at = (unsigned) (y + p->top + board.down[n + 1]) % SIDE;
		const uint16_t* const row = board.maps[n] + at / 8 * COLUMNS;
		uint16_t* const dots = p->dots + (size_t) y * (size_t) p->width;
		uint8_t* const marks = p->marks + (size_t) y * (size_t) p->width;
		for (int left = -(int) (x % 8), column = (int) (x / 8); left < p->width; left += 8, column++) {
			unsigned const tile = row[(unsigned) column % COLUMNS];
			uint32_t bits = which >> (tile >> 15) & 1 ? tileRow(tile & 0x1FFF, (at % 8) ^ turn) : 0;
			if (!bits && !(opaque && which >> (tile >> 15) & 1)) {
				continue;
			}
			unsigned const color = 0x200 + n * 0x80 + (tile >> 13) * 16;
			for (int i = left; i < left + 8; i++, bits <<= 4) {
				unsigned const dot = bits >> 28;
				if ((dot || opaque) && i >= 0 && i < p->width) {
					dots[i] = (uint16_t) (color | dot), marks[i] |= dot ? mark : 0;
				}
			}
		}
	}
}

static void frontDraw(struct KonamiPicture* p) {
	enum { COLUMNS = 64, WORDS = 16, TURN_ACROSS = 0x2000, TURN_DOWN = 0x4000 };
	for (int y = p->from; y < p->to; y++) {
		unsigned const line = (unsigned) (y + p->top);
		uint16_t* const dots = p->dots + (size_t) y * (size_t) p->width;
		for (int x = 0; x < p->width; x += 8) {
			unsigned const tile = board.front[line / 8 * COLUMNS + (unsigned) (x + p->left) / 8 % COLUMNS];
			uint32_t const at = (tile & 0x1FF) * WORDS + 2 * (tile & TURN_DOWN ? 7 - line % 8 : line % 8);
			uint32_t const bits = at + 1 < hw.frontSize ? eight(hw.front + at) : 0;
			for (int i = 0; bits && i < 8; i++) {
				unsigned const dot = bits >> 4 * (tile & TURN_ACROSS ? i : 7 - i) & 15;
				dots[x + i] = dot ? (uint16_t) ((tile >> 9 & 15) << 4 | dot) : dots[x + i];
			}
		}
	}
}

// Four dots of a sprite. The highest bits of a number choose between the ROMs and the RAM.
static uint16_t shapeAt(uint32_t at) {
	enum { FIRST_ROMS = 0x80000, LAST_ROMS = 0x40000 };
	if (alone()) {
		return hw.sprites[at % hw.spritesSize];
	}
	switch (at >> 18 & 3) {
	case 0: case 1: return hw.sprites[(at & (FIRST_ROMS - 1)) % hw.spritesSize];
	case 2: return hw.sprites[(FIRST_ROMS + (at & (LAST_ROMS - 1)) + (at >> 20 & 1) * LAST_ROMS) % hw.spritesSize];
	default: return board.shapes[at % SHAPES];
	}
}

static void spriteDraw(struct KonamiPicture* p, const uint16_t* s) {
	enum { TURN_ACROSS = 0x100, TURN_DOWN = 0x200, DARK = 15, COLORS_AT = 0x100, GROUP = 4 };
	unsigned const how = s[3];
	int const width = 16 << (how >> 4 & 3), height = 16 << (how >> 6 & 3);
	int const x = (s[1] < WIDTH ? s[1] : s[1] - 0x10000) - p->left, y = (s[2] < 0x100 ? s[2] : s[2] - 0x10000) - p->top;
	// Larger ones begin at even numbers
	unsigned const code = s[0] & ~((height & width) == 64 ? 8u : (height & width) == 32 ? 3u : (height | width) == 48 ? 1u : 0u);
	for (int row = p->from > y ? p->from - y : 0; row < height && y + row < p->to; row++) {
		uint32_t const at = (uint32_t) code * 64 + (uint32_t) ((how & TURN_DOWN ? height - 1 - row : row) * (width / GROUP));
		uint16_t* const dots = p->dots + (size_t) (y + row) * (size_t) p->width;
		uint8_t* const marks = p->marks + (size_t) (y + row) * (size_t) p->width;
		for (int left = 0; left < width; left += GROUP) {
			int const place = x + (how & TURN_ACROSS ? width - GROUP - left : left);
			unsigned const bits = place > -GROUP && place < p->width ? shapeAt(at + (uint32_t) (left / GROUP)) : 0;
			for (int i = 0; bits && i < GROUP; i++) {
				unsigned const dot = bits >> 4 * (how & TURN_ACROSS ? i : GROUP - 1 - i) & 15;
				int const to = place + i;
				if (!dot || to < 0 || to >= p->width || (marks[to] & TAKEN)) {
					continue;
				}
				if (dot == DARK) {
					dots[to] |= marks[to] & NO_SHADOW ? 0 : KONAMI_DARK;
				} else if (!(marks[to] & HIDES)) {
					dots[to] = (uint16_t) (COLORS_AT + (how & 15) * 16 + dot);
				}
				marks[to] |= TAKEN;
			}
		}
	}
}

static void show(struct KonamiPicture* p) {
	enum { WORDS = 4, ON = 0x8000, NONE = 0xFFFF };
	konamiPictureFill(p, 0);
	switch (board.picture & (PRI_0 | PRI_1)) {        // (as the board's PAL has it)
	case 0: case PRI_0:
		mapDraw(p, 1, ALL_TILES, true, 0);
		mapDraw(p, 0, ALL_TILES, false, board.picture & PRI_0 ? HIDES : 0);
		break;
	case PRI_1:
		mapDraw(p, 0, ALL_TILES, true, NO_SHADOW);
		mapDraw(p, 1, ALL_TILES, false, 0);
		break;
	default:
		mapDraw(p, 0, ALL_TILES, true, 0);
		mapDraw(p, 1, ONLY_PLAIN, false, 0);
		mapDraw(p, 1, ONLY_MARKED, false, HIDES | NO_SHADOW);
		break;
	}
	for (int i = LIST_SIZE - WORDS; i >= 0; i -= WORDS) {  // from the front to the back
		const uint16_t* const s = board.shown + i;
		if (s[0] != NONE && (s[3] & ON)) {
			spriteDraw(p, s);
		}
	}
	frontDraw(p);
}

static void colors(uint32_t* to) {
	static uint16_t words[COLORS / 2];
	for (unsigned i = 0; i < COLORS / 2; i++) {
		words[i] = (uint16_t) (board.colors[2 * i] << 8 | (board.colors[2 * i + 1] & 0xFF));
	}
	konamiColorsBgr(words, COLORS / 2, to);
}

// --- Loading ---

static const uint16_t* romLoad(const char* tag, uint32_t* words) {
	const struct ArcMemory* const m = arcMemory(tag);
	*words = m ? (uint32_t) m->size / 2 : 0;
	if (m) {
		arcWordsToHost(m->data, m->size);
	}
	return m ? (const uint16_t*) (const void*) m->data : NULL;
}

static void bothMap(unsigned cpu) {                   // what both 68000s have at the same place
	smallMap16(cpu, 0x000000, 0x03FFFF, smallRom(cpu, 0, 0x40000), NULL);
	smallMap16(cpu, 0x040000, 0x043FFF, board.shared, board.shared);
	smallMap16(cpu, 0x060000, 0x063FFF, cpu == MAIN ? board.work : board.subWork, cpu == MAIN ? board.work : board.subWork);
}

static bool boardLoad(void) {
	uint8_t* const ram = small.ram;
	uint32_t data = 0;
	memset(&hw, 0, sizeof(hw));
	hw.front = romLoad("fixed", &hw.frontSize), hw.sprites = romLoad("gfxrom", &hw.spritesSize), hw.tiles = romLoad("tiles", &hw.tilesSize);
	const uint16_t* const more = romLoad("data", &data);
	const uint8_t* const program = smallRom(SOUND, 0, 0x8000);
	bool const two = smallHw.machine->cpus[SUB].kind != SMALL_NONE;
	if (!hw.front || !hw.spritesSize || two == alone() || !program || !smallRom(MAIN, 0, 0x40000) || (two && !smallRom(SUB, 0, 0x40000))) {
		return false;
	}
	bothMap(MAIN);
	smallMap16(MAIN, 0x080000, 0x080FFF, board.colors, NULL);
	smallMap16(MAIN, 0x100000, 0x103FFF, board.front, board.front);
	smallMap16(MAIN, 0x120000, 0x123FFF, board.maps, board.maps);
	smallMap16(MAIN, 0x140000, 0x143FFF, board.sprites, board.sprites);
	if (two) {
		bothMap(SUB);
		if (data >= 0x10000) {
			smallMap16(SUB, 0x080000, 0x09FFFF, more, NULL);
		}
		smallMap16(SUB, 0x400000, 0x403FFF, board.sprites, board.sprites);
		smallMap16(SUB, 0x480000, 0x483FFF, board.maps, board.maps);
		smallMap16(SUB, 0x500000, 0x53FFFF, board.tiles, board.tiles);
		smallMap16(SUB, 0x600000, 0x6FFFFF, hw.spritesSize >= 0x80000 ? hw.sprites : NULL, NULL);
		smallMap16(SUB, 0x780000, 0x79FFFF, board.shapes, board.shapes);
	} else {
		smallMap16(MAIN, 0x500000, 0x5FFFFF, hw.tilesSize >= 0x80000 ? hw.tiles : NULL, NULL);
		smallMap16(MAIN, 0x600000, 0x6FFFFF, hw.spritesSize >= 0x80000 ? hw.sprites : NULL, NULL);
	}
	smallMap(SOUND, 0x0000, 0x7FFF, program, NULL);
	smallMap(SOUND, 0x8000, 0x87FF, ram, ram);
	arcStatePart(&board, sizeof(board), NULL);
	if (!strcmp(smallHw.machine->name, "cuebrickj")) {
		memset(battery, 0, sizeof(battery));
		arcKept = (struct ArcKept) { (uint8_t*) battery, sizeof(battery) };
		arcStatePart(battery, sizeof(battery), NULL);
	}
	arcWork = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0x060000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, sizeof(board.shared), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.subWork, sizeof(board.subWork), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.front, sizeof(board.front), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0 };
	return true;
}

static void map(void) {
	smallHw.turnX = board.picture & TURN_X, smallHw.turnY = board.picture & TURN_Y;
	if (!alone()) {
		shapesMap();
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(board.made, 0xFF, sizeof(board.made));
}

static void reset(void) {
	board.control = board.subControl = 0;
	board.busyUntil = 0;
	smallSoundWrite(SPEECH, 2, 0);
	smallSoundWrite(SPEECH, 1, 1);
}

static void loaded(void) {
	enum { MOST = SMALL_DOTS * SMALL_LINES };
	board.busyUntil = board.busyUntil < -MOST || board.busyUntil > MOST ? 0 : board.busyUntil;
	for (unsigned i = 0; i < 4; i++) {
		board.banks[i] &= 15;
	}
}

// --- The machines ---

static const struct SmallChip chips[] = {
	{ .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .gain = 1.0, .sides = true },
	{ .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.12, .rom = "k007232", .out = volumeOut },
	{ .kind = SMALL_S_SPEECH, .hertz = SPEECH_HERTZ, .gain = 0.2, .rom = "upd" }, { .kind = SMALL_S_END },
};

#define MACHINE .hertz = SMALL_HERTZ_18, .first = FIRST, .seen = BLANK - FIRST, .ram = SOUND_RAM, .dogWaits = true, .shade = 0.4F, .chips = chips, \
	.ports = { "SYSTEM", "P1", "P2", "P3", "DSW1", "DSW2", "DSW3" }, \
	.load = boardLoad, .power = power, .reset = reset, .map = map, .line = line, .colors = colors, .show = show, .loaded = loaded
#define ONE { .kind = SMALL_68000, .hertz = MAIN_HERTZ, .rom = "maincpu", .read16 = mainRead, .write16 = mainWrite }, \
	{ .kind = SMALL_Z80, .hertz = SOUND_HERTZ, .rom = "audiocpu", .read = soundRead, .write = soundWrite }
#define TWO ONE, { .kind = SMALL_68000, .hertz = MAIN_HERTZ, .rom = "sub", .write16 = subWrite }

static const struct SmallMachine machines[] = {
	{ .name = "twin16", MACHINE, .width = WIDTH, .cpus = { TWO } },
	{ .name = "devilw", MACHINE, .width = WIDTH, .cpus = { TWO }, .turns = 4 },
	{ .name = "fround", MACHINE, .width = WIDTH, .cpus = { ONE } },
	{ .name = "miaj", MACHINE, .left = 8, .width = WIDTH - 16, .cpus = { TWO } },
	{ .name = "cuebrickj", MACHINE, .left = 8, .width = WIDTH - 16, .cpus = { TWO } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard twin16Board = { "Konami Twin16", load, smallUnload, smallPower, smallFrame, smallMode };
