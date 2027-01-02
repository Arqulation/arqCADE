/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's zaccaria/zaccaria.cpp (BSD-3-Clause). */

#include "zaccaria.h"
#include "zacsound.h"
#include "../ppi.h"
#include "../konami/layers.h"

#include <string.h>

// A Z80, a map whose columns scroll up and down each by itself, and three groups of eight sprites before it. A chip that only answers a few reads with
// fixed numbers keeps copies out.
enum { HERTZ = SMALL_HERTZ_18 / 2, DOTS = 384, LINES = 264, WIDTH = 256, FIRST = 16, SEEN = 224, BLANK = FIRST + SEEN };
enum { MAIN };                                               // the processor, before the sound board's two
enum { P1, P2, SYSTEM, COINS, DSW0, DSW1, DSW2 };            // ports
enum { TURN_X, TURN_Y, SOUND_RESET, COUNTER = 6, NMI_ON };   // the switches at 6C00
enum { ANSWER = 0x08 };                                      // of COINS: the sound board's line
enum { PICKED };                                             // small.registers: which switches 6E00 reads
enum { VIDEO = 0x0000, MARKS = VIDEO + 0x400, VIDEO_SIZE = 0x800, WORK = 0x0800, WORK_SIZE = 0x800, COLUMNS = 0x1000, COLUMNS_SIZE = 0x40,
	SPRITES_A = 0x1040, SPRITES_A_SIZE = 0x20, SPRITES_B = 0x1060, SPRITES_B_SIZE = 0x40, RAM_ALL = 0x10A0 };  // small.ram
enum { SETS = 32, SPRITE_COLORS = 8 * SETS, ENTRIES = 0x200 };

static struct {
	struct ArcPpi ppi;
} board;
static struct {
	struct ArcTiles tiles, sprites;
	uint16_t pens[2 * SETS][8];                              // the map's sets of colors, then the sprites'
	bool first;                                              // which numbers the guard has
} hw;

// --- The memory ---

static uint8_t mainRead(uint16_t at) {
	if (at >= 0xE000) {
		at &= 0x7FFF;
		if (at < 0x6C00 || at >= 0x7000) {
			return 0;
		}
	}
	if (at >= 0x6400 && at < 0x6500) {
		switch (at & 0xFF) {
		case 0: return 0x50;
		case 1: case 2: case 3: case 5: case 7: return 0;
		case 4: return 0x40;
		case 6: return hw.first ? 0x70 : 0xA0;
		default: return small.ram[VIDEO + (at & 0x7FF)];
		}
	}
	if (at >= 0x6840 && at < 0x6860) {
		return small.ram[SPRITES_A + at - 0x6840];
	}
	if (at >= 0x6881 && at < 0x68C1) {
		return small.ram[SPRITES_B + at - 0x6881];
	}
	if (at >= 0x6C00 && at < 0x6E00) {
		switch (at & 7) {
		case 0: return (uint8_t) ((smallPort(COINS) & ~ANSWER) | (zacAnswer() ? ANSWER : 0));
		case 2: return 0x10;
		case 4: return 0x80;
		default: return 0;
		}
	}
	if (at >= 0x6E00 && at < 0x7000 && !(at & 7)) {
		return smallPort(DSW0 + small.registers[PICKED]);
	}
	if (at >= 0x7800 && at < 0x7804) {
		return arcPpiRead(&board.ppi, at & 3, (at & 3) < 3 ? smallPort(P1 + (at & 3)) : 0xFF);
	}
	if (at == 0x7C00) {
		smallWatchdog();
	}
	return 0;
}

static void switchSet(unsigned n, uint8_t data) {
	if (n <= TURN_Y && smallIsOn(n) != (data & 1)) {
		smallChange();
	}
	smallSwitch(n, data);
	switch (n) {
	case TURN_X: case TURN_Y:
		smallHw.turnX = smallIsOn(TURN_X), smallHw.turnY = smallIsOn(TURN_Y);
		break;
	case SOUND_RESET:
		smallTo(ZAC_AUDIO);
		smallTo(ZAC_MELODY);
		smallHold(ZAC_AUDIO, data & 1);
		smallHold(ZAC_MELODY, data & 1);
		break;
	case NMI_ON:
		if (!(data & 1)) {
			smallNmi(MAIN, false);
		}
		break;
	default: break;
	}
}

