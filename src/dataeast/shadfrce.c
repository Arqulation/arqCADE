/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/shadfrce.cpp (BSD-3-Clause). */

// Technos' 68000 board of 1993: two maps of tiles with 64 colors each, chains of tiles as sprites with 32, letters in front of all, an interrupt at any
// line, and a Z80 with a YM2151 and an MSM6295.

#include "shadfrce.h"

#include <stdio.h>
#include <string.h>

#include "../slices.h"
#include "../tiles.h"
#include "decosound.h"

enum {
	CRYSTAL = 28000000, HERTZ = CRYSTAL / 2, YM_HERTZ = 3579545, OKI_HERTZ = 13495200 / 8,
	LINES = 272, TICKS_LINE = 448 * 4, TICKS_FRAME = LINES * TICKS_LINE, TOP = 8, WIDTH = 320, HEIGHT = 240, BOTTOM = TOP + HEIGHT, BAND = 16,
	MAPS = 0x4000, FRONT_AT = 0x100000, OTHER_AT = 0x102000, SPRITES = 0x2000, WORK = 0x10000, WORK_AT = 0x1F0000, COLORS = 0x4000,
	RASTER = 1, STEP = 2, BLANK = 4,       // what asks for an interrupt, of the first three levels
	SEEN = 0x4000, HIDDEN = 0x8000,        // a dot of the front map; one of a sprite that such a dot hides
	SHOW = 8, LINE_IRQS = 4, IRQS = 1,     // bits of the register for the interrupts
};
enum Scroll { FRONT_X, FRONT_Y, OTHER_X, OTHER_Y, SCROLLS };
enum Port { P1, P2, EXTRA, OTHER, SYSTEM, MISC, DSW1, DSW2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t maps[MAPS / 2], letters[SPRITES / 2], sprites[SPRITES / 2], shown[SPRITES / 2], colors[COLORS], ram[WORK / 2];
	uint16_t scroll[SCROLLS], turned, how, raster;
	uint8_t asks, light, late;
	uint8_t soundRam[0x1000];
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles letters, sprites, tiles;
	unsigned drawn;                // up to this line of the picture
	unsigned line;                 // the one that is shown
} hw;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static uint16_t frontPens[64][64], otherPens[16][64], letterPens[16][16], spritePens[2][128][32];
static uint16_t backDots[WIDTH * BOTTOM], spriteDots[WIDTH * BOTTOM], letterDots[WIDTH * BOTTOM], shownDots[WIDTH * BOTTOM];
static struct ArcCanvas back = { .dots = backDots, .width = WIDTH, .height = BOTTOM }, objects = { .dots = spriteDots, .width = WIDTH, .height = BOTTOM },
	letters = { .dots = letterDots, .width = WIDTH, .height = BOTTOM };

static struct ArcCell frontCell(unsigned column, unsigned row) {
	const uint16_t* const at = board.maps + (row * 32 + column) * 2;
	unsigned const color = at[0] & 0x1F;
	return (struct ArcCell) { .tile = at[1] & 0x3FFF, .pens = frontPens[color & 0x10 ? color ^ 0x30 : color], .flipX = at[0] & 0x40, .flipY = at[0] & 0x80 };
}

static struct ArcCell otherCell(unsigned column, unsigned row) {
	uint16_t const at = board.maps[(OTHER_AT - FRONT_AT) / 2 + row * 32 + column];
	return (struct ArcCell) { .tile = at & 0xFFF, .pens = otherPens[at >> 12] };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	const uint16_t* const at = board.letters + (row * 64 + column) * 2;
	return (struct ArcCell) { .tile = (at[0] & 0xFF) | (at[1] & 15u) << 8, .pens = letterPens[at[1] >> 4 & 15] };
}

