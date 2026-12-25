/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/spbactn.cpp (BSD-3-Clause). */

// Tecmo's pinball boards of 1989 and 1991: a 68000, two maps of tiles of 16 x 8 dots, chained sprites, a mixer that adds the light of two of them, and a Z80
// with a YM3812 and an MSM6295. The prototype has a second screen, with a Z80 of its own.

#include "spbactn.h"

#include <stdio.h>
#include <string.h>

#include "../arcade.h"
#include "../tiles.h"
#include "decosound.h"
#include "tecmomix.h"
#include "tecmospr.h"

enum {
	CRYSTAL = 22656000, HERTZ = 12000000, SOUND_HERTZ = 4000000, LINES = 262, TICKS_FRAME = 720 * LINES * 2, TICKS_EVEN = CRYSTAL / 60,
	WIDTH = 512, HEIGHT = 224, TOP = 16, SIDE = 256,
	RAM = 0x4000, MAP = 0x8000, OBJECTS = 0x1000, PALETTE = 0x2800, PALETTE_ROOM = 0x3000, COLORS = PALETTE / 2, PENS = 16, GROUPS = 32, IRQ = 3,
	MORE_RAM = 0x800, MORE_MAP = 0x1000, MORE_PALETTE = 0x200, MORE_PLACE = 0x100, MORE_COLORS = MORE_PALETTE / 2,
};
enum Port { PLAYER_1, PLAYER_2, SYSTEM, SWITCHES_1, SWITCHES_2, PORTS };
enum Layer { REAR, FRONT, LAYERS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 more;         // the second screen's processor
	struct ArcClock clock, moreClock;
	uint8_t ram[RAM];
	uint16_t maps[LAYERS][MAP / 2], objects[OBJECTS / 2], palette[PALETTE_ROOM / 2];
	uint8_t moreRam[MORE_RAM], moreMap[MORE_MAP], morePalette[MORE_PALETTE], morePlace[MORE_PLACE];
	uint16_t latch, across, down;
	uint8_t latched, late;
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles maps[LAYERS], sprites, more;
	uint32_t ticks;             // a frame's
	bool first;                 // the prototype
	bool second;                // its second screen is the one that is shown
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus moreBus;
static uint16_t layerDots[LAYERS][WIDTH * SIDE], spriteDots[WIDTH * SIDE], pens[GROUPS][PENS], morePens[PENS][PENS];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static struct ArcCell mapCell(unsigned column, unsigned row, enum Layer layer) {
	const uint16_t* const map = board.maps[layer];
	unsigned const at = row * 64 + column, thin = layer == FRONT && map[at] & 8 ? GROUPS / 2 : 0;
	return (struct ArcCell) { .tile = map[MAP / 4 + at], .pens = pens[(map[at] >> 4 & 15) | thin] };
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(column, row, REAR);
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(column, row, FRONT);
}
static struct ArcCell moreCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column, look = board.moreMap[MORE_MAP / 2 + at];
	return (struct ArcCell) { .tile = board.moreMap[at] | (look & 15) << 8, .pens = morePens[look >> 4] };
}

static void spritesDraw(void) {
	enum { SHOWN = 4, WORDS = 8 };
	struct ArcCanvas canvas = { .dots = spriteDots, .width = WIDTH, .height = SIDE };
	arcCanvasStart(&canvas, 0);
	for (const uint16_t* s = board.objects; s < board.objects + OBJECTS / 2; s += WORDS) {
		if (!(s[0] & SHOWN)) {
			continue;
		}
		unsigned const across = s[2] & 3, down = s[2] & 3;
		uint32_t const chain = ((1u << 2 * across) - 1) & 0x15, chainDown = ((1u << 2 * down) - 1) & 0x2A;
		int x = s[4] & 0x3FF, y = s[3] & 0x1FF;
		x -= x >= 512 ? 1024 : 0, y -= y >= 256 ? 512 : 0;
		uint16_t own[PENS] = { ARC_CLEAR };
		for (unsigned i = 1; i < PENS; i++) {
			own[i] = (uint16_t) ((s[0] & 0x3F0) << 4 | (s[2] & 0xF0) | i);
		}
		tecmoSpriteDraw(&canvas, &hw.sprites, &(struct TecmoSprite) { .tile = s[1] & ~(chain | chainDown), .across = (uint8_t) (1u << across), .down = (uint8_t) (1u << down),
			.flipX = s[0] & 1, .flipY = s[0] & 2, .x = x, .y = y, .pens = own });
	}
}

