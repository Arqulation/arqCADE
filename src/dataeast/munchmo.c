/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/munchmo.cpp (BSD-3-Clause). */

// SNK's board of 1983 for mnchmobl: a Z80 with a map that scrolls sideways, 512 sprites of 32 by 32 dots and four columns of letters at the sides.
// A second Z80 plays two AY-3-8910.

#include "munchmo.h"

#include <stdio.h>
#include <string.h>

#include "../psg.h"
#include "../tiles.h"

enum {
	RATE = 57, TICKS = 15000000, HERTZ = TICKS / 4, SOUND_HERTZ = TICKS / 8,  // a second has RATE times as many ticks as its crystal: a frame, TICKS
	WIDTH = 320, HEIGHT = 240, HUES = 256, SLICES = 57, SPRITES = 0x200, PICTURES = 0x100, STATUS = 0x80, PSG_STEPS = 4,
	TILE_HUES = 64, SPRITE_HUES = 128, SPRITE_PENS = 8, GROUPS = 16, PARTS = 0x400,  // of the ROM that makes pictures out of 4 by 4 tiles
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock;
	struct Psg notes[2];
	uint8_t nmi, nmiOn, soundNmi, latch, pending;
	uint8_t bank;                        // of the colors
	uint8_t registers[4];
	uint8_t rest;                        // the sound's cycles that made no step of its chips yet when the frame began
	uint8_t late;
	uint8_t spare[4];
	uint8_t ram[0x400], across[0x400], tile[0x400], look[0x400], pictures[PICTURES], status[STATUS], soundRam[0x800];
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct ArcMemory* parts;
	struct ArcTiles letters, tiles, sprites[2];
	uint32_t hues[HUES];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t pens[HUES / 16][16], spritePens[GROUPS][SPRITE_PENS];
static uint16_t dots[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
static struct ArcStream streams[2];
static const struct PsgWiring wiring = { .steps = PSG_STEPS };

// --- The sound: its Z80 and the two chips run at the same rate ---

static int64_t stepOf(int64_t cycles) {      // the chips' steps up to then, from the frame's start
	return (cycles + board.rest) / PSG_CLOCKS;
}

static void soundTo(uint64_t ticks) {
	board.sound.irq = board.pending;
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void chipReset(unsigned n) {
	psgTo(&board.notes[n], &wiring, stepOf(arcZ80Now()), &streams[n]);
	int64_t const at = board.notes[n].at, rest = board.notes[n].rest;
	psgPower(&board.notes[n]);
	board.notes[n].at = at, board.notes[n].rest = rest;
}

static uint8_t soundRead(uint16_t a) {
	switch (a >> 13) {
	case 1:
		board.pending = 0, board.sound.irq = 0;
		return board.latch;
	case 4: case 5: chipReset(a >> 13 & 1); return 0;
	default: return 0;
	}
}

static void soundWrite(uint16_t a, uint8_t data) {
	unsigned const n = a >> 13 & 1;
	switch (a >> 12) {
	case 4: case 6:
		psgTo(&board.notes[n], &wiring, stepOf(arcZ80Now()), &streams[n]);
		psgWrite(&board.notes[n], &wiring, data);
		break;
	case 5: case 7: psgAddress(&board.notes[n], data); break;
	case 8: case 9: case 10: case 11: chipReset(n); break;
	case 12: case 13: board.soundNmi = 0; break;
	default: break;
	}
}

static void soundTaken(void) {
	board.pending = 0, board.sound.irq = 0;
}

// --- The game's Z80 ---

static uint8_t mainRead(uint16_t a) {
	switch (a) {
	case 0xBE02: return (uint8_t) *hw.port[DSW1];
	case 0xBE03: return (uint8_t) *hw.port[DSW2];
	case 0xBF01: return (uint8_t) *hw.port[SYSTEM];
	case 0xBF02: return (uint8_t) *hw.port[P1];
	case 0xBF03: return (uint8_t) *hw.port[P2];
	default: return a >= 0xBC00 && a < 0xBC00 + STATUS ? board.status[a & (STATUS - 1)] : 0;
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	enum { SWITCHES = 0xBE01, SWITCH_LINES = 0x70, BANK_0 = 0, BANK_1 = 1, NMI_ON = 6 };
	if (a >= 0xBC00 && a < 0xBC00 + STATUS) {
		board.status[a & (STATUS - 1)] = data;
	} else if (a == 0xBE00) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.latch = data, board.pending = 1;
	} else if ((a & ~SWITCH_LINES) == SWITCHES) {
		unsigned const on = data & 1;
		switch (a >> 4 & 7) {
		case BANK_0: board.bank = (uint8_t) ((board.bank & 2) | on); break;
		case BANK_1: board.bank = (uint8_t) ((board.bank & 1) | on << 1); break;
		case NMI_ON: board.nmiOn = (uint8_t) on; break;
		default: break;                              // (one would turn the picture round, but nothing of that is known)
		}
	} else if (a == 0xBF00) {
		board.nmi = 0;
	} else if (a >= 0xBF04 && a <= 0xBF07) {
		board.registers[a & 3] = data;
	}
}

static void mainTaken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell groundCell(unsigned column, unsigned row) {
	unsigned const picture = board.pictures[(column / 4) << 4 | (row / 4 & 15)];
	return (struct ArcCell) { .tile = hw.parts->data[(column & 3) + picture * 4 + (row & 3) * PARTS], .pens = pens[TILE_HUES / 16 + board.bank] };
}

static void spritesDraw(void) {
	enum { MIRROR = 0x7F, ON = 0x80 };
	int const scroll = board.registers[2], flags = board.registers[3], first = board.registers[0] & 0x3F;
	const struct ArcTiles* const tiles = &hw.sprites[flags >> 6 & 1];
	for (int i = first; i < first + 0x40; i++) {
		for (int j = 0; j < 8; j++) {
			int const n = j << 6 | (i & 0x3F), tile = board.tile[n], look = board.look[n];
			if (look & ON) {
				int const x = 2 * ((-32 - scroll - (board.across[n] >> 1 | (tile & 0x80))) & 0xFF) - 128 - 16 - (flags >> 7);
				arcDraw(&canvas, tiles, (uint32_t) (MIRROR - (tile & MIRROR)), spritePens[(board.bank * 4 + 3 - (look & 3)) & (GROUPS - 1)], false, false,
					x, j * 32 + (look >> 2 & 31));
			}
		}
	}
}

static void show(void) {
	enum { SIDES = 208 };
	unsigned const scroll = board.registers[2] * 2u + (board.registers[3] >> 7) + SIDES;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 64, 64, scroll & 511, 0, false, false, groundCell);
	spritesDraw();
	for (unsigned column = 0; column < 4; column++) {
		const uint8_t* const from = board.status + (~column & 1) * 32 + (column <= 1 ? 64 : 0);
		int const x = (int) (column & 1) * 8 + (column <= 1 ? WIDTH - 16 : 0);
		for (int row = 0; row < HEIGHT / 8; row++) {
			arcDraw(&canvas, &hw.letters, from[row], pens[0], false, false, x, row * 8);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.hues);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const letters = arcMemory("chars"), *const tiles = arcMemory("tiles"), *const sprites = arcMemory("sprites"), *const plain = arcMemory("monochrome_sprites");
	if (!letters || !tiles || !sprites || !plain) {
		return false;
	}
	uint32_t const half = (uint32_t) letters->size / 2 * 8;
	struct ArcLayout a = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { 0, 8, half, half + 8 } };
	struct ArcLayout b = { .width = 8, .height = 8, .planes = 4, .count = (uint32_t) tiles->size * 8 / 128, .step = 128, .plane = { 0, 4, 8, 12 } };
	struct ArcLayout c = { .width = 32, .height = 32, .planes = 3, .count = 128, .step = 256, .plane = { 0x4000 * 8, 0x2000 * 8, 0 } };
	for (unsigned i = 0; i < 32; i++) {
		c.x[i] = (i < 16 ? 0 : 0x8000) + (7 - i / 2 % 8), c.y[i] = i * 8;  // (each dot is two wide, as the map's)
		if (i < 8) {
			a.x[i] = 7 - i, a.y[i] = i * 16, b.x[i] = i / 2, b.y[i] = i * 16;
		}
	}
	struct ArcLayout d = c;
	d.plane[0] = d.plane[1] = d.plane[2] = 0;
	return arcTilesLoad(&hw.letters, letters, &a) && arcTilesLoad(&hw.tiles, tiles, &b) && arcTilesLoad(&hw.sprites[0], sprites, &c) && arcTilesLoad(&hw.sprites[1], plain, &d);
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.clock.base = board.soundClock.base = (uint64_t) TICKS * RATE;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.notes[i]);
		arcStreamLoaded(&streams[i]);
	}
	board.bank &= 3, board.rest %= PSG_CLOCKS;
}

