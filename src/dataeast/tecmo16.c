/* Copyright (c) Hau, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/tecmo16.cpp (BSD-3-Clause). */

// Tecmo's boards of 1992 to 1995 with a 68000: two maps of tiles of 16 x 16 dots, one of small ones for text, chained sprites that are seen two pictures
// late, a mixer that adds the light of two of them, and a Z80 with a YM2151 and an MSM6295.

#include "tecmo16.h"

#include <stdio.h>
#include <string.h>

#include "../tiles.h"
#include "decosound.h"
#include "tecmomix.h"
#include "tecmospr.h"

enum {
	CRYSTAL = 24000000, HERTZ = CRYSTAL / 2, LINES = 256, TICKS_FRAME = 405611, BLANK = CRYSTAL / 1000, WIDTH = 256, HEIGHT = 224, TOP = 16, SIDE = 256,
	RAM = 0x4000, TEXT = 0x1000, MAP = 0x1000, WORK = 0x6000, OBJECTS = 0x1000, PALETTE = 0x2000, COLORS = PALETTE / 2, PENS = 16, GROUPS = 32, IRQ = 5,
	STACK = 0x100,
};
enum Port { EXTRA, SWITCHES_2, SWITCHES_1, PLAYERS, PORTS };
enum Layer { REAR, FRONT, LETTERS, LAYERS };

struct Machine {
	const char* name;
	bool wide;                  // the maps are 64 tiles wide, not 32
	uint8_t tallAt;             // where a sprite has its height
	int8_t textFirst, textDown; // the text's place down before the program sets it, and how much lower it begins
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint8_t ram[RAM], work[WORK], stack[STACK];  // (the stack is the sound processor's)
	uint16_t text[TEXT / 2], maps[2][MAP], objects[OBJECTS / 2], buffered[OBJECTS / 2], palette[COLORS];  // a map's tiles, then their colors
	uint16_t across[LAYERS], down[LAYERS];
	uint8_t textMoved;          // the program has set the text's place
	uint8_t turned, late;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles text, tiles, sprites;
} hw;
static struct Arc68kBus bus;
static uint16_t layerDots[LAYERS][SIDE * SIDE], spriteDots[SIDE * SIDE];
static uint16_t pens[GROUPS][PENS];

static const struct Machine machines[] = {
	{ "base", false, 2, -16, 0 },
	{ "ginkun", true, 2, 0, 0 },
	{ "riot", true, 0, 0, 16 },
};

// --- The picture ---

static struct ArcCell mapCell(unsigned column, unsigned row, enum Layer layer) {
	unsigned const width = hw.machine->wide ? 64 : 32, at = row * width + column;
	const uint16_t* const map = board.maps[layer];
	return (struct ArcCell) { .tile = map[at] & 0x1FFF, .pens = pens[map[width * 32 + at] & (layer == FRONT ? 31 : 15)] };
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(column, row, REAR);
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(column, row, FRONT);
}
static struct ArcCell textCell(unsigned column, unsigned row) {
	uint16_t const tile = board.text[row * 64 + column];
	return (struct ArcCell) { .tile = tile & 0xFFF, .pens = pens[tile >> 12] };
}

static void mapsDraw(void) {
	static struct ArcCell (*const cells[LAYERS])(unsigned, unsigned) = { rearCell, frontCell, textCell };
	for (unsigned i = 0; i < LAYERS; i++) {
		struct ArcCanvas canvas = { .dots = layerDots[i], .width = SIDE, .height = SIDE };
		arcCanvasStart(&canvas, 0);
		canvas.right = SIDE, canvas.top = TOP, canvas.bottom = TOP + HEIGHT;
		int const down = i == LETTERS ? (board.textMoved ? board.down[i] - 16 : hw.machine->textFirst) + hw.machine->textDown : board.down[i];
		arcMap(&canvas, i == LETTERS ? &hw.text : &hw.tiles, i == LETTERS || hw.machine->wide ? 64 : 32, 32, board.across[i], (unsigned) down, false, false, cells[i]);
	}
}