static uint32_t hueOf(uint16_t color) {    // (the prototype has red and green the other way round)
	unsigned const low = color & 15, middle = color >> 4 & 15, blue = color >> 8 & 15;
	return ((hw.first ? middle : low) << 16 | (hw.first ? low : middle) << 8 | blue) * 17;
}

static void moreShow(void) {
	static uint32_t hues[MORE_COLORS];
	struct ArcCanvas canvas = { .dots = spriteDots, .width = SIDE, .height = SIDE, .right = SIDE, .top = TOP, .bottom = TOP + HEIGHT };
	arcMap(&canvas, &hw.more, 64, 32, 0, 0, false, false, moreCell);
	for (unsigned i = 0; i < MORE_COLORS; i++) {
		hues[i] = hueOf((uint16_t) (board.morePalette[2 * i] << 8 | board.morePalette[2 * i + 1]));
	}
	for (unsigned i = 0; i < SIDE * HEIGHT; i++) {
		arcPicture[i] = hues[spriteDots[TOP * SIDE + i]];
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static const struct TecmoMix mixes[2] = {
		{ .priorityAt = 8, .blendAt = 10, .colorAt = 4, .rear = 0xB00, .front = 0xA00, .text = 0x900, .sprites = 0x800, .rearLit = 0x300, .frontLit = 0x200, .textLit = 0x100,
			.spritesLit = 0, .spritesThin = 0x1000, .frontThin = 0x1100, .floor = 0xB00, .floorLit = 0x300 },
		{ .priorityAt = 12, .blendAt = 14, .colorAt = 8, .rear = 0xB00, .front = 0xA00, .text = 0x900, .sprites = 0x800, .rearLit = 0x300, .frontLit = 0x200, .textLit = 0x100,
			.spritesLit = 0, .spritesThin = 0x1000, .frontThin = 0x1100, .floor = 0xB00, .floorLit = 0x300 },
	};
	static uint32_t hues[COLORS];
	if (hw.second) {
		moreShow();
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hues[i] = hueOf(board.palette[i]);
	}
	for (unsigned i = 0; i < LAYERS; i++) {
		struct ArcCanvas canvas = { .dots = layerDots[i], .width = WIDTH, .height = SIDE };
		arcCanvasStart(&canvas, 0);
		canvas.top = TOP, canvas.bottom = TOP + HEIGHT;
		arcMap(&canvas, &hw.maps[i], 64, 128, i ? 0 : board.across, i ? 0 : board.down, false, false, i ? frontCell : rearCell);
	}
	spritesDraw();
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const at = TOP * WIDTH + i;
		arcPicture[i] = tecmoMixDot(&mixes[hw.first], hues, layerDots[REAR][at], layerDots[FRONT][at], 0, spriteDots[at]);
	}
}

// --- The second screen's processor ---

static uint8_t moreRead(uint16_t a) {
	board.latched = a == 0xD800 || a == 0xD801 ? 0 : board.latched;
	return a == 0xD800 ? (uint8_t) board.latch : a == 0xD801 ? board.latch >> 8 : 0;
}

static void moreWrite(uint16_t a, uint8_t data) {
	(void) a;
	(void) data;
}

static void moreTaken(void) {
	board.more.irq = 0;
}

static void moreTo(uint64_t ticks) {
	arcZ80Run(&board.more, &moreBus, arcCycles(&board.moreClock, ticks));
}

// --- The main processor's bus ---

