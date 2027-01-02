/* Copyright (c) R. Belmont, Olivier Galibert, Phil Stroffolino, Acho A. Tang, Nicola Salmoria, Ville Linde
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/konamigx.cpp, konamigx_v.cpp, konamigx_m.cpp and devices/sound/k056800.cpp (BSD-3-Clause). */

// Konami's System GX of 1994, with the ROM boards of its second type: a 68EC020, the maps of a 056832 and the sprites of a 055673 with 4 to 6 bits a
// dot, the 055555 and the 054338 that put them together (gxmix.h), and for the sound a 68000 with two 054539 and a TMS57002, which adds effects.
// Some of the boards have a chip, the ESC, that makes the list of sprites out of what it finds in the work RAM.

#include "../board.h"
#include "../eeprom.h"
#include "../k054539.h"
#include "../tms57002.h"
#include "gxmix.h"
#include "k053936.h"
#include "k053252.h"
#include "k055673.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { RATE = 48000, MAIN_HERTZ = 24000000, SIDE_HERTZ = 8000000, ADPCM_HERTZ = 18432000, DOTS = 8000000 };
enum { LINE = 512, LINES = 264, FRAME = LINE * LINES, BLANK = 240, TOP = 16, LEFT = 24, WIDTH = 288, HEIGHT = 224, SLICE = 2 * LINE };
enum { WORK = 0x20000, SIDE_RAM = 0x10000, LIST = 0x2000, COLORS = 8192, BANKS = 8, EFFECTS = 0x40000, STEPS = 250, LEVELS = 8, SLOW_FRAMES = 12 * DOTS / FRAME + 1 };
enum { ROM_AT = 0x200000, ROM_END = 0x800000, WORK_AT = 0xC00000, BIOS = 0x20000, SIDE_ROM = 0x40000, SETTINGS = 128 };
enum { DMA_SLOW = (342 + 42) * 8, DMA_FAST = (256 + 32) * 8, DMA_SOON = 64 * 8 };
// (dots: how long the sprites' list takes. The last is for the fourth type, whose programs count on an early end: by MAME, not measured.)
// The board's registers
enum { ON_BLANK = 0x01, ON_LINE = 0x02, ON_LIST = 0x04, ON_ESC = 0x10, ON = 0x80, SYNC_BLANK = 0x20, SYNC_LINE = 0x40 };
enum { NOT_ESC = 0x08, NOT_LIST = 0x80, LIST_BUSY = 0x02, READY = 0xFC };
enum { TWO_LIST = 2 * K053247_SPRITES * K053247_WORDS, TWO_MAP = 0x4000, TWO_SIDE = 128, TWO_COLORS = 0x1800, TWO_WIDEST = 576 };  // (boards with two screens)
enum { RUNS = 0x40, ROMS = 0x10, FROM_SPRITE = 0x08, NO_TOP = 0x04, FAST = 0x01 };
enum { BEHIND_RUNS = 0x20 };
#define NOTHING 0xFFFFFFFFu
enum { EFFECTS_RUN = 0x10, TIMER_ON = 0x01 };

enum Esc { ESC_NONE, ESC_SALAMANDER, ESC_GATHER, ESC_COPY };
struct Kind {
	const char* name;                        // a set's, or MAME's for the machine
	uint8_t tileBits, spriteBits;
	int16_t right;                           // the sprites' place from side to side
	int8_t mapsRight;                        // and the maps'
	enum Esc esc;
	uint32_t from;                           // where in the work RAM the ESC finds its objects,
	uint16_t count;                          // and how many
	uint8_t mixAt;                           // where in a tile's word its mix is: the bit, 0 for none
	bool shadowsAbove, fewer, thirdBySecond; // (gxmix.h)
	uint8_t numbered;                        // which bits of a sprite's word are its number, from the fifth on; 0 for the usual way
	bool plain;                              // a sprite's color is its word's lowest five bits
	bool guns;
	bool asksCopies;                         // the ESC's place has a chip that copies parts of the work RAM when asked
	uint16_t left, width;                    // the picture, where it is a wide one
	float loud[2];                           // the second chip's voices 0 to 3 and 4 to 7, where not 1 (from the fourth on for the first game)
	bool copies;                             // it has a chip that copies memory
	bool two;                                // two screens, which the board draws by turns, and a map that turns
	int8_t up;                               // the sprites' place up and down, where not the usual
	bool third;                              // one of the third type: the map that turns is in a ROM, and colors have 15 bits
	bool twice;                              // each dot of the map that turns is two wide
	int8_t maps[K056832_LAYERS], mapsDown;   // the maps' place for those with two screens,
	int8_t turnedRight, turnedDown;          // and that of the map that turns
};

static struct {                              // a part of the state
	uint16_t ram[WORK / 2], sideRam[SIDE_RAM / 2], list[LIST], drawn[TWO_LIST];
	uint16_t colors[2 * COLORS];             // (red, then green and blue)
	struct Arc68020 cpu;
	struct Arc68k side;
	struct ArcClock clock, sideClock, adpcmClock, samples;
	struct K056832 tiles;
	struct K053247 sprites;
	struct K055555 chooser;
	struct K054338 mixer;
	struct K053252 beam;
	struct GxMix mix;
	struct K054539 adpcm[2];
	struct Tms57002 effects;
	int32_t listEnds;                        // when the sprites' list has been taken, in dots, or -1
	uint8_t banks[BANKS];
	uint8_t asks[LEVELS], sideAsks[LEVELS];
	uint8_t wanted, sync, ready, control, sideControl, half;
	uint8_t toSide[4], toMain[2], mailOn, mailWaits;
	uint8_t behind, spare;                   // what chooses the color behind everything
	uint32_t asked;                          // what the chip in the ESC's place shall do, NOTHING for nothing
	uint32_t askClock;
	uint32_t copy[8];                        // the copying chip's registers
	int32_t frames;                          // since it was switched on, as far as anybody asks
} gx;
static struct {                              // what only those with two screens have, another part of the state
	uint16_t colors[2][2 * COLORS], map[TWO_MAP];
	struct K053936 turned;
	uint16_t param;                          // of the chip in the ESC's place
	uint8_t second;                          // the screen that is drawn next
	uint8_t lists;                           // which half of the sprites' list is seen,
	uint8_t mapBank;                         // and which of the maps in the ROM
	uint8_t spare[3];
	uint32_t shown[2 * TWO_WIDEST * HEIGHT]; // what each screen shows until its next turn, the second behind the first
} two;
static struct Eeprom settings;
static uint8_t effectsRam[EFFECTS];

static struct {
	const struct Kind* kind;
	bool slow;                               // MAME has its processor slow at first
	const uint16_t* rom;                     // (the host's words)
	const uint32_t* inputs;
	const uint32_t* system;
	const uint32_t* service;
	const uint32_t* gun[2][2];               // across and down
	struct K056832Wiring tiles;
	struct K053247Wiring sprites;
	struct K054539Wiring adpcm[2];
	struct GxChips chips;
	struct KonamiPicture picture;
	const uint8_t* map;                      // the turning map, where it is in a ROM
	struct ArcTiles ground;                  // the turning map's tiles
	struct K053936Wiring turned;
} hw;
static struct Arc68020Bus bus;
static struct Arc68kBus sideBus;
static struct ArcStream streams[3];          // the two chips', and the effects'
static bool sideRuns;
static uint64_t sideAt;                      // how far the sound's side has come, in dots

static uint32_t now(void) {
	return (uint32_t) arcTicks(&gx.clock, arc68020Now());
}

static int32_t microseconds(void) {
	return (int32_t) ((uint64_t) now() * 1000000 / DOTS);
}

static void irqSet(void) {
	int level = LEVELS - 1;
	while (level && !gx.asks[level]) {
		level--;
	}
	gx.cpu.irq = level;
}

static void ask(unsigned level, bool on) {
	gx.asks[level] = on;
	irqSet();
}

static void taken(int level) {
	ask((unsigned) level & 7, false);
}