static void spritesDraw(const uint16_t* s) {
	enum { SHOWN = 4, WORDS = 8, COUNT = 256 };
	struct ArcCanvas canvas = { .dots = spriteDots, .width = SIDE, .height = SIDE };
	arcCanvasStart(&canvas, 0);
	for (const uint16_t* const end = s + COUNT * WORDS; s < end; s += WORDS) {
		if (!(s[0] & SHOWN)) {
			continue;
		}
		unsigned const across = s[2] & 3, down = s[2] >> hw.machine->tallAt & 3;
		uint32_t const chain = ((1u << 2 * across) - 1) & 0x15, chainDown = ((1u << 2 * down) - 1) & 0x2A;
		int x = s[4] & 0x1FF, y = s[3] & 0x1FF;
		x -= x >= 256 ? 512 : 0, y -= y >= 256 ? 512 : 0;
		uint16_t own[PENS] = { ARC_CLEAR };
		for (unsigned i = 1; i < PENS; i++) {
			own[i] = (uint16_t) ((s[0] & 0x3F0) << 4 | (s[2] & 0xF0) | i);
		}
		tecmoSpriteDraw(&canvas, &hw.sprites, &(struct TecmoSprite) { .tile = s[1] & ~(chain | chainDown), .across = (uint8_t) (1u << across), .down = (uint8_t) (1u << down),
			.flipX = s[0] & 1, .flipY = s[0] & 2, .x = x, .y = y, .pens = own });
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static const struct TecmoMix mix = { .priorityAt = 10, .blendAt = 9, .colorAt = 4, .lowest = true, .rear = 0x300, .front = 0x200, .text = 0x100, .sprites = 0,
		.rearLit = 0x700, .frontLit = 0x600, .textLit = 0x500, .spritesLit = 0x400, .spritesThin = 0x800, .frontThin = 0x900, .floor = 0x300, .floorLit = 0x700 };
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint16_t const color = board.palette[i];
		hues[i] = ((color & 15u) << 16 | (color >> 4 & 15u) << 8 | (color >> 8 & 15u)) * 17;
	}
	mapsDraw();
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const at = TOP * SIDE + (board.turned ? WIDTH * HEIGHT - 1 - i : i);
		arcPicture[i] = tecmoMixDot(&mix, hues, layerDots[REAR][at], layerDots[FRONT][at], layerDots[LETTERS][at], spriteDots[at]);
	}
}

// --- The main processor's bus ---