static uint16_t readOther(uint32_t a, uint16_t mask) {
	static const uint8_t which[2][8] = { { PLAYER_1, PLAYER_2, SYSTEM, SWITCHES_1, SWITCHES_2, PORTS, PORTS, PORTS },
		{ PLAYER_1, PLAYER_2, PORTS, SWITCHES_1, PORTS, PORTS, PORTS, PORTS } };
	unsigned const at = hw.first ? (a - 0x90000) >> 1 : (a - 0x90000) >> 4;
	(void) mask;
	return a >> 8 == 0x900 && at < 8 && !(a & (hw.first ? 0 : 14)) && which[hw.first][at] < PORTS ? (uint16_t) *hw.port[which[hw.first][at]] : 0;
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	enum { SOUND = 0x90010, SOUND_FIRST = 0x90006, ACK = 0x90020, ACK_FIRST = 0x90002 };
	uint32_t const at = a & ~1u;
	if (at == (hw.first ? ACK_FIRST : ACK)) {
		arc68kIrq(&board.cpu, 0);
	} else if (at == (hw.first ? SOUND_FIRST : SOUND)) {
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
	} else if (hw.first && at == 0x9000E) {
		moreTo(nowTicks());
		board.latch = data & mask;
		board.more.nmi = board.latched ? board.more.nmi : 1, board.latched = 1;
	} else if (hw.first && at == 0x90124) {
		put(&board.down, data, mask);
	} else if (hw.first && at == 0x9012C) {
		put(&board.across, data, mask);
	}
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const front = arcMemory("fgtiles"), *const rear = arcMemory("bgtiles"), *const sprites = arcMemory("sprites"), *const more = arcMemory("extragfx");
	if (!front || !rear || !sprites || (hw.first && !more)) {
		return false;
	}
	struct ArcLayout wide = { .width = 16, .height = 8, .planes = 4, .step = 64 * 8, .count = (uint32_t) (front->size / 64), .plane = { 0, 1, 2, 3 } };
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .count = (uint32_t) (sprites->size / 32), .plane = { 0, 1, 2, 3 } };
	struct ArcLayout split = { .width = 16, .height = 8, .planes = 4, .step = 32 * 8, .count = (uint32_t) (rear->size / 64), .plane = { 3, 2, 1, 0 } };  // two ROMs side by side
	for (unsigned i = 0; i < 16; i++) {
		static const uint8_t halves[8] = { 4, 0, 4, 0, 12, 8, 12, 8 };
		wide.x[i] = i % 8 * 4 + i / 8 * 256, wide.y[i % 8] = i % 8 * 32, small.x[i % 8] = i % 8 * 4, small.y[i % 8] = i % 8 * 32;
		split.x[i] = halves[i % 8] + i / 8 * 128 + (i & 2 ? 0 : (uint32_t) (rear->size / 2) * 8), split.y[i % 8] = i % 8 * 16;
	}
	bool good = arcTilesLoad(&hw.maps[FRONT], front, &wide) && arcTilesLoad(&hw.sprites, sprites, &small);
	if (hw.first) {
		small.count = (uint32_t) (more->size / 32), wide.count = (uint32_t) (rear->size / 64);
		return good && arcTilesLoad(&hw.more, more, &small) && arcTilesLoad(&hw.maps[REAR], rear, &wide);
	}
	return good && arcTilesLoad(&hw.maps[REAR], rear, &split);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
	board.moreClock.hertz = SOUND_HERTZ, board.moreClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	if (hw.first) {
		arcZ80Loaded(&board.more);
	}
	clocksSet();
	board.clock.rest %= CRYSTAL, board.moreClock.rest %= CRYSTAL;
	board.latched &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.maps[REAR]);
	arcTilesFree(&hw.maps[FRONT]);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.more);
	memset(&hw, 0, sizeof(hw));
}

static void moreLoad(const struct ArcMemory* program) {
	memset(&moreBus, 0, sizeof(moreBus));
	moreBus.readOther = moreRead, moreBus.writeOther = moreWrite, moreBus.acknowledge = moreTaken;
	arcZ80Map(&moreBus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&moreBus, 0xC000, 0xC7FF, board.moreRam, board.moreRam);
	arcZ80Map(&moreBus, 0xD000, 0xD1FF, board.morePalette, board.morePalette);
	arcZ80Map(&moreBus, 0xD200, 0xD2FF, board.morePlace, board.morePlace);  // (MAME has one byte there)
	arcZ80Map(&moreBus, 0xE000, 0xEFFF, board.moreMap, board.moreMap);
}

