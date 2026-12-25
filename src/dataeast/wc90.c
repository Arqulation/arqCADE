/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/wc90.cpp (BSD-3-Clause). */

// Tecmo's board of 1989 with three Z80s: one has the inputs and three maps, the second one the sprites and the palette, the third a YM2608.

#include "wc90.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sets.h"
#include "../tiles.h"
#include "../ym2610.h"
#include "tecmospr.h"

enum {
	CLOCK = 24000000, HERTZ = 8000000, SOUND_HERTZ = 4000000, CHIP = 2, TICKS_FRAME = 405611, LINES = 256, WIDTH = 256, HEIGHT = 224, TOP = 16, SIDE = 256,
	RAM = 0x2000, MAP = 0x1000, SHARED = 0x400, OBJECTS = 0x800, PALETTE = 0x800, COLORS = PALETTE / 2, PENS = 16, GROUPS = 16, BANK = 0x800, BANKED = 0x10000,
	SOUND_RAM = 0x800, DRUMS = 0x2000,
};
#define DRUMS_CRC 0x23C9E0D8u
enum Port { P1, P2, SYSTEM, SWITCHES_1, SWITCHES_2, PORTS };
enum { MAIN, SUB, CPUS };
enum Layer { LETTERS, FRONT, REAR, LAYERS };  // (as their registers are ordered)

static struct {
	struct ArcZ80 cpu[CPUS], sound;
	struct ArcClock clock, soundClock;
	struct Ym2610 chip;
	uint8_t ram[RAM], maps[LAYERS][MAP], moreRam[2][MAP], shared[SHARED], subRam[MAP], objects[OBJECTS], thirdRam[OBJECTS], palette[PALETTE], soundRam[SOUND_RAM];
	uint8_t across[LAYERS][2], down[LAYERS][2];
	uint8_t bank[CPUS], latch, latched, late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program[CPUS];
	struct ArcTiles text, front, rear, sprites;
	struct Ym2610Rom samples;
	uint8_t* drums;
	bool track;                 // a tile's number has its bits in another order
	uint8_t lower;              // how much lower the sprites are
} hw;
static struct ArcZ80Bus bus[CPUS], soundBus;
static struct ArcStream fm, psg;
static uint16_t dots[SIDE * SIDE], spriteDots[SIDE * SIDE], pens[LAYERS][GROUPS][PENS], spritePens[4][GROUPS][PENS];
enum { OF_FRONT = 0x4000, OF_LETTERS = 0x8000, LEVEL_AT = 12 };  // in a dot

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

static struct ArcCell mapCell(unsigned column, unsigned row, enum Layer layer) {
	const uint8_t* const map = board.maps[layer];
	unsigned const at = row * 64 + column, look = map[at];
	unsigned const group = layer == LETTERS || hw.track ? look & 7 : (look & 3) + (look >> 1 & 4);
	return (struct ArcCell) { .tile = map[MAP / 2 + at] | group << 8, .pens = pens[layer][look >> 4] };
}
static struct ArcCell textCell(unsigned column, unsigned row) {
	return mapCell(column, row, LETTERS);
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(column, row, FRONT);
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(column, row, REAR);
}

// The last one is above the others, even where a map hides it.
static void spritesDraw(void) {
	struct ArcCanvas canvas = { .dots = spriteDots, .width = SIDE, .height = SIDE };
	arcCanvasStart(&canvas, ARC_CLEAR);
	for (const uint8_t* s = board.objects; s < board.objects + OBJECTS; s += 16) {
		if (s[0] & 4) {
			unsigned const level = s[0] >> 4 > 3 ? 3 : s[0] >> 4;
			int const x = s[8] | (s[9] & 3) << 8, y = ((s[6] + hw.lower) & 0xFF) - ((s[7] & 1) << 8);
			tecmoSpriteDraw(&canvas, &hw.sprites, &(struct TecmoSprite) { .tile = s[3] << 8 | s[2], .across = (uint8_t) (1u << (s[4] & 3)), .down = (uint8_t) (1u << (s[4] >> 2 & 3)),
				.flipX = s[0] & 1, .flipY = s[0] & 2, .x = x >= 0x300 ? x - 0x400 : x, .y = y, .pens = spritePens[level][s[4] >> 4] });
		}
	}
}