static uint16_t readOther(uint32_t a, uint16_t mask) {
	(void) mask;
	switch (a & ~1u) {
	case 0x150020: return (uint16_t) *hw.port[EXTRA];
	case 0x150030: return (uint16_t) *hw.port[SWITCHES_2];
	case 0x150040: return (uint16_t) *hw.port[SWITCHES_1];
	case 0x150050: return (uint16_t) *hw.port[PLAYERS];
	default: return 0;
	}
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	switch (a & ~1u) {
	case 0x150000: board.turned = data & mask & 1; break;
	case 0x150010:
		if (mask & 0xFF) {
			decoSoundLatch(arcTicks(&board.clock, arc68kNow()), (uint8_t) data);
		}
		break;
	case 0x150020: arc68kIrq(&board.cpu, 0); break;
	case 0x160000: put(&board.across[LETTERS], data, mask); break;
	case 0x160006:
		put(&board.down[LETTERS], data, mask);
		board.textMoved = 1;
		break;
	case 0x16000C: put(&board.across[FRONT], data, mask); break;
	case 0x160012: put(&board.down[FRONT], data, mask); break;
	case 0x160018: put(&board.across[REAR], data, mask); break;
	case 0x16001E: put(&board.down[REAR], data, mask); break;
	default: break;
	}
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("fgtiles"), *const tiles = arcMemory("bgtiles"), *const sprites = arcMemory("sprites");
	if (!text || !tiles || !sprites) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 1, 2, 3 } }, large = small;
	large.width = large.height = 16, large.step = 128 * 8, large.count = (uint32_t) (tiles->size / 128);
	for (unsigned i = 0; i < 16; i++) {
		small.x[i % 8] = i % 8 * 4, small.y[i % 8] = i % 8 * 32;
		large.x[i] = i % 8 * 4 + i / 8 * 256, large.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	small.count = (uint32_t) (text->size / 32);
	bool const good = arcTilesLoad(&hw.text, text, &small) && arcTilesLoad(&hw.tiles, tiles, &large);
	small.count = (uint32_t) (sprites->size / 32);
	return good && arcTilesLoad(&hw.sprites, sprites, &small);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	clocksSet();
	board.clock.rest %= CRYSTAL;
	board.turned &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { PROGRAM = 0x80000, PLAYER = 0x10000 };
	static const char* const tags[PORTS] = { "EXTRA", "DSW2", "DSW1", "P1_P2" };
	static const struct DecoPlace places[] = { { 0xFC00, 0xFC00, DECO_OKI }, { 0xFC04, 0xFC05, DECO_OPM }, { 0xFC08, 0xFC08, DECO_LATCH } };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	if (!hw.machine || !program || program->size < PROGRAM || !player || player->size < PLAYER || !samples || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < GROUPS * PENS; i++) {
		pens[i / PENS][i % PENS] = i % PENS ? (uint16_t) i : ARC_CLEAR;
	}
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, PROGRAM - 1, program->data, NULL);
	uint32_t const map = hw.machine->wide ? 2 * MAP : MAP, work = 0x120000 + 2 * map;  // both halves of one
	const struct {
		uint32_t at, size;
		void* data;
	} ram[] = { { 0x100000, RAM, board.ram }, { 0x110000, TEXT, board.text }, { 0x120000, map, board.maps[FRONT] }, { 0x120000 + map, map, board.maps[REAR] },
		{ 0x130000, OBJECTS, board.objects }, { 0x140000, PALETTE, board.palette }, { work, hw.machine->wide ? 0x1000 : WORK, board.work } };
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arc68kMap(&bus, ram[i].at, ram[i].at + ram[i].size - 1, ram[i].data, ram[i].data);
		uint32_t const most = ram[i].data == board.maps[FRONT] || ram[i].data == board.maps[REAR] ? 2 * MAP : ram[i].data == board.work ? WORK : ram[i].size;
		arcWatched[i] = (struct ArcWork) { ram[i].data, most, ram[i].at };
	}
	arcWork = arcWatched[0];
	decoSoundLoad(&(struct DecoSound) { .cpu = DECO_Z80, .hertz = CRYSTAL / 6, .program = player->data, .programTo = 0xEFFF, .ramFrom = 0xF000, .ramSize = 0xC00, .places = places,
		.count = sizeof(places) / sizeof(places[0]), .opm = CRYSTAL / 6, .opmGain = 0.60, .opmAsks = true, .oki = { 1000000 }, .okiGain = { 0.40 }, .samples = { samples },
		.latchNmi = true, .stereo = true }, CRYSTAL);
	decoSoundShare(0xFF00, 0xFFFF, board.stack);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME starts with the blank, but asks at the start of the next one)
}

// From one blank's start to the next. As long as the blank lasts it asks again and again, unless the program says that this is enough.
static void frame(void) {
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, IRQ);
	}
	spritesDraw(board.buffered);
	memcpy(board.buffered, board.objects, sizeof(board.buffered));
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, BLANK));
	arc68kIrq(&board.cpu, 0);
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) TICKS_FRAME * i / LINES;
		if (to > BLANK) {
			arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, to));
		}
		decoSoundTo(to);
	}
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard tecmo16Board = { "Tecmo's boards of 1992 to 1995 with a 68000", load, unload, power, frame, mode };