static void unload(void) {
	struct ArcTiles* const all[] = { &hw.letters, &hw.tiles, &hw.sprites[0], &hw.sprites[1] };
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		arcTilesFree(all[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void colorsMake(const uint8_t* prom) {
	static const uint8_t weights[3] = { 0x21, 0x47, 0x97 }, blues[2] = { 0x52, 0xAD };
	for (unsigned i = 0; i < HUES; i++) {
		unsigned levels[3] = { 0, 0, 0 };
		for (unsigned bit = 0; bit < 3; bit++) {
			levels[0] += prom[i] >> bit & 1 ? weights[bit] : 0, levels[1] += prom[i] >> (3 + bit) & 1 ? weights[bit] : 0;
			levels[2] += bit < 2 && prom[i] >> (6 + bit) & 1 ? blues[bit] : 0;
		}
		hw.hues[i] = levels[0] << 16 | levels[1] << 8 | levels[2];
		pens[i / 16][i % 16] = (uint16_t) i;
		if (i >= SPRITE_HUES) {
			unsigned const n = i - SPRITE_HUES;
			spritePens[n / SPRITE_PENS][n % SPRITE_PENS] = n % SPRITE_PENS == SPRITE_PENS - 1 ? ARC_CLEAR : (uint16_t) i;
		}
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	const struct ArcMemory *const rom = arcMemory("maincpu"), *const soundRom = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.parts = arcMemory("tilelut");
	bool const whole = rom && rom->size >= 0x4000 && soundRom && soundRom->size >= 0x2000 && proms && proms->size >= HUES && hw.parts && hw.parts->size >= 4 * PARTS;
	if (!whole || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	colorsMake(proms->data);
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&bus, 0, 0x3FFF, rom->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x83FF, board.ram, board.ram);
	for (uint16_t twice = 0; twice < 2; twice++) {
		uint16_t const at = (uint16_t) (twice * 0x400);
		arcZ80Map(&bus, 0xA000 + at, 0xA3FF + at, board.across, board.across);
		arcZ80Map(&bus, 0xA800 + at, 0xABFF + at, board.tile, board.tile);
		arcZ80Map(&bus, 0xB000 + at, 0xB3FF + at, board.look, board.look);
		arcZ80Map(&bus, (uint16_t) (0xB800 + at / 4), (uint16_t) (0xB8FF + at / 4), board.pictures, board.pictures);
	}
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.acknowledge = mainTaken;
	arcZ80Map(&soundBus, 0, 0x1FFF, soundRom->data, NULL);
	for (unsigned at = 0xE000; at < 0x10000; at += 0x800) {
		arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + 0x7FF), board.soundRam, board.soundRam);
	}
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.acknowledge = soundTaken;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = RATE, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / PSG_STEPS;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0 };
	arcWatched[1] = (struct ArcWork) { board.across, sizeof(board.across), 0 };
	arcWatched[2] = (struct ArcWork) { board.tile, sizeof(board.tile), 0 };
	arcWatched[3] = (struct ArcWork) { board.look, sizeof(board.look), 0 };
	arcWatched[4] = (struct ArcWork) { board.pictures, sizeof(board.pictures), 0 };
	arcWatched[5] = (struct ArcWork) { board.status, sizeof(board.status), 0 };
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
		arcStreamSet(&streams[i], rate, rate, 0.5 / 2);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next, where both of the game's interrupts come at once, and the sound's too
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		board.cpu.nmi |= board.nmiOn && !board.nmi, board.nmi |= board.nmiOn;
		board.cpu.irq = 1;
		board.sound.nmi |= !board.soundNmi, board.soundNmi = 1;
	}
	board.late = 0;
	for (unsigned slice = 1; slice <= SLICES; slice++) {
		uint64_t const until = (uint64_t) TICKS * slice / SLICES;
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, until));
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
	board.rest = (uint8_t) ((passed + board.rest) % PSG_CLOCKS);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS));
	arcZ80Frame(&board.sound, passed);
}

static void mode(void) {
}

const struct ArcBoard munchmoBoard = { "SNK's mnchmobl board", load, unload, power, frame, mode };