// A later sprite of the list covers an earlier one, even where it is itself behind the front map.
static void spritesDraw(void) {
	arcCanvasStart(&objects, ARC_CLEAR);
	objects.top = TOP;
	for (const uint16_t* s = board.shown; s < board.shown + SPRITES / 2; s += 8) {
		if (!(s[0] & 4)) {
			continue;
		}
		int const x = ((s[4] & 1) << 8 | (s[5] & 0xFF)) + 1, y = 0x100 - ((s[0] & 3) << 8 | (s[1] & 0xFF));
		unsigned const color = s[4] & 0x3E, height = (s[0] >> 5 & 7) + 1;
		const uint16_t* const pens = spritePens[s[4] >> 6 & 1][color & 0x20 ? color ^ 0x60 : color];
		for (unsigned i = 0; i < height; i++) {
			int const at = y - 16 * (int) i - 16;
			for (unsigned part = 0; part < 4; part++) {
				arcDraw(&objects, &hw.sprites, ((s[2] & 0xFFu) << 8 | (s[3] & 0xFF)) + i, pens, s[0] & 0x10, s[0] & 8, x - (part & 1 ? 0x200 : 0),
					at + (part & 2 ? 0x200 : 0));
			}
		}
	}
}

static uint32_t hue(uint16_t c) {
	// How bright the picture is, is in the register's upper five bits: the program always sets the two lowest ones beside them. (MAME takes all eight.)
	uint32_t const red = c & 0x1F, green = c >> 5 & 0x1F, blue = c >> 10 & 0x1F, light = arcMameLike ? board.light : board.light >> 3, full = arcMameLike ? 255 : 31;
	return ((red << 3 | red >> 2) * light / full) << 16 | ((green << 3 | green >> 2) * light / full) << 8 | (blue << 3 | blue >> 2) * light / full;
}

// The picture up to this line (without it), as the registers and the maps are now
static void drawTo(unsigned line) {
	unsigned const from = hw.drawn, to = line > BOTTOM ? BOTTOM : line;
	if (from >= to) {
		return;
	}
	hw.drawn = to;
	bool const shown = board.how & SHOW, turned = board.turned & 1;
	back.right = letters.right = WIDTH, back.top = letters.top = (int) from, back.bottom = letters.bottom = (int) to;
	for (unsigned i = from * WIDTH; i < to * WIDTH; i++) {
		letterDots[i] = ARC_CLEAR;
	}
	if (shown) {
		arcMap(&back, &hw.tiles, 32, 32, board.scroll[OTHER_X], board.scroll[OTHER_Y], turned, turned, otherCell);
		arcMap(&back, &hw.tiles, 32, 32, board.scroll[FRONT_X], board.scroll[FRONT_Y], turned, turned, frontCell);
		arcMap(&letters, &hw.letters, 64, 32, 0, 0, turned, turned, letterCell);
	}
	for (unsigned i = from * WIDTH; i < to * WIDTH; i++) {
		uint16_t const behind = backDots[i], object = spriteDots[i], letter = letterDots[i];
		uint16_t const dot = letter != ARC_CLEAR ? letter : object != ARC_CLEAR && !(object & HIDDEN && behind & SEEN) ? object : behind;
		shownDots[i] = shown ? dot & (COLORS - 1) : ARC_CLEAR;
	}
}

// The whole picture takes its colors as they are when the blank begins.
static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		hues[i] = hue(board.colors[i]);
	}
	uint32_t* out = arcPicture;
	for (unsigned i = TOP * WIDTH; i < BOTTOM * WIDTH; i++) {
		*out++ = shownDots[i] == ARC_CLEAR ? 0 : hues[shownDots[i]];
	}
}

// --- The 68000's bus ---

static void ask(void) {
	arc68kIrq(&board.cpu, board.asks & BLANK ? 3 : board.asks & STEP ? 2 : board.asks & RASTER ? 1 : 0);
}

static bool isThereNow(unsigned line) {                      // whether this line has begun, as the read's cycle sees it; they are counted from the blank's first
	return isThere(&board.clock, readCycle68k(), (uint64_t) line * TICKS_LINE, CRYSTAL / 4);
}