static uint16_t mixed(uint16_t dot, uint16_t sprite) {
	enum { COLOR = 0x3FF };
	static const uint16_t hides[4] = { 0, OF_LETTERS, OF_LETTERS | OF_FRONT, 0xFFFF };  // whose dots hide a sprite of each level
	unsigned const level = sprite >> LEVEL_AT & 3;
	return (sprite == ARC_CLEAR || level == 3 || dot & hides[level] ? dot : sprite) & COLOR;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[COLORS];
	static struct ArcCell (*const cells[LAYERS])(unsigned, unsigned) = { textCell, frontCell, rearCell };
	const struct ArcTiles* const tiles[LAYERS] = { &hw.text, &hw.front, &hw.rear };
	struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE, .right = SIDE, .top = TOP, .bottom = TOP + HEIGHT };
	for (int i = REAR; i >= LETTERS; i--) {
		arcMap(&canvas, tiles[i], 64, 32, board.across[i][0] | board.across[i][1] << 8, board.down[i][0] | board.down[i][1] << 8, false, false, cells[i]);
	}
	spritesDraw();
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const blue = board.palette[2 * i] & 15, two = board.palette[2 * i + 1];
		hues[i] = ((two >> 4u) << 16 | (two & 15u) << 8 | blue) * 17;
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = hues[mixed(dots[TOP * SIDE + i], spriteDots[TOP * SIDE + i])];
	}
}

// --- The sound ---

static void chipTo(int64_t clock) {
	ym2610To(&board.chip, &hw.samples, CHIP * clock, &fm, &psg);
}

static void askSet(void) {
	int64_t const next = ym2610Next(&board.chip);
	board.sound.irq = ym2610Irq(&board.chip);
	board.sound.event = next == INT64_MAX ? next : (next + CHIP - 1) / CHIP;
}

static void soundEvent(int64_t now) {
	chipTo(now);
	askSet();
}