static void sideAsk(unsigned level, bool on) {
	gx.sideAsks[level] = on;
	arc68kIrq(&gx.side, gx.sideAsks[2] ? 2 : gx.sideAsks[1]);
}

// --- The ESC ---

static uint16_t wordAt(uint32_t at) {
	return at - WORK_AT < WORK ? gx.ram[(at - WORK_AT) / 2] : at >= ROM_AT && at < ROM_END ? hw.rom[at / 2] : 0;
}

static uint32_t longAt(uint32_t at) {
	return (uint32_t) wordAt(at) << 16 | wordAt(at + 2);
}

static uint8_t byteAt(uint32_t at) {
	return (uint8_t) (wordAt(at & ~1u) >> (at & 1 ? 0 : 8));
}

// Each object has a list of sprites in the ROMs, which it places, turns, sizes and colors
static void gather(uint32_t from, unsigned count) {
	enum { USUAL = 0x40, END = 0xFFFF, OBJECT = 0x100, LAST = 0xD00000, MOST = 0x10000 };
	uint16_t* to = gx.list;
	uint16_t* const end = gx.list + K053247_SPRITES * K053247_WORDS;
	for (unsigned i = 0; i < count; i++) {
		uint32_t const at = from + OBJECT * i;
		unsigned const depth = wordAt(at + 28);
		if (!wordAt(at + 2) || depth >= 256) {
			continue;
		}
		uint32_t set = longAt(at);
		bool const turnX = wordAt(at + 12), turnY = wordAt(at + 14);
		unsigned const turns = (turnX ? 0x1000u : 0) | (turnY ? 0 : 0x2000u);
		int const sizeX = wordAt(at + 20) ? wordAt(at + 20) : USUAL, sizeY = wordAt(at + 22) ? wordAt(at + 22) : USUAL;
		unsigned keep = 0xFFFF, put = 0;
		unsigned const shadow = wordAt(at + 24), more = wordAt(at + 26), number = wordAt(at + 18), colors = wordAt(at + 16);
		if (shadow & 0x8000) {
			keep = 0xF3FF, put |= (shadow & 3) << 10;
		}
		if (more & 0x8000) {
			keep &= 0xFCFF, put |= (more & 3) << 8;
		}
		if (number & 0x8000) {
			keep &= 0xFF1F, put |= number & 0xE0;
		}
		unsigned const color = colors & 0x8000 ? colors & 31 : 0, step = colors & 0x4000 ? colors & 31 : 0;
		if (set < ROM_AT || set >= LAST) {
			continue;
		}
		unsigned left = wordAt(set);
		set += 2;
		for (unsigned guard = 0; left && guard < MOST; guard++) {
			unsigned const code = wordAt(set);
			if (code == END) {                   // it goes on elsewhere
				set = longAt(set + 2);
				if (set < ROM_AT || set >= LAST) {
					break;
				}
				continue;
			}
			unsigned const turned = wordAt(set + 2);
			unsigned word = wordAt(set + 4);
			int y = (int16_t) wordAt(set + 6), x = (int16_t) wordAt(set + 8);
			set += 10, left--;
			y = sizeY != USUAL ? (int16_t) (y * USUAL / sizeY) : y, x = sizeX != USUAL ? (int16_t) (x * USUAL / sizeX) : x;
			x = (int16_t) (turnX ? wordAt(at + 4) - x : wordAt(at + 4) + x), y = (int16_t) (turnY ? wordAt(at + 8) - y : wordAt(at + 8) + y);
			if (x < -256 || x > 512 + 32 || y < -256 || y > 512) {
				continue;
			}
			word = (word & keep) | put;
			word = color ? (word & 0xFFE0) | color : word;
			word = step ? (word & 0xFFE0) | ((word + step) & 31) : word;
			to[0] = (uint16_t) ((turned ^ turns) | depth), to[1] = (uint16_t) code, to[2] = (uint16_t) y, to[3] = (uint16_t) x;
			to[4] = (uint16_t) sizeY, to[5] = (uint16_t) sizeX, to[6] = (uint16_t) word;
			to += K053247_WORDS;
			if (to == end) {
				return;
			}
		}
	}
	for (; to < end; to += K053247_WORDS) {
		to[0] = (uint16_t) ((to - gx.list) / K053247_WORDS);
	}
}

// salmndr2's: three groups of its own, and then all others. The depths and numbers go by a table that the part of the game chooses. (MAME has those
// tables by eye.)
static uint16_t* pieces(uint16_t* to, uint32_t at, unsigned count, int x, int y, unsigned plane, unsigned scene) {
	static const uint8_t depths[7][8] = { { 5, 4, 3, 2, 1, 7, 6, 0 }, { 4, 3, 2, 1, 0, 7, 6, 5 }, { 4, 3, 2, 1, 0, 7, 6, 5 }, { 3, 2, 1, 0, 5, 7, 4, 6 },
		{ 6, 5, 1, 4, 3, 7, 0, 2 }, { 5, 4, 3, 2, 1, 7, 6, 0 }, { 5, 4, 3, 2, 1, 7, 6, 0 } };
	static const uint8_t numbers[7][8] = { { 0, 0, 0, 0x10, 0x20, 0, 0, 0x30 }, { 0x20, 0x20, 0x20, 0x20, 0x20, 0, 0x20, 0x20 }, { 0, 0, 0, 0x20, 0x20, 0, 0, 0 },
		{ 0x10, 0x10, 0x10, 0x20, 0, 0, 0x10, 0 }, { 0, 0, 0x20, 0, 0x10, 0, 0x20, 0x20 }, { 0, 0, 0, 0x10, 0x10, 0, 0, 0x10 }, { 0, 0, 0, 0, 0, 0, 0, 0x10 } };
	const uint16_t* const end = gx.list + K053247_SPRITES * K053247_WORDS;
	for (unsigned i = 0; i < count && to < end; i++, at += 16) {
		unsigned const first = wordAt(at), which = first & 7;
		if (!(first & 0x8000)) {
			continue;
		}
		to[0] = (uint16_t) ((first & 0xFF00) | depths[scene][which]), to[1] = wordAt(at + 2);
		to[2] = (uint16_t) ((unsigned) (wordAt(at + 4) + y) & plane), to[3] = (uint16_t) (wordAt(at + 6) + x);
		to[4] = wordAt(at + 8), to[5] = wordAt(at + 10), to[6] = (uint16_t) (wordAt(at + 12) | numbers[scene][which] << 4);
		to += K053247_WORDS;
	}
	return to;
}

static void salamander(uint32_t from, unsigned count) {
	enum { SCENE = WORK_AT + 0x71F0, PLACE_Y = WORK_AT + 0x26A2, PLACE_X = WORK_AT + 0x26A4, GROUP = 0xC0, STILL = 0x11010111 };
	uint32_t const scene = longAt(SCENE);
	unsigned which = 0, plane = 0x3FF;
	int x = 0, y = 0;
	if (scene != STILL) {
		switch (scene) {
		case 0x10010801: which = 6; break;
		case 0x11010010: which = 5, plane = 0x1FF; break;
		case 0x01111018: which = 4; break;
		case 0x10010011:
			which = 3;
			if ((longAt(WORK_AT + 4 * 0x1C75) & 0xFF) == 32) {
				gx.chooser.registers[K055555_BLENDS] = 36;
			}
			break;
		case 0x11010811: which = 2; break;
		case 0x10000010: which = 1; break;
		default: break;
		}
		y = wordAt(PLACE_Y), x = wordAt(PLACE_X) - 10;
	}
	uint16_t* to = gx.list;
	if (wordAt(WORK_AT + 0x49C)) {
		to = pieces(to, WORK_AT + 0x49E, 3, wordAt(WORK_AT + 0x502) - x, wordAt(WORK_AT + 0x506) - y, plane, which);
	}
	if (wordAt(WORK_AT + 0x84A)) {
		to = pieces(to, WORK_AT + 0x84C, 3, wordAt(WORK_AT + 0x8B0) - x, wordAt(WORK_AT + 0x8B4) - y, plane, which);
	}
	for (unsigned i = 0; i < count; i++) {
		uint32_t const at = from + GROUP * i;
		unsigned const parts = longAt(at + 28) & 15;
		if (longAt(at) && parts) {
			to = pieces(to, at + 32, parts, wordAt(at + 20) - x, wordAt(at + 24) - y, plane, which);
		}
	}
	for (; to < gx.list + K053247_SPRITES * K053247_WORDS; to += K053247_WORDS) {
		to[0] = 0;
	}
}