static bool load(char* problem, size_t size) {
	enum { PROGRAM = 0x40000, PLAYER = 0x10000 };
	static const char* const tags[2][PORTS] = { { "IN0", "IN1", "SYSTEM", "DSW1", "DSW2" }, { "IN0", "IN1", "SYSTEM", "DSW", "DSW2" } };
	static const struct DecoPlace places[] = { { 0xF800, 0xF800, DECO_OKI }, { 0xF810, 0xF811, DECO_OPL }, { 0xFC20, 0xFC20, DECO_LATCH } };
	memset(&hw, 0, sizeof(hw));
	hw.first = !strcmp(arcGame.set->machine, "spbactnp");
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki"), *const more = arcMemory("extracpu");
	if (!program || program->size < PROGRAM || !player || player->size < PLAYER || !samples || (hw.first && (!more || more->size < 0xC000)) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[hw.first][i]);
	}
	for (unsigned i = 0; i < GROUPS * PENS; i++) {
		pens[i / PENS][i % PENS] = i % PENS ? (uint16_t) i : ARC_CLEAR;
		morePens[i / PENS % PENS][i % PENS] = (uint16_t) (i % MORE_COLORS);
	}
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x00000, PROGRAM - 1, program->data, NULL);
	const struct {
		uint32_t at, size;
		void* data;
	} ram[] = { { 0x40000, RAM, board.ram }, { 0x50000, OBJECTS, board.objects }, { 0x60000, MAP, board.maps[FRONT] }, { 0x70000, MAP, board.maps[REAR] },
		{ 0x80000, PALETTE_ROOM, board.palette } };
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arc68kMap(&bus, ram[i].at, ram[i].at + ram[i].size - 1, ram[i].data, ram[i].data);
		arcWatched[i] = (struct ArcWork) { ram[i].data, ram[i].data == board.palette ? PALETTE : ram[i].size, ram[i].at };
	}
	arcWork = arcWatched[0];
	if (hw.first) {
		moreLoad(more);
	}
	hw.ticks = hw.first ? TICKS_EVEN : TICKS_FRAME;
	decoSoundLoad(&(struct DecoSound) { .cpu = DECO_Z80, .hertz = SOUND_HERTZ, .program = player->data, .programTo = 0xEFFF, .ramFrom = 0xF000, .ramSize = 0x800, .places = places,
		.count = sizeof(places) / sizeof(places[0]), .opl = SOUND_HERTZ, .opl2 = true, .oplAsks = true, .oplGain = 1.0, .oki = { SOUND_HERTZ / 4 }, .okiGain = { 0.50 },
		.samples = { samples }, .latchNmi = true }, CRYSTAL);
	arcOutput.frameRate = (double) CRYSTAL / hw.ticks;
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.more);
	board.more.event = INT64_MAX;
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, IRQ);
		board.more.irq = 1;
	}
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) hw.ticks * i / LINES;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, to));
		if (hw.first) {
			moreTo(to);
		}
		decoSoundTo(to);
	}
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(hw.ticks, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	if (hw.first) {
		arcZ80Frame(&board.more, arcClockFrame(&board.moreClock, hw.ticks));
	}
}

static void mode(void) {        // The prototype's second screen lies the other way, so it is seen only by itself.
	enum { UPRIGHT = 3 };
	hw.second = hw.first && arcScreens == ARC_SCREENS_SECOND && !arcMameLike;
	arcOutput.width = hw.second ? SIDE : WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	if (hw.first) {
		arcOutput.rotate = hw.second ? 0 : UPRIGHT;
	}
}

const struct ArcBoard spbactnBoard = { "Tecmo's pinball boards of 1989 and 1991", load, unload, power, frame, mode };