static uint16_t portsRead(unsigned n) {
	uint32_t const one = *hw.port[DSW1], two = *hw.port[DSW2];
	bool const blank = !isThereNow(LINES - BOTTOM) || isThereNow(LINES - 1);  // (a line early: the program looks for it before its interrupt)
	switch (n) {
	case 0: return (uint16_t) ((*hw.port[P1] & 0xFF) | (two & 0xC0) << 6 | (*hw.port[SYSTEM] & 15) << 8);
	case 1: return (uint16_t) ((*hw.port[P2] & 0xFF) | (two & 0x3F) << 8);
	case 2: return (uint16_t) ((*hw.port[EXTRA] & 0xFF) | (one & 0x3F) << 8);
	default: return (uint16_t) ((*hw.port[OTHER] & 0xFF) | (one & 0xC0) << 2 | (*hw.port[MISC] & 0x38) << 8 | (blank ? 0x400 : 0));
	}
}

static uint16_t readOther(uint32_t a, uint16_t mask) {
	(void) mask;
	return a >= 0x1D0020 && a < 0x1D0028 ? portsRead(a >> 1 & 3) : 0;
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	if (a >> 13 == 0x140000 >> 13) {                     // (a written byte is on both halves of the bus, and the letters take whole words)
		board.letters[a >> 1 & (SPRITES / 2 - 1)] = data;
		return;
	}
	switch (a & ~1u) {
	case 0x1C0000: case 0x1C0002: case 0x1C0004: case 0x1C0006:
		board.scroll[a >> 1 & 3] = data & 0x1FF;
		break;
	case 0x1C000A: board.turned = data & 1; break;
	case 0x1D0000: case 0x1D0002: case 0x1D0004:
		board.asks &= (uint8_t) ~(BLANK >> (a >> 1 & 3));
		ask();
		break;
	case 0x1D0006: board.how = data; break;
	case 0x1D0008: board.raster = data; break;
	case 0x1D000C:
		if (mask & 0xFF00) {
			decoSoundLatch(nowTicks(), (uint8_t) (data >> 8));
		}
		if (mask & 0xFF) {
			board.light = (uint8_t) data;
		}
		break;
	default: break;
	}
}

// --- The sound ---

static void oneBank(uint32_t a, uint8_t data) {
	(void) a;
	decoSoundOkiBank(0, (data & 1) * 0x40000u);
}
static const struct DecoPlace places[] = { { 0xC800, 0xC801, DECO_OPM }, { 0xD800, 0xD800, DECO_OKI }, { 0xE000, 0xE000, DECO_LATCH }, { 0xE800, 0xE800, DECO_BOARD } };
static const struct DecoSound sounds = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .opm = YM_HERTZ, .oki = { OKI_HERTZ }, .latchNmi = true, .opmAsks = true, .stereo = true,
	.programTo = 0xBFFF, .ramFrom = 0xC000, .ramSize = 0x800, .places = places, .count = sizeof(places) / sizeof(places[0]), .opmGain = 0.50, .okiGain = { 0.50 },
	.write = oneBank };

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const chars = arcMemory("chars"), *const sprites = arcMemory("sprites"), *const tiles = arcMemory("tiles");
	if (!chars || !sprites || !tiles) {
		return false;
	}
	uint32_t const fifth = (uint32_t) (sprites->size / 5) * 8, third = (uint32_t) (tiles->size / 3) * 8;
	struct ArcLayout letter = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .count = (uint32_t) (chars->size / 32), .plane = { 0, 2, 4, 6 } };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 5, .step = 32 * 8, .count = fifth / (32 * 8),
		.plane = { 4 * fifth, 3 * fifth, 2 * fifth, fifth, 0 } };
	struct ArcLayout tile = { .width = 16, .height = 16, .planes = 6, .step = 64 * 8, .count = third / (64 * 8),
		.plane = { 8, 0, third + 8, third, 2 * third + 8, 2 * third } };
	for (unsigned i = 0; i < 16; i++) {
		letter.x[i % 8] = i % 8 / 2 * 64 + 1 - i % 2, letter.y[i % 8] = i % 8 * 8;
		sprite.x[i] = i / 8 * 128 + i % 8, sprite.y[i] = i * 8;
		tile.x[i] = i / 8 * 256 + i % 8, tile.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.letters, chars, &letter) && arcTilesLoad(&hw.sprites, sprites, &sprite) && arcTilesLoad(&hw.tiles, tiles, &tile);
}

