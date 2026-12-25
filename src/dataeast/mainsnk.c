/* Copyright (c) David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/mainsnk.cpp (BSD-3-Clause). */

// SNK's board of 1984 with a single Z80 for the game: a map that stays where it is, 25 sprites of 16 by 16 dots, letters over them, and a second
// Z80 that plays two AY-3-8910.

#include "mainsnk.h"

#include <stdio.h>
#include <string.h>

#include "../psg.h"
#include "../tiles.h"
#include "../slices.h"

enum {
	RATE = 60, BASE = 48000000, TICKS = BASE / RATE, HERTZ = 3360000, SOUND_HERTZ = 4000000, PSG_CYCLES = 16, PSG_STEPS = 5, BEATS_HERTZ = 244,
	WIDTH = 288, TOP = 8, HIGH = 216, LINES = HIGH + 2 * TOP, SLICES = 60, HUES = 0x400, TILE_HUES = 0x100, SPRITES = 25, SPRITE_PENS = 8,
	GROUND = 0xD800, OBJECTS = 0xE800, LETTERS = 0xF000, RAM = 0x10000 - GROUND,
};
enum Port { IN0, IN1, IN2, IN3, DSW1, DSW2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, beatClock;
	struct Psg notes[2];
	int64_t beats;                       // of the counter that wakes the sound's Z80, in this frame
	uint16_t bank;                       // where the map's tiles are
	uint8_t latch, pending, hue, flip;
	uint8_t rest;                        // the sound's cycles that made no step of its chips yet when the frame began
	uint8_t late;
	uint8_t ram[RAM], soundRam[0x800];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t pendingBit;                  // which of the first port's says that the sound hasn't taken its command yet
	struct ArcTiles tiles, sprites;
	uint32_t hues[HUES];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t clearPens[8][16], solidPens[8][16], spritePens[16][SPRITE_PENS];
static uint16_t dots[WIDTH * LINES];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = LINES };
static struct ArcStream streams[2];
static const struct PsgWiring wiring = { .steps = PSG_STEPS };

// --- The sound ---

static int64_t stepOf(int64_t cycles) {      // the chips' steps up to then, from the frame's start
	return (cycles + board.rest) / PSG_CYCLES;
}

static int64_t beatCycle(int64_t n) {        // when that beat of the counter comes
	return arcCycles(&board.soundClock, arcTicks(&board.beatClock, n)) + 1;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundEvent(int64_t now) {
	board.beats++;
	board.sound.irq = 1;
	int64_t const next = beatCycle(board.beats + 1);
	board.sound.event = next > now ? next : now + 1;
}

static uint8_t soundRead(uint16_t a) {
	enum { LATCH = 0xA000, TAKEN = 0xC000 };
	if (a == TAKEN) {
		board.pending = 0;
		return 0xFF;
	}
	return a == LATCH ? board.latch : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	unsigned const n = a >> 3 & 1;
	switch (a) {
	case 0xE000: case 0xE008: psgAddress(&board.notes[n], data); break;
	case 0xE001: case 0xE009:
		psgTo(&board.notes[n], &wiring, stepOf(arcZ80Now()), &streams[n]);
		psgWrite(&board.notes[n], &wiring, data);
		break;
	default: break;
	}
}

static uint8_t soundIn(uint16_t port) {
	if (!(port & 0xFF)) {
		board.sound.irq = 0;
		return 0xFF;
	}
	return 0;
}

// --- The game's Z80 ---

static uint8_t mainRead(uint16_t a) {
	if (a < 0xC000 || a > 0xC500 || a & 0xFF) {
		return 0;
	}
	unsigned const n = a >> 8 & 7;
	uint8_t const data = (uint8_t) *hw.port[n];
	if (n == IN0 && hw.pendingBit) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		return (uint8_t) ((data & ~hw.pendingBit) | (board.pending ? hw.pendingBit : 0));
	}
	return data;
}

static void mainWrite(uint16_t a, uint8_t data) {
	enum { LOOK = 0xC600, LATCH = 0xC700, MANY = 0x800 };
	if (a == LOOK) {
		unsigned const middle = data >> 4 & 3;
		board.flip = data >> 7, board.hue = data & 7;
		board.bank = (uint16_t) ((hw.tiles.count >= MANY ? (data >> 6 & 1) | middle << 1 : middle) << 8);
	} else if (a == LATCH) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.sound.nmi |= !board.pending;
		board.latch = data, board.pending = 1;
	}
}

static void mainTaken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell groundCell(unsigned column, unsigned row) {
	return (struct ArcCell) { .tile = (uint32_t) board.bank + board.ram[column * 32 + row], .pens = solidPens[board.hue] };
}

// Its columns 2 to 33 are in one half of the letters' memory. The two on either side are in the other half, and hide all under them.
static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const c = column - 2;
	bool const aside = c & 0x20;
	unsigned const code = board.ram[LETTERS - GROUND + (aside ? 0x400 : 0) + (c & 31) * 32 + row];
	return (struct ArcCell) { .tile = code, .pens = aside ? solidPens[board.hue] : clearPens[board.hue] };
}