static uint8_t soundRead(uint16_t a) {
	if (a >= 0xF800 && a < 0xF804) {
		int64_t const now = arcZ80Now();
		chipTo(now);
		return ym2608Read(&board.chip, a & 3, CHIP * now);
	}
	board.latched = a == 0xFC10 ? 0 : board.latched;
	return a == 0xFC10 ? board.latch : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	if (a >= 0xF800 && a < 0xF804) {
		int64_t const now = arcZ80Now();
		chipTo(now);
		ym2608Write(&board.chip, a & 3, data, CHIP * now);
		askSet();
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The two others' buses ---

static void bankSet(unsigned cpu, uint8_t data) {
	board.bank[cpu] = data >> 3;
	arcZ80Map(&bus[cpu], 0xF000, 0xF7FF, hw.program[cpu] + BANKED + BANK * board.bank[cpu], NULL);
}

static uint8_t mainRead(uint16_t a) {
	switch (a) {
	case 0xFC00: return (uint8_t) *hw.port[P1];
	case 0xFC02: return (uint8_t) *hw.port[P2];
	case 0xFC05: return (uint8_t) *hw.port[SYSTEM];
	case 0xFC06: return (uint8_t) *hw.port[SWITCHES_1];
	case 0xFC07: return (uint8_t) *hw.port[SWITCHES_2];
	default: return 0;
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	enum { MAPS_AT = 0xFC00, MAPS_END = 0xFC60, DOWN = 2, ACROSS = 6, LATCH = 0xFCC0, BANKS = 0xFCE0 };
	if (a >= MAPS_AT && a < MAPS_END) {
		unsigned const layer = (a - MAPS_AT) >> 5, at = a & 0x1E;
		if (at == DOWN || at == ACROSS) {
			(at == DOWN ? board.down : board.across)[layer][a & 1] = data;
		}
	} else if (a == LATCH) {
		soundTo(nowTicks());
		board.latch = data;
		board.sound.nmi = board.latched ? board.sound.nmi : 1, board.latched = 1;
	} else if (a == BANKS) {
		bankSet(MAIN, data);
	}
}

static uint8_t nothing(uint16_t a) {
	(void) a;
	return 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	if (a == 0xFC00) {
		bankSet(SUB, data);
	}
}

static void mainTaken(void) {
	board.cpu[MAIN].irq = 0;
}
static void subTaken(void) {
	board.cpu[SUB].irq = 0;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("chars"), *const front = arcMemory("tiles1_2"), *const rear = arcMemory("tiles3_4"), *const sprites = arcMemory("sprites");
	if (!text || !front || !rear || !sprites) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 1, 2, 3 } }, large = small;
	large.width = large.height = 16, large.step = 128 * 8;
	for (unsigned i = 0; i < 16; i++) {
		small.x[i % 8] = i % 8 * 4, small.y[i % 8] = i % 8 * 32;
		large.x[i] = i % 8 * 4 + i / 8 * 256, large.y[i] = i % 8 * 32 + i / 8 * 512;
	}
	small.count = (uint32_t) (text->size / 32);
	bool good = arcTilesLoad(&hw.text, text, &small);
	small.count = (uint32_t) (sprites->size / 32);
	good = good && arcTilesLoad(&hw.sprites, sprites, &small);
	large.count = (uint32_t) (front->size / 128);
	good = good && arcTilesLoad(&hw.front, front, &large);
	large.count = (uint32_t) (rear->size / 128);
	return good && arcTilesLoad(&hw.rear, rear, &large);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CLOCK;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = CLOCK;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= CLOCK, board.soundClock.rest %= CLOCK;
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Loaded(&board.cpu[i]);
		bankSet(i, (uint8_t) (board.bank[i] << 3));
	}
	arcZ80Loaded(&board.sound);
	board.chip.drums = 1;
	ym2610Loaded(&board.chip);
	board.latched &= 1;
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.rear);
	arcTilesFree(&hw.sprites);
	free(hw.drums);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const player = arcMemory("audiocpu"), *const samples = arcMemory("ymsnd");
	if (!program || program->size < 2 * BANKED || !sub || sub->size < 2 * BANKED || !player || player->size < 0xC000 || !samples || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	hw.program[MAIN] = program->data, hw.program[SUB] = sub->data;
	hw.drums = arcChipFile("ym2608", DRUMS_CRC, DRUMS);  // (without it, it plays no drums)
	hw.samples = (struct Ym2610Rom) { hw.drums, samples->data, hw.drums ? DRUMS : 0, (uint32_t) samples->size };
	hw.track = !strcmp(arcGame.set->machine, "wc90t"), hw.lower = strcmp(arcGame.set->machine, "pac90") ? 0 : 16;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	static const uint16_t first[LAYERS] = { [LETTERS] = 0x100 | OF_LETTERS, [FRONT] = 0x200 | OF_FRONT, [REAR] = 0x300 };
	for (unsigned i = 0; i < GROUPS * PENS; i++) {
		unsigned const group = i / PENS, pen = i % PENS;
		for (unsigned layer = 0; layer < LAYERS; layer++) {
			pens[layer][group][pen] = pen || layer == REAR ? (uint16_t) (first[layer] + i) : ARC_CLEAR;
		}
		for (unsigned level = 0; level < 4; level++) {
			spritePens[level][group][pen] = pen ? (uint16_t) (level << LEVEL_AT | i) : ARC_CLEAR;
		}
	}
	memset(bus, 0, sizeof(bus));
	const struct {
		uint8_t cpu;
		bool watched;
		uint16_t at;
		uint32_t size;
		uint8_t* data;
	} ram[] = { { MAIN, true, 0x8000, RAM, board.ram }, { MAIN, true, 0xA000, MAP, board.maps[FRONT] }, { MAIN, true, 0xC000, MAP, board.maps[REAR] },
		{ MAIN, true, 0xE000, MAP, board.maps[LETTERS] }, { MAIN, true, 0xF800, SHARED, board.shared }, { SUB, true, 0xD000, OBJECTS, board.objects },
		{ SUB, true, 0xE000, PALETTE, board.palette }, { MAIN, false, 0xB000, MAP, board.moreRam[0] }, { MAIN, false, 0xD000, MAP, board.moreRam[1] },
		{ SUB, false, 0xC000, MAP, board.subRam }, { SUB, false, 0xD800, OBJECTS, board.thirdRam }, { SUB, false, 0xF800, SHARED, board.shared } };
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arcZ80Map(&bus[ram[i].cpu], ram[i].at, (uint16_t) (ram[i].at + ram[i].size - 1), ram[i].data, ram[i].data);
		if (ram[i].watched) {
			arcWatched[i] = (struct ArcWork) { ram[i].data, ram[i].size, ram[i].at };
		}
	}
	arcWork = arcWatched[0];
	arcZ80Map(&bus[MAIN], 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus[SUB], 0x0000, 0xBFFF, sub->data, NULL);
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite, bus[MAIN].acknowledge = mainTaken;
	bus[SUB].readOther = nothing, bus[SUB].writeOther = subWrite, bus[SUB].acknowledge = subTaken;
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0xBFFF, player->data, NULL);
	arcZ80Map(&soundBus, 0xF000, 0xF7FF, board.soundRam, board.soundRam);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CLOCK / TICKS_FRAME, arcOutput.soundRate = (double) (CHIP * SOUND_HERTZ) / YM2610_PSG;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < CPUS; i++) {
		arcZ80Power(&board.cpu[i]);
		board.cpu[i].event = INT64_MAX;
		bankSet(i, 0);
	}
	arcZ80Power(&board.sound);
	board.sound.event = INT64_MAX;
	ym2608Power(&board.chip);
	arcStreamSet(&fm, (double) (CHIP * SOUND_HERTZ) / YM2610_FM, arcOutput.soundRate, 0.5);
	arcStreamSet(&psg, arcOutput.soundRate, arcOutput.soundRate, 0.75);
	board.late = arcMameLike;  // (MAME starts with the blank, but asks at the start of the next one)
}