static void pensMake(void) {
	enum { SPRITE_COLORS = 0x1000, FRONT_COLORS = 0x2000, OTHER_COLORS = 0x3000 };
	for (unsigned i = 0; i < 64 * 64; i++) {
		frontPens[i / 64][i % 64] = i % 64 ? (uint16_t) ((FRONT_COLORS + i) | SEEN) : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 16 * 64; i++) {
		otherPens[i / 64][i % 64] = (uint16_t) (OTHER_COLORS + i);
	}
	for (unsigned i = 0; i < 16 * 16; i++) {
		letterPens[i / 16][i % 16] = i % 16 ? (uint16_t) (i / 16 * 64 + i % 16) : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 2 * 128 * 32; i++) {
		unsigned const dot = i % 32, hidden = i / (128 * 32);
		spritePens[hidden][i / 32 % 128][dot] = dot ? (uint16_t) (SPRITE_COLORS + i % (128 * 32)) | (hidden ? HIDDEN : 0) : ARC_CLEAR;
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	clocksSet();
	board.clock.rest %= board.clock.base;
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.tiles);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "EXTRA", "OTHER", "SYSTEM", "MISC", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x100000 || !player || player->size < 0x10000 || !samples || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	pensMake();
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, FRONT_AT, FRONT_AT + MAPS - 1, board.maps, board.maps);
	arc68kMap(&bus, 0x140000, 0x141FFF, board.letters, NULL);
	arc68kMap(&bus, 0x142000, 0x143FFF, board.sprites, board.sprites);
	arc68kMap(&bus, 0x180000, 0x187FFF, board.colors, board.colors);
	arc68kMap(&bus, WORK_AT, WORK_AT + WORK - 1, board.ram, board.ram);

	struct DecoSound sound = sounds;
	sound.program = player->data, sound.samples[0] = samples;
	decoSoundLoad(&sound, CRYSTAL);
	decoSoundShare(0xF000, 0xFFFF, board.soundRam);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), WORK, WORK_AT };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, MAPS, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.letters, SPRITES, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.sprites, SPRITES, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.colors, COLORS * 2, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.light = 255;
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

static void lineReached(unsigned line) {
	if (board.how & LINE_IRQS && line == board.raster) {
		board.raster = (uint16_t) ((board.raster + 1) % HEIGHT);
		drawTo(board.raster);
		board.asks |= RASTER;
	}
	if (board.how & IRQS && (line % BAND == 0 || line == BOTTOM)) {
		drawTo(line);
		board.asks |= line == BOTTOM ? BLANK : STEP;
	}
	ask();
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	memcpy(board.shown, board.sprites, sizeof(board.shown));
	spritesDraw();
	hw.drawn = BOTTOM;
	for (unsigned i = 0; i < LINES; i++) {
		hw.line = (i + BOTTOM) % LINES;
		hw.drawn = hw.line ? hw.drawn : TOP;
		board.late = board.late && hw.line;
		if (!board.late) {
			lineReached(hw.line);
		}
		uint64_t const to = (uint64_t) (i + 1) * TICKS_LINE;
		arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, to, CRYSTAL / 4));
		decoSoundTo(to);
	}
	drawTo(BOTTOM);
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard shadfrceBoard = { "Technos' 68000 board of 1993", load, unload, power, frame, mode };