static void ppiWrite(unsigned n, uint8_t data) {             // its port C chooses one of three rows of switches
	arcPpiWrite(&board.ppi, n, data);
	switch (arcPpiPins(&board.ppi, 2, 0xFF) & 0xF0) {
	case 0xE0: small.registers[PICKED] = 0; break;
	case 0xD0: small.registers[PICKED] = 1; break;
	case 0xB0: small.registers[PICKED] = 2; break;
	default: break;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xE000) {
		at &= 0x7FFF;
		if (at < 0x6C00 || at >= 0x7000) {
			return;
		}
	}
	if (at >= 0x6800 && at < 0x6840) {
		smallChange();
		small.ram[COLUMNS + (at & 0x3F)] = data;
	} else if (at >= 0x6840 && at < 0x6860) {
		small.ram[SPRITES_A + at - 0x6840] = data;
	} else if (at >= 0x6881 && at < 0x68C1) {
		small.ram[SPRITES_B + at - 0x6881] = data;
	} else if (at >= 0x6C00 && at < 0x6E00) {
		switchSet(at & 7, data);
	} else if (at >= 0x6E00 && at < 0x7000 && !(at & 7)) {
		zacCommand(data);
	} else if (at >= 0x7800 && at < 0x7804) {
		ppiWrite(at & 3, data);
	}
}

static void line(unsigned n) {
	if (n == BLANK && smallIsOn(NMI_ON)) {
		smallNmi(MAIN, true);
	}
}

// --- The picture ---

static void map(struct KonamiPicture* p) {
	struct KonamiClip const c = konamiClip(p);
	const uint8_t* const video = small.ram + VIDEO;
	for (int x = c.left; x < c.right; x++) {
		// (What a column has goes by its place on the screen, however that is turned.)
		const uint8_t* const column = small.ram + COLUMNS + 2 * (smallHw.turnX ? 31 - x / 8 : x / 8);
		for (int y = c.top; y < c.bottom; y++) {
			unsigned const from = (unsigned) (y + column[0]) & 0xFF, at = from / 8 * 32 + (unsigned) x / 8;
			unsigned const code = video[at] | (video[at | 0x400] & 3u) << 8, set = (video[at | 0x400] >> 2 & 3u) | (column[1] & 7u) << 2;
			p->dots[(y - p->top) * p->width + x - p->left] = (uint16_t) (8 * set + hw.tiles.dots[code * 64 + from % 8 * 8 + (unsigned) x % 8]);
		}
	}
}

// Bytes: the line, the shape and its turns, the rest of the shape and the colors, the column. The second memory has the middle two the other way round.
static void sprites(struct KonamiPicture* p, const uint8_t* s, unsigned color, bool second) {
	for (unsigned i = 0; i < 8; i++, s += 4) {
		uint8_t const shape = s[1 + second], more = s[2 - second];
		if (s[3]) {
			smallSprite(p, &hw.sprites, (shape & 0x3Fu) | (more & 0xC0u), hw.pens[SETS + ((more & 7u) << 2 | color)], shape & 0x40, shape & 0x80,
				s[3] + 1, 242 - s[0]);
		}
	}
}

static void show(struct KonamiPicture* p) {
	map(p);
	sprites(p, small.ram + SPRITES_B, 2, true);
	sprites(p, small.ram + SPRITES_A, 1, false);
	sprites(p, small.ram + SPRITES_B + 0x20, 0, true);
}

// --- Loading ---