static void escDone(void) {
	if (gx.wanted & ON_ESC) {
		gx.ready &= (uint8_t) ~NOT_ESC;
		ask(4, true);
	}
}

// What the other chip does on the boards with two screens. (MAME knows the commands by what the programs wait for.)
static void twoDo(uint32_t command) {
	enum { CHECK_A = 0xA56, CHECK_B = 0xD96, CHECK_C = 0xD14, LISTS = 0xD97, WORDS_1 = 0xB16, WORDS_2 = 0x3A4F, COPY_1 = 0x515, COPY_2 = 0x115D };
	enum { SECOND = 0x62, HALF = TWO_LIST / 2, INPUTS = 0x507, PLAYERS = 4, APART = 0x20 };
	static uint16_t const places[PLAYERS] = { 0, 1, 4, 5 };
	switch (command) {
	case CHECK_A: case CHECK_B: case CHECK_C: memcpy(&gx.ram[0x1400 / 2], &gx.ram[0x1000 / 2], 0x400); break;
	case LISTS: {                                // a screen's sprites, from the last to the first, and the players' inputs
		bool const second = two.param == SECOND;
		const uint16_t* from = &gx.ram[(second ? 0x19FF0 : 0x09FF0) / 2];
		uint16_t* to = &gx.list[second ? HALF : 0];
		for (unsigned i = 0; i < K053247_SPRITES; i++, from -= K053247_WORDS, to += K053247_WORDS) {
			memcpy(to, from, K053247_WORDS * sizeof(*to));
		}
		for (unsigned i = 0; i < PLAYERS; i++) {
			unsigned const at = 0x1CC0 + places[i], down = ~(unsigned) byteAt(WORK_AT + INPUTS + APART * i) & 0xFF;
			for (unsigned half = 0; half < 2; half++) {
				uint16_t* const word = &gx.ram[(at + 0x10000 * half) / 2];
				*word = (uint16_t) (at & 1 ? (*word & 0xFF00) | down : (*word & 0xFF) | down << 8);
			}
		}
		break;
	}
	case WORDS_1:
		for (unsigned i = 0; i < 0x100; i++) {
			gx.list[i] = gx.ram[0x1000 / 2 + 2 * i];
		}
		break;
	case WORDS_2:
		for (unsigned i = 0; i < 0x400; i++) {
			gx.list[HALF + i] = gx.ram[0x18400 / 2 + 2 * i];
		}
		break;
	case COPY_1: memcpy(&gx.ram[0x1C00 / 2], &gx.ram[0x1800 / 2], 0x400); break;
	case COPY_2: memcpy(&gx.ram[0x18C00 / 2], &gx.ram[0x18800 / 2], 0x400); break;
	default: break;
	}
}

// The other chip gets a command, and does it as its clock falls
static void askWrite(unsigned n, uint32_t data) {
	enum { CHECK = 0xD1C, INPUTS = 0x57A, CLOCK = 0x200 };
	static uint16_t const parts[][3] = { { 0x00F10, 0x10F00 / 2, 8 }, { 0x00F20, 0x10F20 / 2, 8 }, { 0x00F30, 0x0FE00 / 2, 8 } };  // from, to (in words), bytes
	if (n) {
		gx.asked = data >> 16;
		return;
	}
	if (hw.kind->two && !(data & 0xFF00)) {
		two.param = (uint16_t) data;
	}
	uint32_t const clock = data >> 16 & CLOCK;
	if (!clock && gx.askClock && gx.asked != NOTHING) {
		if (hw.kind->two) {
			twoDo(gx.asked);
		} else if (gx.asked == CHECK) {
			memmove(&gx.ram[0x1400 / 2], &gx.ram[0x1000 / 2], 0x400);
		}
		for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]) && gx.asked == INPUTS; i++) {
			memcpy(&gx.ram[parts[i][1]], &gx.ram[parts[i][0] / 2], parts[i][2]);
		}
		escDone();
		gx.asked = NOTHING;
	}
	gx.askClock = clock;
}

static void escWrite(uint32_t at) {
	enum { MAGIC = 0xFEF724FB, RUN = 1, DONE = 2 };
	if (at < WORK_AT || at > WORK_AT + WORK - 1 || longAt(at) != MAGIC) {
		return;
	}
	if (byteAt(at + 8) == RUN) {
		if (hw.kind->esc == ESC_GATHER) {
			gather(hw.kind->from, hw.kind->count);
		} else if (hw.kind->esc == ESC_SALAMANDER) {
			salamander(hw.kind->from, hw.kind->count);
		} else if (hw.kind->esc == ESC_COPY) {
			memcpy(gx.list, &gx.ram[(hw.kind->from - WORK_AT) / 2], K053247_SPRITES * K053247_WORDS * sizeof(gx.list[0]));
		}
	}
	uint32_t const state = at + 9 - WORK_AT;
	if (state < WORK) {
		uint16_t* const word = &gx.ram[state / 2];
		*word = (uint16_t) (state & 1 ? (*word & 0xFF00) | DONE : (*word & 0xFF) | DONE << 8);
	}
	escDone();
}

// --- The sound ---

static uint64_t sideNow(void) {
	return sideRuns ? arcTicks(&gx.sideClock, arc68kNow()) : sideAt;
}

static void audioTo(uint64_t ticks) {
	enum { SIM = 0x000008 };
	int64_t const clock = arcCycles(&gx.adpcmClock, ticks);
	uint32_t const before = streams[0].count, other = streams[1].count;
	k054539To(&gx.adpcm[0], &hw.adpcm[0], clock, &streams[0]);
	k054539To(&gx.adpcm[1], &hw.adpcm[1], clock, &streams[1]);
	for (uint32_t i = 0; before + i < streams[0].count && other + i < streams[1].count; i++) {
		int const up = gx.effects.st0 & SIM ? 128 : 1, down = gx.effects.st0 & SIM ? 1 : 2;
		int32_t const in[4] = { streams[0].left[before + i] * up / down, streams[0].right[before + i] * up / down, streams[1].left[other + i] * up / down,
			streams[1].right[other + i] * up / down };
		int32_t out[4];
		tms57002Sample(&gx.effects, effectsRam, EFFECTS, STEPS, in, out);
		arcStreamAdd(&streams[2], (out[0] + out[2]) / 16, (out[1] + out[3]) / 16);
	}
}

static uint16_t sideRead(uint32_t address, uint16_t mask) {
	uint64_t const at = sideNow();
	unsigned const n = (address & 0x7FF) / 2;
	if (address - 0x200000 < 0x500) {
		audioTo(at);
		unsigned const high = mask & 0xFF00 ? k054539Read(&gx.adpcm[0], &hw.adpcm[0], n) : 0, low = mask & 0xFF ? k054539Read(&gx.adpcm[1], &hw.adpcm[1], n) : 0;
		return (uint16_t) (high << 8 | low);
	}
	switch (address & ~0x1Fu) {
	case 0x300000: audioTo(at); return mask & 0xFF ? tms57002Read(&gx.effects) : 0;
	case 0x400000: return (n & 7) < 4 ? gx.toSide[n & 7] : 0;
	case 0x500000:
		audioTo(at);
		return (uint16_t) (tms57002Dready(&gx.effects) << 2 | tms57002Pc0(&gx.effects) << 1 | (int) tms57002Empty(&gx.effects));
	default: return 0;
	}
}