static void soundFinish(void) {        // both sides of the FM go to one speaker
	static int32_t sums[2 * ARC_SOUND_MAX], single[2 * ARC_SOUND_MAX];
	chipTo(arcCycles(&board.soundClock, TICKS_FRAME));
	unsigned const n = psg.count - (psg.count != 0);
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	memset(single, 0, 2 * n * sizeof(single[0]));
	arcStreamMix(&fm, sums, n);
	for (unsigned i = 0; i < n; i++) {
		single[2 * i] = single[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	arcStreamMix(&psg, single, n);
	arcSoundFinish(single, n);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.cpu[MAIN].irq = board.cpu[SUB].irq = 1;
	}
	board.late = 0;
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) TICKS_FRAME * i / LINES;
		arcZ80Run(&board.cpu[MAIN], &bus[MAIN], arcCycles(&board.clock, to));
		arcZ80Run(&board.cpu[SUB], &bus[SUB], arcCycles(&board.clock, to));
		soundTo(to);
	}
	show();
	soundFinish();
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME), passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.cpu[MAIN], cycles);
	arcZ80Frame(&board.cpu[SUB], cycles);
	arcZ80Frame(&board.sound, passed);
	ym2610Frame(&board.chip, CHIP * passed);
	askSet();
}

static void mode(void) {
}

const struct ArcBoard wc90Board = { "Tecmo's board of 1989 with three Z80s", load, unload, power, frame, mode };
