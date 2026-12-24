/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/lsasquad.cpp (BSD-3-Clause). */

// A board of Taito's of 1986: maps made of columns, each of which says which part of the RAM it shows and how far down, and sprites. A
// second Z80 has the sound, a YM2203 and a YM2149, and a 68705 guards all but a copy.

#include "lsasquad.h"
#include "cells.h"
#include "../psg.h"
#include "../taitoguard.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 6000000, SOUND_HERTZ = 3000000, GUARD_HERTZ = 3000000 / 4, SOUND_RATE = SOUND_HERTZ / YM2203_PSG, STEPS = YM2203_PSG / PSG_CLOCKS,
	RAM = 0x2000, VIDEO = 0x2000, COLUMNS = 0x400, SPRITES = 0x400, COLUMN = 64, MAP = 0x80, BANK = 0x2000, BANKS = 8, COLORS = 512, SPRITE_COLORS = 256,
	TILES = 0x1000, SPRITE_TILES = 0x400 * 4,
};
enum Port { DSWA, DSWB, DSWC, COINS, P1, P2, START, SERVICE, PORTS };
enum Kind { FIRST, COPY, SECOND };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, guardClock;
	struct TaitoGuard guard;
	struct Ym2203 opn;
	struct Psg psg;
	uint8_t ram[RAM], video[VIDEO], columns[COLUMNS], sprites[SPRITES], soundRam[0x800];
	uint8_t bank, turned, late;
	uint8_t toSound, fromSound, toFull, fromFull;  // the latches between the two Z80s, and whether each is still to be read
	uint8_t wants, asks;     // the second's NMI: it wants to be told of a byte; and there is one
	uint8_t spare[7];
} board;
static struct {
	enum Kind kind;
	const uint32_t* port[PORTS];
	const uint8_t* program;
	const struct ArcMemory *tiles, *sprites;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct TaitoGuardWiring wiring;
static struct PsgWiring second;
static struct ArcStream fm, psg, plain;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void guardTo(uint64_t ticks) {
	if (hw.kind != COPY) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

// --- The sound ---

static void soundAsk(void) {
	bool const now = board.wants && board.toFull;
	board.sound.nmi |= now && !board.asks;
	board.asks = now;
}

static uint8_t waiting(void) {
	return hw.kind == SECOND ? board.toFull ? 2 : 1 : (uint8_t) ((board.toFull ? 1 : 0) | (board.fromFull ? 2 : 0));
}

static void chipsTo(int64_t clock) {
	ym2203To(&board.opn, clock, &fm, &psg);
	psgTo(&board.psg, &second, clock / PSG_CLOCKS, &plain);
}

static void chipPins(void) {
	board.sound.irq = ym2203Irq(&board.opn);
	board.sound.event = ym2203Next(&board.opn);
}

static uint8_t soundRead(uint16_t at) {
	switch (at) {
	case 0xA000: case 0xA001: {
		chipsTo(arcZ80Now());
		uint8_t const data = ym2203Read(&board.opn, at & 1, arcZ80Now());
		chipPins();
		return data;
	}
	case 0xD000:
		board.toFull = 0;
		soundAsk();
		return board.toSound;
	case 0xD800: return waiting();
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xA000: case 0xA001:
		chipsTo(arcZ80Now());
		ym2203Write(&board.opn, at & 1, data, arcZ80Now());
		chipPins();
		break;
	case 0xC000:
		psgAddress(&board.psg, data);
		break;
	case 0xC001:
		chipsTo(arcZ80Now());
		psgWrite(&board.psg, &second, data);
		break;
	case 0xD000:
		board.fromSound = data, board.fromFull = hw.kind != SECOND;
		break;
	case 0xD400: case 0xD800:
		board.wants = at == 0xD800;
		soundAsk();
		break;
	default:
		break;
	}
}

static void soundEvent(int64_t now) {
	chipsTo(now);
	chipPins();
}

// --- The first Z80's bus ---

static void bankSet(void) {
	arcZ80Map(&bus, 0x8000, 0x9FFF, hw.program + 0x8000 + (size_t) board.bank * BANK, NULL);
}

static uint8_t coins(void) {
	if (hw.kind == COPY) {
		return (uint8_t) *hw.port[COINS];
	}
	guardTo(nowTicks());
	return (uint8_t) (*hw.port[COINS] | (board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 0 : 2) | (hw.kind == SECOND ? 0x10 : 0));
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0xE800: case 0xE801: case 0xE804: case 0xE805: case 0xE806: case 0xE807: return (uint8_t) *hw.port[at & 7];
	case 0xE802: return hw.kind == SECOND ? 0 : (uint8_t) *hw.port[DSWC];
	case 0xE803: return coins();
	case 0xEC00:
		if (hw.kind == SECOND) {
			return 0;
		}
		soundTo(nowTicks());
		board.fromFull = 0;
		return board.fromSound;
	case 0xEC01:
		soundTo(nowTicks());
		return hw.kind == SECOND ? 0 : waiting();
	case 0xEE00:
		guardTo(nowTicks());
		return hw.kind == COPY ? 0 : taitoGuardRead();
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xEA00:
		board.bank = data & 7, board.turned = data >> 4 & 1;
		bankSet();
		break;
	case 0xEC00:
		soundTo(nowTicks());
		board.toSound = data, board.toFull = 1;
		soundAsk();
		break;
	case 0xEE00:
		if (hw.kind != COPY) {
			guardTo(nowTicks());
			taitoGuardWrite(data);
		}
		break;
	default:
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

enum Which { ALL, BEHIND, BEFORE };   // of a column's tiles: those of the color that is in front of the sprites, or the others
enum { FRONT_COLOR = 0xD };

static void column(unsigned from, int across, int down, enum Which which) {
	int const x = (board.turned ? 248 - across : across) & 0xFF;
	for (unsigned row = 0; row < 32; row++) {
		const uint8_t* const t = board.video + ((from * COLUMN + 2 * row) & (VIDEO - 1));
		unsigned const color = t[1] >> 4, tile = t[0] | (t[1] & 15u) << 8;
		int const at = (int) (8 * row) + down, y = (board.turned ? 248 - at : at) & 0xFF;
		if (which != ALL && (which == BEFORE) != (color == FRONT_COLOR)) {
			continue;
		}
		cellsDraw(hw.tiles, tile, color << 4, board.turned, board.turned, x, y);
		if (x > 248) {
			cellsDraw(hw.tiles, tile, color << 4, board.turned, board.turned, x - 256, y);
		}
	}
}

static void map(unsigned n) {
	const uint8_t* const list = board.columns + n * MAP;
	for (unsigned i = 0; i < MAP / 4; i++) {
		column(list[4 * i + 1], (int) (8 * i) + list[3], -list[0], ALL);  // (the first says where they all are)
	}
}

// The other game's columns are in groups, each with its own number: the first of most says how far across the others are
static void groups(enum Which which) {
	const uint8_t* const list = board.columns;
	int before = -1;
	for (unsigned i = 0; i < COLUMNS;) {
		int const group = list[i + 2];
		if (group & 1) {
			before = group, i += 4;
			continue;
		}
		int across = 0;
		for (unsigned const first = i; i < COLUMNS && list[i + 2] == group; i += 4) {
			const uint8_t* const c = list + i;
			if (!(c[0] | c[1] | c[2] | c[3])) {
				continue;
			}
			bool const together = before != 1;
			across = together && i == first ? c[3] : across;
			column(c[1], c[3] + (together && i != first ? across : 0), -c[0], which);
		}
		before = i < COLUMNS ? group : before;
	}
}

static void sprites(void) {
	for (int at = (hw.kind == SECOND ? SPRITES : SPRITES / 2) - 4; at >= 0; at -= 4) {
		const uint8_t* const s = board.sprites + at;
		unsigned const tile = (s[2] | (s[1] & 0x30u) << 4) * 4, color = SPRITE_COLORS + ((s[1] & 15u) << 4);
		unsigned const flipX = (s[1] >> 6 & 1) ^ board.turned, flipY = (s[1] >> 7) ^ board.turned;
		int const x = board.turned ? 240 - s[3] : s[3], y = board.turned ? s[0] : 240 - s[0];
		for (unsigned i = 0; i < 4; i++) {
			int const cellX = x + (int) (8 * ((i & 1) ^ flipX)), cellY = y + (int) (8 * ((i >> 1) ^ flipY));
			cellsDraw(hw.sprites, tile + i, color, flipX, flipY, cellX, cellY);
			cellsDraw(hw.sprites, tile + i, color, flipX, flipY, cellX - 256, cellY);
		}
	}
}

static void show(void) {
	cellsStart(COLORS - 1);
	if (hw.kind == SECOND) {
		groups(BEHIND);
		sprites();
		groups(BEFORE);
	} else {
		map(0);
		map(1);
		sprites();
		map(2);
	}
	cellsShow(hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.guardClock.hertz = GUARD_HERTZ;
	board.clock.base = board.soundClock.base = board.guardClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	taitoGuardLoaded();
	ym2203Loaded(&board.opn);
	psgLoaded(&board.psg);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&plain);
	board.bank &= 7, board.turned &= 1, board.late &= 1, board.toFull &= 1, board.fromFull &= 1, board.wants &= 1, board.asks &= 1;
	bankSet();
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSWA", "DSWB", "DSWC", "MCU", "P1", "P2", "START", "SERVICE" };
	const struct ArcSet* const set = arcGame.set;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("bmcu:mcu"), *const proms = arcMemory("proms");
	struct ArcMemory *const tiles = arcMemory("gfx1"), *const objects = arcMemory("gfx2");
	memset(&hw, 0, sizeof(hw));
	hw.kind = !strcmp(set->machine, "storming") ? COPY : !strcmp(set->machine, "daikaiju") ? SECOND : FIRST;
	if (!program || program->size < 0x8000 + BANKS * BANK || !sound || sound->size < 0x10000 || !tiles || tiles->size < TILES * 32 || !objects
			|| objects->size < SPRITE_TILES * 32 || !proms || proms->size < 3 * COLORS || (hw.kind != COPY && (!guard || guard->size < 0x800))
			|| (hw.kind == FIRST && strcmp(set->machine, "lsasquad") != 0)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(i == COINS && hw.kind == COPY ? "COINS" : tags[i]);
	}
	if (!cellsReady(tiles) || !cellsReady(objects)) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	hw.tiles = tiles, hw.sprites = objects, hw.program = program->data;
	cellsColors(hw.colors, proms->data, COLORS);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xA000, 0xBFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.video, board.video);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.columns, board.columns);
	arcZ80Map(&bus, 0xE400, hw.kind == SECOND ? 0xE7FF : 0xE5FF, board.sprites, board.sprites);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE000, 0xEFFF, sound->data + 0xE000, NULL);
	wiring = (struct TaitoGuardWiring) { .program = hw.kind == COPY ? NULL : guard->data };
	taitoGuardWire(&board.guard, &wiring);
	second = (struct PsgWiring) { .yamaha = hw.kind != COPY, .steps = STEPS };