static void sideWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint64_t const at = sideNow();
	unsigned const n = (address & 0x7FF) / 2;
	if (address - 0x200000 < 0x500) {
		int64_t const clock = arcCycles(&gx.adpcmClock, at);
		audioTo(at);
		if (mask & 0xFF00) {
			k054539Write(&gx.adpcm[0], clock, n, (uint8_t) (data >> 8));
		}
		if (mask & 0xFF) {
			k054539Write(&gx.adpcm[1], clock, n, (uint8_t) data);
		}
		arc68kStop();                            // (its timer may be another one now)
		return;
	}
	if (!(mask & 0xFF)) {
		return;
	}
	switch (address & ~0x1Fu) {
	case 0x300000: audioTo(at); tms57002Write(&gx.effects, (uint8_t) data); break;
	case 0x400000:
		if ((n & 7) < 2) {
			gx.toMain[n & 7] = (uint8_t) data;
		} else if ((n & 7) == 4) {
			gx.mailOn = data & 1;
			gx.mailWaits &= gx.mailOn;
			sideAsk(1, gx.mailWaits);
		}
		break;
	case 0x500000:
		audioTo(at);
		if (!(data & TIMER_ON)) {
			sideAsk(2, false);
		}
		tms57002Pload(&gx.effects, data & 4);
		tms57002Cload(&gx.effects, data & 8);
		tms57002Hold(&gx.effects, !(data & EFFECTS_RUN));
		gx.sideControl = (uint8_t) data;
		break;
	default: break;
	}
}

static void sideTo(uint64_t ticks) {
	while (sideAt < ticks) {
		int64_t const timer = k054539Next(&gx.adpcm[0]);
		uint64_t next = timer == INT64_MAX ? ticks : arcTicks(&gx.adpcmClock, timer);
		next = next <= sideAt ? sideAt + 1 : next < ticks ? next : ticks;
		sideRuns = true;
		arc68kRun(&gx.side, &sideBus, arcCycles(&gx.sideClock, next));
		sideRuns = false;
		uint64_t const came = arcTicks(&gx.sideClock, gx.side.clock);
		sideAt = came < next && came > sideAt ? came : next;
		audioTo(sideAt);
		if (k054539Timer(&gx.adpcm[0], arcCycles(&gx.adpcmClock, sideAt)) && (gx.sideControl & TIMER_ON)) {
			sideAsk(2, true);
		}
	}
}

// --- The 68EC020's side ---

static unsigned line(void) {
	return (now() / LINE + BLANK) % LINES;
}

static uint8_t tileRom(unsigned n) {         // (one of two halves, the second from the second reading on)
	uint32_t const at = k056832RomBank(&gx.tiles, &hw.tiles) * 0x2000 + n, byte = at / 4 * 5 + at % 4 * 2 + gx.half;
	gx.half = 1;
	return hw.tiles.rom[byte % hw.tiles.size];
}

static uint16_t spriteRom(unsigned n) {
	const uint8_t* const r = gx.sprites.registers;
	unsigned const bits = hw.kind->spriteBits;
	if (bits < 6) {
		return k055673Rom(&gx.sprites, &hw.sprites, hw.kind->spriteBits == 5, n);
	}
	uint32_t const at = (((uint32_t) r[6] << 16 | (uint32_t) r[7] << 8 | r[4]) >> 2) * bits + (n & 4 ? 0 : bits / 2) + (n & 3);
	return (uint16_t) (hw.sprites.rom[2 * at % hw.sprites.size] | hw.sprites.rom[(2 * at + 1) % hw.sprites.size] << 8);
}

static uint32_t systemPort(void) {
	return (*hw.system & 0xFFFFFF00u) | (gx.ready & 0xFEu) | (unsigned) eepromOut(&settings, microseconds());
}

static uint16_t gunAt(unsigned player, unsigned down) {
	unsigned const at = *hw.gun[player][down] & 0xFF, y = at * HEIGHT / 0xFF;
	return (uint16_t) (!down ? at * 290 / 0xFF + 20 : y >= 0xDF ? 0 : y);  // (the lowest line counts as outside, which loads it)
}

static uint16_t* twoWord(uint32_t address) {   // the memories of a board with two screens, NULL for what isn't one
	unsigned const at = address & 0x7FFF;
	switch (address >> 15) {
	case 0xE00000 >> 15: return at < 2 * K053936_REGISTERS ? &two.turned.registers[at / 2] : NULL;
	case 0xE60000 >> 15: return at < sizeof(two.turned.lines) ? &two.turned.lines[at / 2] : NULL;
	case 0xE80000 >> 15: return &two.colors[0][at / 2];
	case 0xEA0000 >> 15: return &two.colors[1][at / 2];
	case 0xF00000 >> 15: return &two.map[at / 2];
	default: return NULL;
	}
}

static uint16_t readHalf(uint32_t address, uint16_t mask) {
	if (hw.kind->two && address >= 0xE00000) {
		const uint16_t* const word = twoWord(address);
		return word ? *word : (address & ~3u) == 0xEC0000 && !two.second ? 0xFFFF : 0;  // (the last: which screen's turn it is)
	}
	unsigned const n = (address & 0x1FFF) / 2;
	uint32_t wide;
	switch (address >> 12) {
	case 0xD00: case 0xD01:
		return (uint16_t) (mask & 0xFF00 ? tileRom(address & 0x1FFF) << 8 : mask & 0xFF ? tileRom((address & 0x1FFF) + 1) : 0);
	case 0xD20: case 0xD21: case 0xD22: case 0xD23: return gx.list[(address & 0x3FFF) / 2];
	case 0xD44:
		if (!hw.kind->guns || (address & 0xFFF) > 7) {
			return 0;
		}
		return gunAt(address >> 1 & 1, address >> 2 & 1);
	case 0xD4A: return (address & 0xFFF) < 0x10 ? spriteRom(n & 7) : 0;
	case 0xD4C: return (uint16_t) (k053252Read(&gx.beam, n, line()) << 8);
	case 0xD52: return (uint16_t) ((n & 7) < 2 ? gx.toMain[n & 7] << 8 : 0);
	case 0xD5A: wide = systemPort(); break;
	case 0xD5C: wide = *hw.inputs; break;
	case 0xD5E: wide = *hw.service; break;
	case 0xD90: case 0xD91: case 0xD92: case 0xD93: case 0xD94: case 0xD95: case 0xD96: case 0xD97: return gx.colors[(address & 0x7FFF) / 2];
	case 0xDA0: case 0xDA1: case 0xDA2: case 0xDA3: return *k056832Word(&gx.tiles, n);
	default: return 0;
	}
	return (uint16_t) (address & 2 ? wide : wide >> 16);
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	uint32_t const high = mask >> 16 ? readHalf(address, (uint16_t) (mask >> 16)) : 0;
	return high << 16 | (mask & 0xFFFF ? readHalf(address + 2, (uint16_t) mask) : 0);
}

