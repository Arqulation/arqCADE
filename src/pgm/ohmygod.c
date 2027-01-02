/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atlus/ohmygod.cpp (BSD-3-Clause). */

// Atlus's board of 1993 and 1994: a 68000, one layer of tiles, two lists of sprites of which one is shown, and an MSM6295 with a bank

#include "ohmygod.h"
#include "../oki6295.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, BASE = 12000000, TICKS_FRAME = BASE / FRAMES, CPU_HERTZ = 12000000, OKI_HERTZ = 2000000, MIX_HERTZ = 48000,
	LEFT = 96, WIDTH = 320, HEIGHT = 240, COLORS = 0x400, SPRITES = 0x400, SPRITE = 4, SPRITE_LEFT = 29, SPRITE_COLORS = 0x200,
	DOG_SECONDS = 3,                               // MAME's guess at the watchdog's time
	MAP = 64, MAP_AT = 0x4000 / 2, SCROLL_X = 0x81EC, SCROLL_Y = 0x81EF, VOICES = 0x200000, VOICE_BANK = 0x20000,
};
enum Port { P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, okiClock;
	struct Oki6295 oki;
	uint16_t layers[0x10000 / 2];                  // the tile map is its second quarter
	uint16_t sprites[2][SPRITES * SPRITE];
	uint16_t ram[0xC000 / 2];
	uint16_t colors[COLORS];
	int64_t dogBites;                              // when, in ticks from the frame's start
	uint16_t scrollX, scrollY;
	uint8_t list;                                  // the list of sprites that is shown
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	uint8_t bankShift;                             // where the sound's bank is in the byte that sets it
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, sprites;
	struct Oki6295Rom voice;
} hw;
static struct Arc68kBus bus;
static struct ArcStream said;

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.voice, arcCycles(&board.okiClock, ticks), &said);
}

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at >= 0x600000 && at < 0x600800) {
		return board.colors[(at & 0x7FE) / 2];
	}
	switch (at) {
	case 0x800000: return (uint16_t) *hw.port[P1];
	case 0x800002: return (uint16_t) *hw.port[P2];
	case 0xA00000: return (uint16_t) *hw.port[DSW1];
	case 0xA00002: return (uint16_t) *hw.port[DSW2];
	case 0xB00000: saidTo(now()); return oki6295Read(&board.oki);
	case 0xC00000: board.dogBites = (int64_t) now() + (int64_t) DOG_SECONDS * BASE; return 0;
	default: return 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at >= 0x600000 && at < 0x600800) {
		put(&board.colors[(at & 0x7FE) / 2], data, mask);
		return;
	}
	switch (at) {
	case 0x400000: put(&board.scrollX, data, mask); break;
	case 0x400002: put(&board.scrollY, data, mask); break;
	case 0x900000:
		if (mask & 0xFF) {
			saidTo(now());
			board.oki.bank = ((data >> hw.bankShift & 15u) - 1) * VOICE_BANK;  // (the banks are seen from the second 128 KB on)
		}
		break;
	case 0xB00000:
		if (mask & 0xFF) {
			saidTo(now());
			oki6295Write(&board.oki, &hw.voice, (uint8_t) data);
		}
		break;
	case 0xD00000: board.list = mask & 0x8000 ? data >> 15 : board.list; break;
	default: break;
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

static uint16_t pens[2 * 16][16];                  // the tiles' colors, then the sprites'

static struct ArcCell cell(unsigned column, unsigned row) {
	const uint16_t* const at = &board.layers[MAP_AT + 2 * (row * MAP + column)];
	return (struct ArcCell) { at[1], pens[at[0] >> 8 & 15], false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t shades[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, MAP, MAP, (board.scrollX - SCROLL_X + LEFT) & 511, (board.scrollY - SCROLL_Y) & 511, false, false, cell);
	for (unsigned n = 0; n < SPRITES; n++) {
		const uint16_t* const s = &board.sprites[board.list][n * SPRITE];
		arcDraw(&canvas, &hw.sprites, s[3] & 0xFFF, pens[16 + (s[2] & 15)], s[3] >> 15, false, s[0] - SPRITE_LEFT - LEFT, (int16_t) s[1]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i], r = c >> 5 & 31, g = c >> 10 & 31, b = c & 31;
		shades[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, shades);
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE);
	arcClockRate(&board.okiClock, OKI_HERTZ, (uint64_t) BASE * oki6295Clocks(true));
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	oki6295Loaded(&board.oki);
	arcStreamLoaded(&said);
	board.list &= 1, board.late &= 1;
	board.dogBites = board.dogBites < 0 ? 0 : board.dogBites;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const voice = arcMemory("oki");
	const struct ArcMemory *const small = arcMemory("chars"), *const large = arcMemory("sprites");
	struct ArcLayout tile = { 8, 8, 4, small ? small->size / 32 : 0, 256, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	struct ArcLayout sprite = { 16, 16, 4, large ? large->size / 128 : 0, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = sprite.x[i] = i * 4, tile.y[i] = i * 32, sprite.y[i] = i * 64;
	}
	if (!program || program->size < 0x80000 || !voice || voice->size < VOICES || !small || !large || !arcTilesLoad(&hw.tiles, small, &tile) ||
			!arcTilesLoad(&hw.sprites, large, &sprite)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.bankShift = strcmp(arcGame.wiredAs->name, "naname") ? 4 : 0;
	hw.voice = (struct Oki6295Rom) { voice->data, VOICES, VOICE_BANK };
	hw.port[P1] = arcPort("P1"), hw.port[P2] = arcPort("P2"), hw.port[DSW1] = arcPort("DSW1"), hw.port[DSW2] = arcPort("DSW2");
	for (unsigned i = 0; i < 32 * 16; i++) {
		pens[i / 16][i % 16] = (uint16_t) (i < 16 * 16 ? i : i % 16 ? SPRITE_COLORS + i - 16 * 16 : ARC_CLEAR);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, 0x300000, 0x30FFFF, board.layers, board.layers);
	arc68kMap(&bus, 0x700000, 0x703FFF, board.sprites, board.sprites);
	arc68kMap(&bus, 0x704000, 0x70FFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0x704000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (board.layers + MAP_AT), MAP * MAP * 4, 0x304000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0x700000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x600000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&said);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	oki6295Power(&board.oki, true);
	board.oki.bank = 0u - VOICE_BANK;
	board.dogBites = (int64_t) DOG_SECONDS * BASE;
	arcStreamSet(&said, (double) OKI_HERTZ / oki6295Clocks(true), MIX_HERTZ, 1.0 * 16);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The watchdog's: the memories stay as they are. The games count on it: they mark their RAM when they are switched on, and wait to be started again.
static void restart(void) {
	int64_t const made = board.oki.at;
	arc68kIrq(&board.cpu, 0);
	arc68kReset(&board.cpu, &bus);
	oki6295Power(&board.oki, true);
	board.oki.at = made, board.oki.bank = 0u - VOICE_BANK;
	board.list = 0;
	board.dogBites += (int64_t) DOG_SECONDS * BASE;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * (MIX_HERTZ / FRAMES)];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	for (uint64_t until = 0; until < TICKS_FRAME;) {
		until = board.dogBites < TICKS_FRAME ? (uint64_t) board.dogBites : TICKS_FRAME;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, until));
		if (board.dogBites <= (int64_t) until) {
			saidTo(until);
			restart();
		}
	}
	board.dogBites -= TICKS_FRAME;
	show();
	saidTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&said, sums, MIX_HERTZ / FRAMES);
	arcSoundFinish(sums, MIX_HERTZ / FRAMES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard ohmygodBoard = { "Atlus's board with one layer", load, unload, power, frame, mode };