static void colorsSet(const uint8_t* prom) {
	static const struct ArcWire wires[2] = { { 3, { 1200, 1000, 820 }, 390, 0 }, { 2, { 1000, 820 }, 470, 0 } };
	uint8_t levels[2][256];
	uint32_t entries[ENTRIES];
	arcWires(wires, 2, levels);
	for (unsigned i = 0; i < ENTRIES; i++) {
		unsigned const a = prom[i], b = prom[i + ENTRIES];
		unsigned const red = (a >> 3 & 1) | (a >> 1 & 2) | (a << 1 & 4), green = (a & 1) | (b >> 2 & 2) | (b & 4), blue = (b >> 1 & 1) | (b << 1 & 2);
		// (A dot of 0 is black: what the schematics put there instead, the two games never use.)
		entries[i] = i & 0x38 ? (uint32_t) levels[0][red] << 16 | (uint32_t) levels[0][green] << 8 | levels[1][blue] : 0;
	}
	for (unsigned set = 0; set < SETS; set++) {
		for (unsigned dot = 0; dot < 8; dot++) {
			unsigned const at = set / 4 * 64 + dot * 8 + set % 4 * 2;
			smallHw.colors[8 * set + dot] = entries[at];
			smallHw.colors[SPRITE_COLORS + 8 * set + dot] = entries[at + 1];
			hw.pens[set][dot] = (uint16_t) (8 * set + dot);
			hw.pens[SETS + set][dot] = dot ? (uint16_t) (SPRITE_COLORS + 8 * set + dot) : ARC_CLEAR;
		}
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool boardLoad(void) {
	static const struct ArcLayout letters = { 8, 8, 3, 0x400, 64, { 0x20000, 0x10000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout shapes = { 16, 16, 3, 0x100, 256, { 0x20000, 0x10000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7, 64, 65, 66, 67, 68, 69, 70, 71 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 128, 136, 144, 152, 160, 168, 176, 184 } };
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!smallRom(MAIN, 0, 0xE000) || !proms || proms->size < 2 * ENTRIES || !arcTilesLoad(&hw.tiles, arcMemory("gfx1"), &letters)
			|| !arcTilesLoad(&hw.sprites, arcMemory("gfx1"), &shapes)) {
		return false;
	}
	hw.first = !strcmp(arcGame.wiredAs->name, "monymony");
	colorsSet(proms->data);
	arcWatched[0] = (struct ArcWork) { small.ram + WORK, WORK_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + VIDEO, VIDEO_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + COLUMNS, COLUMNS_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + SPRITES_A, SPRITES_A_SIZE, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + SPRITES_B, SPRITES_B_SIZE, 0 };
	arcWatched[5] = (struct ArcWork) { zacRam(ZAC_AUDIO), 0x80, 0 };
	arcWatched[6] = (struct ArcWork) { zacRam(ZAC_MELODY), 0x80, 0 };
	arcWork = (struct ArcWork) { small.ram + WORK, WORK_SIZE, 0x7000 };
	arcStatePart(&board, sizeof(board), NULL);
	zacLoad();
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcPpiReset(&board.ppi);
	zacPower();
}

static void mapSet(void) {
	uint8_t* const video = small.ram + VIDEO;
	smallMap(MAIN, 0x0000, 0x5FFF, smallRom(MAIN, 0, 0x6000), NULL);
	smallMap(MAIN, 0x6000, 0x63FF, video, video);
	smallMap(MAIN, 0x6400, 0x64FF, NULL, video + 0x400);
	smallMap(MAIN, 0x6500, 0x67FF, video + 0x500, video + 0x500);
	smallMap(MAIN, 0x7000, 0x77FF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x8000, 0xDFFF, smallRom(MAIN, 0x8000, 0x6000), NULL);
	smallHw.turnX = smallIsOn(TURN_X), smallHw.turnY = smallIsOn(TURN_Y);
	zacMap();
}

static const struct SmallMachine machines[] = {
	{ .name = "zaccaria", .hertz = SMALL_HERTZ_18, .dots = DOTS, .lines = LINES, .left = 0, .width = WIDTH, .first = FIRST, .seen = SEEN, .ram = RAM_ALL,
		.load = boardLoad, .unload = unload, .power = power, .map = mapSet, .loaded = zacLoaded, .line = line, .show = show,
		.soundRate = ZAC_RATE, .chips = zacChips, .circuit = &zacCircuit,
		.ports = { "P1", "P2", "SYSTEM", "COINS", "DSW.0", "DSW.1", "DSW.2" },
		.cpus = { { SMALL_Z80, HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false },
			{ SMALL_6800, ZAC_HERTZ, "audiopcb:audiocpu", zacAudioRead, zacAudioWrite, NULL, NULL, false },
			{ .kind = SMALL_6800, .hertz = ZAC_HERTZ, .rom = "audiopcb:melodycpu", .read = zacMelodyRead, .write = zacMelodyWrite,
				.beats = ZAC_BEATS, .beat = zacBeat } } },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard zaccariaBoard = { "Zaccaria", load, smallUnload, smallPower, smallFrame, smallMode };