static void mixInto(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void controlWrite(uint8_t data) {
	sideTo(now());
	if (data & RUNS) {
		if (gx.side.held) {
			gx.side.held = 0;
			arc68kReset(&gx.side, &sideBus);
		}
		if (gx.sideControl & EFFECTS_RUN) {
			tms57002Hold(&gx.effects, false);
		}
	} else {
		gx.side.held = 1, gx.sideControl = 0;
		tms57002Hold(&gx.effects, true);
	}
	gx.sprites.romRead = (data & ROMS) != 0;
	gx.control = data;
}

static void writeHalf(uint32_t address, uint16_t data, uint16_t mask) {
	if (hw.kind->two && address >= 0xE00000) {
		uint16_t* const word = twoWord(address);
		if (word) {
			mixInto(word, data, mask);
		} else if (address == 0xE40000 && (mask & 0xFF00)) {
			two.lists = data >> 8 & 1, two.mapBank = data >> 12 & 1;
		}
		return;
	}
	unsigned const n = (address & 0x1FFF) / 2, low = address & 0xFFF;
	uint8_t const high = (uint8_t) (data >> 8);
	bool const upper = mask & 0xFF00;
	switch (address >> 12) {
	case 0xD20: case 0xD21: case 0xD22: case 0xD23: mixInto(&gx.list[(address & 0x3FFF) / 2], data, mask); break;
	case 0xD40:
		if (low < 0x40) {
			k056832Write(&gx.tiles, n, data, mask);
			gx.half = n == 0x1A || n == 0x1B ? 0 : gx.half;
		}
		break;
	case 0xD44:
		if (low < BANKS && upper) {
			gx.banks[low] = high;
		}
		if (low < BANKS && (mask & 0xFF)) {
			gx.banks[low + 1] = (uint8_t) data;
		}
		break;
	case 0xD48:
		if (low < 8 && upper) {
			k053246Write(&gx.sprites, low, high);
		}
		if (low < 8 && (mask & 0xFF)) {
			k053246Write(&gx.sprites, low + 1, (uint8_t) data);
		}
		break;
	case 0xD4A:
		if (low >= 0x10 && low < 0x20) {
			mixInto(&gx.sprites.options[n & 7], data, mask);
		}
		break;
	case 0xD4C:
		if (low < 0x20 && upper) {
			k053252Write(&gx.beam, n, high);
			if (n == K053252_DONE_1) {
				ask(1, false), gx.sync |= SYNC_BLANK;
			} else if (n == K053252_DONE_2) {
				ask(2, false), gx.sync |= SYNC_LINE;
			}
		}
		break;
	case 0xD50:
		if (low < 0x100 && upper) {
			gx.chooser.registers[n & (K055555_REGISTERS - 1)] = high;
		}
		break;
	case 0xD52:
		if (low < 0x20 && upper) {
			sideTo(now());
			if ((n & 7) < 4) {
				gx.toSide[n & 7] = high;
			} else if ((n & 7) == 7 && gx.mailOn) {
				gx.mailWaits = 1;
				sideAsk(1, true);
			}
		}
		break;
	case 0xD56:
		if (low == 0 && upper) {
			gx.behind = high;
			eepromSet(&settings, high & 2, high & 4, high & 1, microseconds());
		}
		if (low == 0 && (mask & 0xFF)) {
			gx.wanted = (uint8_t) data;
			gx.sync |= gx.wanted & ON ? gx.wanted & 0x1F : 0;
		}
		break;
	case 0xD58:
		if (low == 0 && (mask & 0xFF)) {
			controlWrite((uint8_t) data);
		}
		break;
	case 0xD80:
		if (low < 0x20) {
			mixInto(&gx.mixer.registers[n & (K054338_REGISTERS - 1)], data, mask);
		}
		break;
	case 0xD90: case 0xD91: case 0xD92: case 0xD93: case 0xD94: case 0xD95: case 0xD96: case 0xD97:
		mixInto(&gx.colors[(address & 0x7FFF) / 2], data, mask);
		break;
	case 0xDA0: case 0xDA1: case 0xDA2: case 0xDA3: mixInto(k056832Word(&gx.tiles, n), data, mask); break;
	default: break;
	}
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask);

// fantjour's: it copies and turns bits, or fills
static void copyWrite(unsigned n, uint32_t data, uint32_t mask) {
	enum { TURN = 0x93, FILL = 0x8F, MOST = 0x100000 };
	gx.copy[n] = (gx.copy[n] & ~mask) | (data & mask);
	if (n || !(mask & 0xFF000000)) {
		return;
	}
	const uint32_t* const r = gx.copy;
	uint32_t from = r[1], to = r[3] << 16 | r[4] >> 16;
	uint64_t const all = (uint64_t) ((r[5] + 3) / 4) * ((r[0] >> 16 & 0xFF) + 1);
	unsigned const how = r[0] >> 24;
	if (how != TURN && how != FILL) {
		return;
	}
	for (uint32_t i = 0; i < all && i < MOST; i++, from += 4, to += 4) {
		uint32_t word = r[6];
		if (how == TURN) {
			word ^= from - WORK_AT < WORK || (from >= ROM_AT && from < ROM_END) ? longAt(from) : readOther(from, 0xFFFFFFFF);
		}
		if (to - WORK_AT < WORK - 3) {
			gx.ram[(to - WORK_AT) / 2] = (uint16_t) (word >> 16), gx.ram[(to - WORK_AT) / 2 + 1] = (uint16_t) word;
		} else if ((to & ~0x1Fu) != 0xDB0000) {
			writeOther(to, word, 0xFFFFFFFF);
		}
	}
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	if (hw.kind->copies && (address & ~0x1Fu) == 0xDB0000) {
		copyWrite(address >> 2 & 7, data, mask);
		return;
	}
	if ((hw.kind->asksCopies || (hw.kind->two && !hw.kind->third)) && (address & ~7u) == 0xCC0000) {
		askWrite(address >> 2 & 1, data);
		return;
	}
	if (address == 0xCC0000) {
		escWrite(data);
		return;
	}
	if (mask >> 16) {
		writeHalf(address, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
	}
	if (mask & 0xFFFF) {
		writeHalf(address + 2, (uint16_t) data, (uint16_t) mask);
	}
}

// --- The picture ---

static void tile(unsigned layer, struct K056832Cell* c) {
	const uint8_t* const r = gx.chooser.registers;
	unsigned const own = r[K055555_BLENDS_ALWAYS] >> 2 * layer & 3, color = c->color;
	c->kind = hw.kind->mixAt ? c->word >> hw.kind->mixAt & 3 : 0;
	c->code = (uint32_t) gx.banks[c->code >> 13 & 7] << 13 | (c->code & 0x1FFF);
	c->color = (uint32_t) r[K055555_COLORS_A + layer] << 6 | (color >> 4 & own) << 4 | (color & 15);
}

static void sprite(struct GxSprite* s) {
	static const uint8_t masks[5] = { 15, 14, 12, 8, 0 };
	const uint8_t* const r = gx.chooser.registers;
	const uint16_t* const o = gx.sprites.options;
	unsigned const size = (o[6] & 7) > 4 ? 4 : o[6] & 7, shift = 4 + size, inside = r[K055555_NUMBER_INSIDE], number = r[K055555_NUMBER_SPRITES];
	unsigned word = (s->word & 0xFF) << shift | (unsigned) (o[6] >> 8 & masks[size]) << 12;
	if (gx.control & NO_TOP) {
		word &= 0x3FFF;
	} else if (!(gx.control & FROM_SPRITE)) {
		word = (word & 0x3FFF) | (s->word << 6 & 0xC000);
	}
	unsigned const bank = s->code >> 14 & 3, high = o[4 + bank / 2] >> (bank & 1 ? 8 : 0) & 15;
	unsigned const own = hw.kind->numbered == 15 && (s->word & 0x200) ? 4 : s->word >> 4 & hw.kind->numbered;
	unsigned const mine = hw.kind->plain ? s->word & 0xF0u : hw.kind->numbered ? own : word >> 8, kept = inside << 8 | 0xFF;
	s->code = high << 14 | (s->code & 0x3FFF);
	s->number = (uint8_t) ((mine & ~inside) | (number & inside));
	s->color = hw.kind->plain ? s->word & 31u : ((word & kept) | ((unsigned) (r[K055555_COLORS_SPRITES] & 7) << 10 & ~kept)) >> shift;
}

static void ground(unsigned column, unsigned row, struct K053936Cell* c) {
	enum { CODE = 0x1FFF, COLOR = 0x2000, TURN_X = 0x8000, TURN_Y = 0x4000, TILE = 256 };
	unsigned const word = two.map[row * TWO_SIDE + column];
	c->dots = &hw.ground.dots[(size_t) ((word & CODE) % hw.ground.count) * TILE];
	c->color = TWO_COLORS + (word & COLOR ? TILE : 0);
	c->turnX = (uint8_t) ((word & TURN_X ? 0x0F : 0) | (word & TURN_Y ? 0xF0 : 0));
}

static void groundRom(unsigned column, unsigned row, struct K053936Cell* c) {
	enum { SIDE = 256, BANK = 2 * SIDE * SIDE, CODE = 0x0FFF, TURN_X = 0x2000, TURN_Y = 0x1000, TILE = 256, COLORS_AT = 0x1000 };
	const uint8_t* const at = hw.map + two.mapBank * BANK + 2 * (row * SIDE + column);
	unsigned const word = at[0] | at[1] << 8;
	c->dots = &hw.ground.dots[(size_t) ((word & CODE) % hw.ground.count) * TILE];
	c->color = COLORS_AT + (word >> 14) * TILE;
	c->turnX = (uint8_t) ((word & TURN_X ? 0x0F : 0) | (word & TURN_Y ? 0xF0 : 0));
}

static void drawWith(const uint16_t* words, const uint16_t* list) {
	struct KonamiPicture* const p = &hw.picture;
	static uint32_t colors[COLORS];
	p->from = 0, p->to = HEIGHT;
	for (unsigned i = 0; i < COLORS && !hw.kind->third; i++) {
		colors[i] = (words[2 * i] & 0xFFu) << 16 | words[2 * i + 1];
	}
	if (hw.kind->third) {
		konamiColorsBgr(words, COLORS, colors);
	}
	hw.sprites.list = list;
	hw.chips.runs = gx.behind & BEHIND_RUNS;
	gxMix(&gx.mix, &hw.chips, p, colors);
}

// Each of two screens is drawn every other time, and shows that until its next turn.
static void twoDraw(void) {
	struct KonamiPicture* const p = &hw.picture;
	unsigned const width = (unsigned) p->width, now = two.second;
	p->from = 0, p->to = HEIGHT;
	konamiPictureUnmark(p);
	// (Nothing of it is seen while the programs have it switched off: gxmix.c)
	uint8_t const sources = gx.chooser.registers[K055555_SOURCES] & (hw.kind->third ? K055555_SOURCE_2 : K055555_SOURCE_1 | K055555_SOURCE_2);
	bool const isShown = arcMameLike || sources;
	if (isShown) {
		k053936Draw(&two.turned, &hw.turned, p, false, 1);
	}
	for (unsigned y = 0; y < HEIGHT && hw.kind->twice && isShown; y++) {
		uint16_t* const dots = p->dots + y * width;
		uint8_t* const marks = p->marks + y * width;
		for (unsigned x = width; x-- > 0;) {
			dots[x] = dots[x / 2], marks[x] = marks[x / 2];
		}
	}
	drawWith(two.colors[now], (arcMameLike ? gx.list : gx.drawn) + (two.lists ? TWO_LIST / 2 : 0));
	memcpy(two.shown + now * width * HEIGHT, arcPicture, width * HEIGHT * sizeof(arcPicture[0]));
	two.second = !now;
}

static void twoShow(void) {
	size_t const width = (size_t) hw.picture.width;
	bool const one = arcMameLike || arcScreens != ARC_SCREENS_ALL;  // (MAME's script looks at the first screen)
	unsigned const first = !arcMameLike && arcScreens == ARC_SCREENS_SECOND;
	arcOutput.width = (int) (one ? width : 2 * width), arcOutput.aspect = (one ? 1 : 2) * 4.0 / 3.0;
	uint32_t* to = arcPicture;
	for (size_t y = 0; y < HEIGHT; y++) {
		for (unsigned n = first; n < (one ? first + 1 : 2); n++, to += width) {
			memcpy(to, two.shown + (n * HEIGHT + y) * width, width * sizeof(*to));
		}
	}
}

static void draw(void) {
	drawWith(gx.colors, arcMameLike ? gx.list : gx.drawn);
}

// --- The machine ---

static void clocksSet(void) {
	// The program's memory is slow, which is felt while the 68EC020's cache is off, as when it checks the board: with two thirds of the speed the checks
	// don't give up too early. (MAME has that for 12 seconds, for some of the sets.)
	bool const slow = arcMameLike ? hw.slow && gx.frames < SLOW_FRAMES : !(gx.cpu.cpu.cacr & 1);
	gx.clock.hertz = (uint64_t) MAIN_HERTZ * (slow ? 2 : 3) / 3 * arcCpuPercent / 100, gx.clock.base = DOTS;
	gx.sideClock.hertz = SIDE_HERTZ, gx.sideClock.base = DOTS;
	gx.adpcmClock.hertz = ADPCM_HERTZ, gx.adpcmClock.base = DOTS;
	gx.samples.hertz = RATE, gx.samples.base = DOTS;
}

static void streamsSet(void) {
	double const rate = (double) ADPCM_HERTZ / K054539_CLOCKS;
	arcStreamSet(&streams[0], rate, arcOutput.soundRate, 1);
	arcStreamSet(&streams[1], rate, arcOutput.soundRate, 1);
	arcStreamSet(&streams[2], rate, arcOutput.soundRate, 0.3 / 16);
}

static void loaded(void) {
	arc68020Loaded(&gx.cpu), arc68kLoaded(&gx.side);
	k054539Loaded(&gx.adpcm[0]), k054539Loaded(&gx.adpcm[1]);
	tms57002Loaded(&gx.effects);
	eepromLoaded(&settings);
	gx.half &= 1, two.second &= 1, two.lists &= 1;
	gx.clock.rest %= DOTS, gx.sideClock.rest %= DOTS, gx.adpcmClock.rest %= DOTS, gx.samples.rest %= DOTS;
	clocksSet();
}

static void blank(void) {
	if (hw.kind->two || gx.sync & SYNC_BLANK) {  // (a board with two screens has a timing of its own)
		gx.sync &= (uint8_t) ~SYNC_BLANK;
		if ((gx.wanted & (ON | ON_BLANK)) == (ON | ON_BLANK) || (gx.sync & ON_BLANK)) {
			gx.sync &= (uint8_t) ~ON_BLANK;
			ask(1, true);
		}
	}
	gx.ready |= LIST_BUSY;
	if (k053246Takes(&gx.sprites)) {
		memcpy(gx.drawn, gx.list, sizeof(gx.drawn));
	}
	gx.listEnds = hw.kind->two && !hw.kind->third ? DMA_SOON : gx.control & FAST ? DMA_FAST : DMA_SLOW;
}

// The interrupt that the program can have for any line
static void lineBegins(void) {
	if (gx.sync & SYNC_LINE) {
		gx.sync &= (uint8_t) ~SYNC_LINE;
		if ((gx.wanted & (ON | ON_LINE)) == (ON | ON_LINE) || (gx.sync & ON_LINE)) {
			gx.sync &= (uint8_t) ~ON_LINE;
			ask(2, true);
		}
	}
}

static void listDone(void) {
	gx.listEnds = -1, gx.ready &= (uint8_t) ~LIST_BUSY;
	if ((gx.wanted & (ON | ON_LIST)) == (ON | ON_LIST) || (gx.sync & ON_LIST)) {
		gx.sync &= (uint8_t) ~ON_LIST, gx.ready &= (uint8_t) ~NOT_LIST;
		ask(3, true);
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	sideAt = 0, gx.frames += gx.frames < SLOW_FRAMES;
	blank();
	for (uint32_t at = 0; at < FRAME;) {
		if (hw.kind->two && at >= (LINES - BLANK) * LINE && at % LINE == 0) {
			lineBegins();
		}
		if (hw.kind->two && at == (LINES - BLANK + TOP) * LINE) {  // the blank is over, and the other screen's turn comes
			twoDraw();                           // (also in a frame whose picture is skipped, or that screen would stand still)
		}
		uint32_t next = at + SLICE < FRAME ? at + SLICE : FRAME;
		next = hw.kind->two && at / LINE * LINE + LINE < next ? at / LINE * LINE + LINE : next;
		next = gx.listEnds > (int32_t) at && gx.listEnds < (int32_t) next ? (uint32_t) gx.listEnds : next;
		arc68020Run(&gx.cpu, &bus, arcCycles(&gx.clock, next));
		sideTo(next);
		at = next;
		if (gx.listEnds >= 0 && gx.listEnds <= (int32_t) at) {
			listDone();
		}
	}
	if (hw.kind->two) {
		twoShow();
	} else if (!arcPictureSkipped) {
		draw();
	}
	unsigned const n = (unsigned) arcClockFrame(&gx.samples, FRAME);
	memset(sums, 0, sizeof(sums));
	for (unsigned i = 0; i < 3; i++) {
		arcStreamMix(&streams[i], sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const clocks = arcClockFrame(&gx.adpcmClock, FRAME);
	k054539Frame(&gx.adpcm[0], clocks), k054539Frame(&gx.adpcm[1], clocks);
	arc68kFrame(&gx.side, arcClockFrame(&gx.sideClock, FRAME));
	arc68020Frame(&gx.cpu, arcClockFrame(&gx.clock, FRAME));
	eepromFrame(&settings, (int32_t) ((uint64_t) FRAME * 1000000 / DOTS));
}

static void power(void) {
	memset(&gx, 0, sizeof(gx)), memset(&two, 0, sizeof(two));
	memset(effectsRam, 0, sizeof(effectsRam));
	clocksSet();
	gx.ready = READY, gx.listEnds = -1, gx.asked = NOTHING;
	eepromPower(&settings, EEPROM_WORDS);
	k056832Power(&gx.tiles), k053247Power(&gx.sprites), gxPower(&gx.mix);
	k054539Power(&gx.adpcm[0]), k054539Power(&gx.adpcm[1]);
	tms57002Power(&gx.effects), tms57002Hold(&gx.effects, true);
	arc68kPower(&gx.side, &sideBus);
	gx.side.held = 1;
	arc68020Power(&gx.cpu, &bus);
	streamsSet();
}

static const struct ArcLayout sixes = { .width = 8, .height = 8, .planes = 6, .step = 384, .plane = { 40, 32, 24, 8, 16, 0 }, .x = { 0, 1, 2, 3, 4, 5, 6, 7 },
	.y = { 0, 48, 96, 144, 192, 240, 288, 336 } };
static const struct ArcLayout fivesTiles = { .width = 8, .height = 8, .planes = 5, .step = 320, .plane = { 32, 24, 8, 16, 0 }, .x = { 0, 1, 2, 3, 4, 5, 6, 7 },
	.y = { 0, 40, 80, 120, 160, 200, 240, 280 } };
static const struct ArcLayout sixSprites = { .width = 16, .height = 16, .planes = 6, .step = 1536, .plane = { 40, 32, 24, 16, 8, 0 },
	.x = { 0, 1, 2, 3, 4, 5, 6, 7, 48, 49, 50, 51, 52, 53, 54, 55 },
	.y = { 0, 96, 192, 288, 384, 480, 576, 672, 768, 864, 960, 1056, 1152, 1248, 1344, 1440 } };

static const struct ArcLayout eights = { .width = 8, .height = 8, .planes = 8, .step = 512, .plane = { 56, 24, 40, 8, 48, 16, 32, 0 },
	.x = { 0, 1, 2, 3, 4, 5, 6, 7 }, .y = { 0, 64, 128, 192, 256, 320, 384, 448 } };
static const struct ArcLayout eightSprites = { .width = 16, .height = 16, .planes = 8, .step = 2048, .plane = { 56, 48, 40, 32, 24, 16, 8, 0 },
	.x = { 0, 1, 2, 3, 4, 5, 6, 7, 64, 65, 66, 67, 68, 69, 70, 71 },
	.y = { 0, 128, 256, 384, 512, 640, 768, 896, 1024, 1152, 1280, 1408, 1536, 1664, 1792, 1920 } };

static bool spritesLoad(void) {
	const struct ArcMemory* const rom = arcMemory("k055673");
	struct ArcLayout layout = hw.kind->spriteBits == 8 ? eightSprites : sixSprites;
	if (hw.kind->spriteBits < 6) {
		return k055673Load(&hw.sprites, "k055673", hw.kind->spriteBits == 5);
	}
	layout.count = rom ? (uint32_t) (rom->size * 8 / layout.step) : 0;
	if (!layout.count || !arcTilesLoad(&hw.sprites.tiles, rom, &layout)) {
		return false;
	}
	hw.sprites.rom = rom->data, hw.sprites.size = (uint32_t) rom->size;
	return true;
}

static const struct Kind kinds[] = {            // the first that fits; a set's own come before its machine's
	{ .name = "salmndr2", .tileBits = 6, .spriteBits = 6, .right = -48, .esc = ESC_SALAMANDER, .from = WORK_AT + 4 * 0x1C8C, .count = 0x172, .mixAt = 4,
		.numbered = 0x3F },
	{ .name = "sexyparo", .tileBits = 5, .spriteBits = 5, .right = -42, .esc = ESC_GATHER, .from = WORK_AT + 0x604, .count = 0xFC, .mixAt = 6 },
	{ .name = "tbyahhoo", .tileBits = 5, .spriteBits = 5, .right = -26, .esc = ESC_GATHER, .from = WORK_AT, .count = 0x100 },
	{ .name = "crzcross", .tileBits = 5, .spriteBits = 5, .right = -46, .shadowsAbove = true },
	{ .name = "puzldama", .tileBits = 5, .spriteBits = 5, .right = -46, .shadowsAbove = true },
	{ .name = "fantjour", .tileBits = 5, .spriteBits = 5, .right = -46, .copies = true },
	{ .name = "fantjoura", .tileBits = 5, .spriteBits = 5, .right = -46, .copies = true },
	{ .name = "gokuparo", .tileBits = 5, .spriteBits = 5, .right = -46 },
	{ .name = "daiskiss", .tileBits = 5, .spriteBits = 5, .right = -26, .esc = ESC_GATHER, .from = WORK_AT, .count = 0x100, .shadowsAbove = true, .fewer = true },
	{ .name = "tkmmpzdm", .tileBits = 6, .spriteBits = 5, .right = -46, .esc = ESC_COPY, .from = WORK_AT + 4 * 0x142, .shadowsAbove = true,
		.loud = { 1, 2 } },
	{ .name = "dragoonj", .tileBits = 5, .spriteBits = 4, .right = -53, .mapsRight = 1, .esc = ESC_COPY, .from = WORK_AT + 4 * 0x5C00, .numbered = 15, .left = 40, .width = 384,
		.loud = { 0.8f, 2 } },
	{ .name = "winspike", .tileBits = 8, .spriteBits = 8, .right = -53, .mixAt = 6, .asksCopies = true, .left = 39, .width = 384 },
	{ .name = "le2", .tileBits = 8, .spriteBits = 8, .right = -46, .thirdBySecond = true, .plain = true, .guns = true },
	{ .name = "gxtype4", .tileBits = 8, .spriteBits = 6, .right = -79, .up = -24, .two = true, .width = 384, .maps = { -27, -25, -24, -22 },
		.turnedRight = -36, .turnedDown = 2 },
	{ .name = "gxtype4_vsn", .tileBits = 8, .spriteBits = 6, .right = -132, .up = -23, .two = true, .twice = true, .width = 576, .maps = { -52, -48, -48, -48 },
		.turnedRight = -30, .turnedDown = 1 },
	{ .name = "gxtype4sd2", .tileBits = 8, .spriteBits = 6, .right = -81, .up = -23, .two = true, .width = 384, .maps = { -29, -27, -26, -24 }, .mapsDown = -1,
		.turnedRight = -36, .turnedDown = 0 },
	{ .name = "gxtype3", .tileBits = 6, .spriteBits = 6, .right = -132, .up = -23, .two = true, .third = true, .twice = true, .width = 576,
		.maps = { -52, -48, -48, -48 }, .turnedRight = -30, .turnedDown = 1 },
	{ .name = "tokkae", .tileBits = 6, .spriteBits = 5, .right = -46, .shadowsAbove = true },
};

static void unload(void) {
	k056832Free(&hw.tiles), k053247Free(&hw.sprites), arcTilesFree(&hw.ground);
	konamiPictureFree(&hw.picture);
}

static void mode(void) {
	if (hw.kind->two) {
		twoShow();
	}
}

static bool load(char* problem, size_t size) {
	static const int8_t rights[K056832_LAYERS] = { -2, 0, 2, 3 };
	struct ArcMemory* const rom = arcMemory("maincpu");
	struct ArcMemory* const side = arcMemory("soundcpu");
	const struct ArcMemory* const samples = arcMemory("k054539");
	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]) && !hw.kind; i++) {
		if (!strcmp(arcGame.wiredAs->name, kinds[i].name) || !strcmp(arcGame.set->machine, kinds[i].name)) {
			hw.kind = &kinds[i];
		}
	}
	if (!hw.kind) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!rom || rom->size < ROM_END || !side || side->size < SIDE_ROM || !samples) {
		snprintf(problem, size, "This set (%s) lacks some of its ROMs", arcGame.set->name);
		return false;
	}
	hw.slow = strstr(arcGame.set->init, "posthack");
	hw.inputs = arcPort("INPUTS"), hw.system = arcPort("SYSTEM_DSW"), hw.service = arcPort("SERVICE");
	int const pictureLeft = hw.kind->width ? hw.kind->left : LEFT, width = hw.kind->width ? hw.kind->width : WIDTH;
	if (!k056832Load(&hw.tiles, "k056832", hw.kind->tileBits == 8 ? &eights : hw.kind->tileBits == 6 ? &sixes : &fivesTiles) || !spritesLoad()
			|| !konamiPictureLoad(&hw.picture, pictureLeft, TOP, width, HEIGHT)) {
		unload();
		snprintf(problem, size, "This set (%s) lacks some of its ROMs", arcGame.set->name);
		return false;
	}
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		hw.tiles.right[i] = hw.kind->two ? hw.kind->maps[i] : rights[i] + hw.kind->mapsRight;
		hw.tiles.down[i] = hw.kind->mapsDown;
	}
	hw.tiles.cell = tile;
	hw.sprites.right = hw.kind->right, hw.sprites.up = hw.kind->up ? hw.kind->up : -23, hw.sprites.early = true, hw.sprites.ignored = -1;
	hw.chips = (struct GxChips) { .maps = &gx.tiles, .mapsWiring = &hw.tiles, .sprites = &gx.sprites, .spritesWiring = &hw.sprites, .chooser = &gx.chooser,
		.mixer = &gx.mixer, .sprite = sprite, .colors = COLORS, .bits = hw.kind->spriteBits, .firstMixes = true, .runsLeft = (uint16_t) pictureLeft, .runsTop = TOP, .shadowsAbove = hw.kind->shadowsAbove, .fewer = hw.kind->fewer,
		.thirdBySecond = hw.kind->thirdBySecond };
	if (hw.kind->two) {
		const struct ArcMemory* const dots = arcMemory("gfx3");
		struct ArcLayout layout = { .width = 16, .height = 16, .planes = 8, .step = 2048, .plane = { 0, 1, 2, 3, 4, 5, 6, 7 } };
		for (unsigned i = 0; i < 16; i++) {
			layout.x[i] = 8 * i, layout.y[i] = 128 * i;
		}
		layout.count = dots ? (uint32_t) (dots->size * 8 / layout.step) : 0;
		if (!layout.count || !arcTilesLoad(&hw.ground, dots, &layout)) {
			unload();
			snprintf(problem, size, "This set (%s) lacks some of its ROMs", arcGame.set->name);
			return false;
		}
		hw.turned = (struct K053936Wiring) { .columns = TWO_SIDE, .rows = TWO_SIDE, .right = hw.kind->turnedRight, .down = hw.kind->turnedDown, .noWindow = true,
			.endless = true, .spills = arcMameLike && !hw.kind->third, .cell = ground };
		// The fourth type's turning map lies where SUB1 would, and the programs switch it on with SUB2's bit. (In MAME it is always on.)
		hw.chips.first = hw.chips.always = !hw.kind->third, hw.chips.second = hw.kind->third, hw.chips.either = hw.chips.first && !arcMameLike;
		if (hw.kind->third) {
			enum { MAPS = 0x40000, SIDE = 256 };
			const struct ArcMemory* const map = arcMemory("gfx4");
			if (!map || map->size < MAPS) {
				unload();
				snprintf(problem, size, "This set (%s) lacks some of its ROMs", arcGame.set->name);
				return false;
			}
			hw.map = map->data;
			hw.turned.columns = hw.turned.rows = SIDE, hw.turned.cell = groundRom;
		}
		hw.tiles.shares = hw.kind->twice;
	}
	k054539Rom(&hw.adpcm[0], samples->data, (uint32_t) samples->size), k054539Rom(&hw.adpcm[1], samples->data, (uint32_t) samples->size);

	for (unsigned i = 0; i < 8 && hw.kind->loud[1] != 0; i++) {  // (as MAME, by ear)
		hw.adpcm[1].gain[i] = hw.kind->loud[i >= (hw.kind->loud[0] == 1 ? 3 : 4)];
	}
	for (unsigned i = 0; i < 4 && hw.kind->guns; i++) {
		static const char* const tags[4] = { "LIGHT0_X", "LIGHT0_Y", "LIGHT1_X", "LIGHT1_Y" };
		hw.gun[i / 2][i % 2] = arcPort(tags[i]);
	}

	arcWordsToHost(rom->data, rom->size), arcWordsToHost(side->data, side->size);
	hw.rom = (const uint16_t*) (const void*) rom->data;
	if (!strcmp(arcGame.wiredAs->name, "tkmmpzdm")) {  // (as MAME: three maps stay off after its first screens, for a reason that nobody knows)
		uint16_t* const words = (uint16_t*) (void*) rom->data;
		words[2 * 0x810F1 + 1] &= (uint16_t) ~1, words[2 * 0x872EA] |= 0xE;
	}
	memset(&bus, 0, sizeof(bus)), memset(&sideBus, 0, sizeof(sideBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68020Map(&bus, 0, BIOS - 1, rom->data, NULL);
	arc68020Map(&bus, ROM_AT, ROM_END - 1, rom->data + ROM_AT, NULL);
	arc68020Map(&bus, WORK_AT, WORK_AT + WORK - 1, gx.ram, gx.ram);
	sideBus.readOther = sideRead, sideBus.writeOther = sideWrite;
	arc68kMap(&sideBus, 0, SIDE_ROM - 1, side->data, NULL);
	arc68kMap(&sideBus, 0x100000, 0x100000 + SIDE_RAM - 1, gx.sideRam, gx.sideRam);

	memset(settings.data, 0xFF, sizeof(settings.data));
	if (first && first->size == SETTINGS) {
		memcpy(settings.data, first->data, SETTINGS);
	}
	arcKept = (struct ArcKept) { settings.data, sizeof(settings.data) };
	arcWork = (struct ArcWork) { ARC_BIG(gx.ram), WORK, WORK_AT };
	arcOutput.width = width, arcOutput.height = HEIGHT, arcOutput.screens = hw.kind->two ? 2 : 0;
	arcOutput.frameRate = (double) DOTS / FRAME, arcOutput.soundRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	mode();
	arcWatched[0] = (struct ArcWork) { (uint8_t*) gx.ram, WORK, WORK_AT };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) gx.list, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (hw.kind->two ? two.colors[0] : gx.colors), sizeof(gx.colors), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) gx.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcStatePart(&settings, offsetof(struct Eeprom, data), NULL);
	arcStatePart(effectsRam, sizeof(effectsRam), NULL);
	for (unsigned i = 0; i < 3; i++) {
		arcStreamPart(&streams[i]);
	}
	if (hw.kind->two) {
		arcStatePart(&two, offsetof(__typeof__(two), shown) + 2 * (size_t) width * HEIGHT * sizeof(two.shown[0]), NULL);
	}
	arcStatePart(&gx, sizeof(gx), loaded);
	return true;
}

const struct ArcBoard konamigxBoard = { "Konami's System GX", load, unload, power, frame, mode };