static void show(void) {
	enum { ASIDE = 16, SIZE = 16, TALL = 28 * 8 };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 256 - ASIDE, 256 - TOP, board.flip, board.flip, groundCell);
	for (unsigned i = 0; i < SPRITES; i++) {
		const uint8_t* const o = board.ram + OBJECTS - GROUND + 4 * i;
		int x = WIDTH - SIZE - o[2], y = (o[0] > 240 ? o[0] - 256 : o[0]) + TOP;
		if (board.flip) {
			x = WIDTH - SIZE - x, y = LINES - SIZE - y;
		}
		arcDraw(&canvas, &hw.sprites, o[1] | (o[3] & 0x30u) << 4, spritePens[o[3] & 15], board.flip, board.flip, x, y);
	}
	arcMap(&canvas, &hw.tiles, 36, 28, 0, TALL - TOP, board.flip, board.flip, letterCell);
	arcCanvasShow(&canvas, 0, TOP, hw.hues);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites");
	if (!tiles || !sprites) {
		return false;
	}
	uint32_t const third = (uint32_t) (sprites->size / 3) * 8;
	struct ArcLayout a = { .width = 8, .height = 8, .planes = 4, .count = (uint32_t) (tiles->size / 32), .step = 256, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout b = { .width = 16, .height = 16, .planes = 3, .count = third / 256, .step = 256, .plane = { 2 * third, third, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		b.x[i] = i ^ 7, b.y[i] = i * 16;
		if (i < 8) {
			a.x[i] = (i ^ 1) * 4, a.y[i] = i * 32;
		}
	}
	return arcTilesLoad(&hw.tiles, tiles, &a) && arcTilesLoad(&hw.sprites, sprites, &b);
}

static void colorsMake(const uint8_t* prom) {
	static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	for (unsigned i = 0; i < HUES; i++) {  // each color's four bits come from three chips
		unsigned const a = prom[i], b = prom[i + HUES], c = prom[i + 2 * HUES];
		unsigned const bits[3] = { (c >> 3 & 1) | (a & 0x0E), (c >> 2 & 1) | (b >> 1 & 6) | (a & 1) << 3, (c & 3) | (b & 3) << 2 };
		uint32_t rgb = 0;
		for (unsigned gun = 0; gun < 3; gun++) {
			unsigned level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += bits[gun] >> bit & 1 ? weights[bit] : 0;
			}
			rgb = rgb << 8 | level;
		}
		hw.hues[i] = rgb;
	}
	for (unsigned i = 0; i < 128; i++) {
		solidPens[i / 16][i % 16] = (uint16_t) (TILE_HUES + i), clearPens[i / 16][i % 16] = i % 16 == 15 ? ARC_CLEAR : (uint16_t) (TILE_HUES + i);
		spritePens[i / SPRITE_PENS][i % SPRITE_PENS] = i % SPRITE_PENS == SPRITE_PENS - 1 ? ARC_CLEAR : (uint16_t) i;
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.beatClock.hertz = BEATS_HERTZ;
	board.clock.base = board.soundClock.base = board.beatClock.base = BASE;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= BASE, board.soundClock.rest %= BASE, board.beatClock.rest %= BASE;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.notes[i]);
		arcStreamLoaded(&streams[i]);
	}
	board.hue &= 7, board.flip = board.flip != 0, board.rest %= PSG_CYCLES;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW1", "DSW2" };
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const soundRom = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!rom || rom->size < 0xC000 || !soundRom || soundRom->size < 0x8000 || !proms || proms->size < 3 * HUES || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	struct ArcPortLine line;
	hw.pendingBit = arcPortLines("IN0", &line, 1) ? (uint8_t) line.mask : 0;
	colorsMake(proms->data);
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&bus, 0, 0xBFFF, rom->data, NULL);
	arcZ80Map(&bus, GROUND, 0xF7FF, board.ram, board.ram);
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = mainTaken;
	arcZ80Map(&soundBus, 0, 0x7FFF, soundRom->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.event = soundEvent;
	arcOutput.width = WIDTH, arcOutput.height = HIGH, arcOutput.frameRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CYCLES / PSG_STEPS;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, 0x1000, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + OBJECTS - GROUND, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + LETTERS - GROUND, 0x800, 0 };
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.notes[i]);
		arcStreamSet(&streams[i], rate, rate, 0.35 / 2);
	}
	board.sound.event = beatCycle(1);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	for (unsigned slice = 1; slice <= SLICES; slice++) {
		uint64_t const until = (uint64_t) TICKS * slice / SLICES;
		arcZ80Run(&board.cpu, &bus, cyclesBefore(&board.clock, until, RATE));
		soundTo(until);
	}
	show();
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS), steps = stepOf(passed);
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.notes[i], &wiring, steps, &streams[i]);
	}
	unsigned const n = (streams[0].count < streams[1].count ? streams[0].count : streams[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	arcStreamMix(&streams[1], sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.notes[0], steps);
	psgFrame(&board.notes[1], steps);
	board.rest = (uint8_t) ((passed + board.rest) % PSG_CYCLES);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS));
	arcZ80Frame(&board.sound, passed);
	board.beats -= arcClockFrame(&board.beatClock, TICKS);
	board.sound.event = beatCycle(board.beats + 1);
}

static void mode(void) {
}

const struct ArcBoard mainsnkBoard = { "SNK's mainsnk board", load, unload, power, frame, mode };
