/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/blueprnt.cpp (BSD-3-Clause). */

// Zilec's board of 1982, sold by Jaleco: a Z80, a map whose columns scroll by themselves, 64 sprites without a color code, and a second Z80 with two
// AY-3-8910s, through whose ports it gets the first one's commands and the switches.

#include "blueprnt.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 10000000, MAIN_HERTZ = 3500000, SOUND_HERTZ = 1250000,  // the first Z80 has a crystal of its own, of 7 MHz
	DOT = 2, TICKS_FRAME = 320 * 264 * DOT,
	BEATS = 240,                     // of the sound's interrupts a second. (They hang at the count of 32 lines; the round number is MAME's)
	WIDTH = 256, HEIGHT = 224, TOP = 16,
	WORK = 0x800, MAP = 0x400, LIST = 0x100, SOUND_RAM = 0x400, CODE = 0x8000, SOUND_CODE = 0x3000,
	MAP_PENS = 512, PENS = MAP_PENS + 8,
};
enum { VIDEO_UPRIGHT = 2, VIDEO_BANK = 4 };
enum Port { PLAYER1, PLAYER2, SWITCHES1, SWITCHES2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;        // the second's event: its next interrupt
	struct ArcClock clock, soundClock, psgClock[2], beat;
	struct Psg psg[2];
	int64_t beats;                   // of the sound's interrupts, in this frame
	uint8_t work[WORK], map[MAP], colors[MAP], scroll[LIST], sprites[LIST], soundRam[SOUND_RAM];
	uint8_t video, sent, told;       // what the first Z80 tells the second, and what it hears of the switches from it
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t always;                  // bits that the first Z80 reads as set beside the switches
	struct ArcTiles tiles, bodies;
	uint32_t colors[PENS];
	uint16_t pens[MAP_PENS / 4][4], body[8];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream tones[2];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The picture ---

// The map lies in the RAM by columns, the rightmost one first
static void mapDraw(struct ArcCanvas* c, bool front) {
	bool const turned = !(board.video & VIDEO_UPRIGHT);
	unsigned const bank = board.video & VIDEO_BANK ? 0x100 : 0;
	for (unsigned at = 0; at < MAP; at++) {
		unsigned const column = 31 - (at >> 5), row = at & 31, look = board.colors[at];
		if (look >> 7 != front) {
			continue;
		}
		// Bit 6 of a tile's color comes too late for it, and picks the bank of the one that the beam gets to next
		unsigned const before = board.colors[(turned ? at + 32 : at - 32) & (MAP - 1)];
		unsigned const scroll = board.scroll[((turned ? 32 : 30) - column) & 0xFF], down = (row * 8 - scroll) & 0xFF;
		unsigned const tile = board.map[at] | (before & 0x40 ? bank : 0);
		int const x = (int) (turned ? 31 - column : column) * 8;
		for (int y = turned ? 248 - (int) down : (int) down; y > -8 && y < 256 + 8; y += turned ? 256 : -256) {
			arcDraw(c, &hw.tiles, tile, hw.pens[look & 0x7F], turned, turned, x, y - TOP);
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = !(board.video & VIDEO_UPRIGHT);
	bool flipY = false;
	for (unsigned at = 0; at < LIST; at += 4) {
		const uint8_t* const s = board.sprites + at;
		int const x = turned ? 248 - s[3] : s[3], y = turned ? s[0] : 240 - s[0];
		arcDraw(c, &hw.bodies, s[1], hw.body, !(s[2] & 0x40) == turned, flipY != turned, x + 2, y - 1 - TOP);
		flipY = s[2] & 0x80;         // (this one is for the sprite that follows)
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&c, 0);
	mapDraw(&c, false);
	bodiesDraw(&c);
	mapDraw(&c, true);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Sound ---

static uint8_t firstIn(unsigned port) {
	return port ? board.sent : 0;
}

static uint8_t secondIn(unsigned port) {
	return (uint8_t) *hw.port[port ? SWITCHES2 : SWITCHES1];
}

// The second runs at half the clock of the first
static const struct PsgWiring wiring[2] = { { .steps = 4, .in = firstIn }, { .steps = 2, .in = secondIn } };

// The first chip's port A leads to the first Z80. What is written to it isn't seen there before the port has been set as an output, which the sound
// program does some milliseconds after it began: grasspin's first program asks it something before that, and mustn't take the port's silence for an answer.
static void toldSet(bool wasOut) {
	const uint8_t* const regs = board.psg[0].chip.regs;
	board.told = regs[7] & 0x40 ? regs[14] : wasOut ? 0xFF : board.told;
}

static void tonesTo(unsigned i, uint64_t ticks) {
	psgTo(&board.psg[i], &wiring[i], arcCycles(&board.psgClock[i], ticks), &tones[i]);
}

static uint8_t soundRead(uint16_t address) {
	return address == 0x6002 ? psgRead(&board.psg[0], &wiring[0]) : address == 0x8002 ? psgRead(&board.psg[1], &wiring[1]) : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	unsigned const i = address >> 15;
	if ((address & 0x7FFF & ~1u) != (i ? 0x0000u : 0x6000u)) {
		return;
	}
	if (address & 1) {
		tonesTo(i, arcTicks(&board.soundClock, arcZ80Now()));
		bool const wasOut = board.psg[0].chip.regs[7] & 0x40;
		psgWrite(&board.psg[i], &wiring[i], data);
		toldSet(wasOut);
	} else {
		psgAddress(&board.psg[i], data);
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void beatNext(void) {
	board.sound.event = arcCycles(&board.soundClock, arcTicks(&board.beat, board.beats + 1));
}

static void beatComes(int64_t now) {
	(void) now;
	board.sound.irq = 1, board.beats++;
	beatNext();
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The first Z80's bus ---

static uint8_t readOther(uint16_t address) {
	switch (address) {
	case 0xC000: return (uint8_t) *hw.port[PLAYER1];
	case 0xC001: return (uint8_t) *hw.port[PLAYER2];
	case 0xC003:
		soundTo(nowTicks());
		return board.told | hw.always;
	default: return 0;
	}
}

static void writeOther(uint16_t address, uint8_t data) {
	if (address == 0xD000) {
		soundTo(nowTicks());
		board.sent = data, board.sound.nmi |= 1;
	} else if (address == 0xE000) {
		board.video = data;
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const map = arcMemory("gfx1"), *const bodies = arcMemory("gfx2");
	if (!map || !bodies) {
		return false;
	}
	uint32_t const half = (uint32_t) map->size / 2, third = (uint32_t) bodies->size / 3;
	struct ArcLayout tile = { .width = 8, .height = 8, .planes = 2, .count = half / 8, .step = 64, .plane = { half * 8, 0 } };
	struct ArcLayout body = { .width = 8, .height = 16, .planes = 3, .count = third / 16, .step = 128, .plane = { third * 16, third * 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		tile.x[i] = body.x[i] = i & 7, tile.y[i] = body.y[i] = i * 8;
	}
	return tile.count && body.count && arcTilesLoad(&hw.tiles, map, &tile) && arcTilesLoad(&hw.bodies, bodies, &body);
}

// A dot of the map that is 1 or 2 has one of two colors of three bits, one that is 3 has both together, and a bit for all of it takes a quarter off
static void colorsSet(void) {
	for (unsigned i = 0; i < PENS; i++) {
		unsigned const c = i < MAP_PENS ? (i >> 5 & 8) | (i & 2 ? i >> 5 & 7 : 0) | (i & 1 ? i >> 2 & 7 : 0) : i - MAP_PENS;
		unsigned const full = c & 8 ? 0xBF : 0xFF;
		hw.colors[i] = (c & 1 ? full << 16 : 0) | (c & 4 ? full << 8 : 0) | (c & 2 ? full : 0);
		if (i < MAP_PENS) {
			hw.pens[i / 4][i % 4] = i % 4 ? (uint16_t) i : ARC_CLEAR;
		} else {
			hw.body[i % 8] = i % 8 ? (uint16_t) i : ARC_CLEAR;
		}
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.beat.hertz = BEATS;
	board.clock.base = board.soundClock.base = board.beat.base = HERTZ;
	board.psgClock[0].hertz = SOUND_HERTZ, board.psgClock[1].hertz = SOUND_HERTZ / 2;
	board.psgClock[0].base = board.psgClock[1].base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.beat.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		board.psgClock[i].rest %= board.psgClock[i].base;
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&tones[i]);
	}
	board.beats = board.beats < 0 ? -1 : 0, board.late &= 1;  // (one that was due in a frame's last cycle comes in the next)
	beatNext();
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DILSW1", "DILSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < CODE || !sound || sound->size < SOUND_CODE || !tilesLoad()) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.always = strcmp(arcGame.set->machine, "grasspin") ? 0 : 0x80;
	colorsSet();
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, CODE - 1, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.work, board.work);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.map, board.map);
	arcZ80Map(&bus, 0x9400, 0x97FF, board.map, board.map);
	arcZ80Map(&bus, 0xA000, 0xA0FF, board.scroll, board.scroll);
	arcZ80Map(&bus, 0xB000, 0xB0FF, board.sprites, board.sprites);
	arcZ80Map(&bus, 0xF000, 0xF3FF, board.colors, board.colors);
	arcZ80Map(&bus, 0xF400, 0xF7FF, board.colors, board.colors);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere;
	soundBus.acknowledge = soundTaken, soundBus.event = beatComes;
	for (uint16_t at = 0; at < 0x4000; at += 0x1000) {
		arcZ80Map(&soundBus, at, at + 0xFFF, sound->data + (at & 0x2000), NULL);
	}
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / wiring[0].steps;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.colors, MAP, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones[0]), arcStreamPart(&tones[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = INT64_MAX, board.cpu.vector = board.sound.vector = 0xFF;
	board.video = VIDEO_UPRIGHT;     // (as MAME has it; the latch's own state at power-on isn't known)
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&tones[i], arcOutput.soundRate, arcOutput.soundRate, 0.125);
	}
	beatNext();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	tonesTo(0, TICKS_FRAME), tonesTo(1, TICKS_FRAME);

	unsigned const n = tones[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tones[0], sums, n), arcStreamMix(&tones[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	psgFrame(&board.psg[0], arcClockFrame(&board.psgClock[0], TICKS_FRAME)), psgFrame(&board.psg[1], arcClockFrame(&board.psgClock[1], TICKS_FRAME));
	board.beats -= arcClockFrame(&board.beat, TICKS_FRAME);
	beatNext();
}

static void mode(void) {
}

const struct ArcBoard blueprntBoard = { "Zilec's board of 1982", load, unload, power, frame, mode };