	arcOutput.width = CELLS_WIDTH, arcOutput.height = CELLS_HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xA000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.columns, sizeof(board.columns), 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0xE400 };
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&plain);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.vector = board.sound.vector = 0xFF;
	ym2203Power(&board.opn);
	psgPower(&board.psg);
	arcStreamSet(&fm, (double) SOUND_HERTZ / YM2203_FM, SOUND_RATE, 0.63);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, 0.12);
	arcStreamSet(&plain, SOUND_RATE, SOUND_RATE, 0.12 / 2);  // (a channel's most is all of it here, and half on MAME)
	if (hw.kind != COPY) {
		taitoGuardPower();
	}
	chipPins();
	bankSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	guardTo(TICKS_FRAME);
	soundTo(TICKS_FRAME);
	chipsTo(arcCycles(&board.soundClock, TICKS_FRAME));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcStreamMix(&plain, sums, n);
	arcSoundFinish(sums, n);
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME), guard = arcClockFrame(&board.guardClock, TICKS_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, passed);
	ym2203Frame(&board.opn, passed);
	psgFrame(&board.psg, passed / PSG_CLOCKS);
	board.guard.cpu.clock -= hw.kind != COPY ? guard : 0;
}

static void mode(void) {
}

const struct ArcBoard lsasquadBoard = { "Taito's board of 1986 with maps in columns", load, unload, power, frame, mode };
