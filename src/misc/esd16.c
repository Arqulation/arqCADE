/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/esd16.cpp (BSD-3-Clause). */

// ESD's boards of 1998 to 2002: a 68000, two maps with tiles of 8 or 16 dots in 256 colors, a copy of Data East's sprite chip, and a Z80 with a YM3812 and
// an MSM6295. Another maker's has a PIC in the Z80's place, whose program nobody has read: it is silent.

#include "esd16.h"
#include "../dataeast/deco52.h"
#include "../eeprom.h"
#include "../oki6295.h"
#include "../ym3812.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1600000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 16000000, SILENT_RATE = 48000,
	STROKES = 32,                                  // the Z80's NMIs in a frame
	WIDTH = 320, HEIGHT = 240, TOP = 8, RAM = 0x14000, MORE_RAM = 0x120000, MAPS = 2, MAP = 0x4000, OBJECTS = 0x800, COLORS = 0x800, SOUND_RAM = 0x800,
	BANK = 0x4000, ANSWER = 800,                   // cycles that the 68000 waits after a command to the Z80, 50 us
};
enum Port { PLAYERS, SYSTEM, SWITCHES, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, okiClock;
	struct Ym3812 opl;
	struct Oki6295 oki;
	uint16_t ram[RAM / 2], shades[COLORS], objects[OBJECTS / 2], maps[MAPS][MAP / 2];
	uint16_t regs[8];                              // the maps' places, a place in the second for the platforms, and the sizes of their tiles
	uint8_t soundRam[SOUND_RAM];
	uint8_t latch, waiting;                        // for the Z80
	uint8_t bank, strokes;                         // NMIs so far in this frame
	uint8_t colors[MAPS];
	uint8_t turned, odd, late;
	uint8_t spare[7];
} board;
static struct Eeprom eeprom;
static const struct Machine {
	const char* name;
	uint32_t ram, shades, objects, maps, regs, io, platform;
	uint32_t soundHertz;                           // 0: silent
	bool eeprom;                                   // in the place of the switches
	bool later;                                    // more colors for the maps, fewer for the objects
	int8_t right;                                  // where its objects are
	int16_t down;
} machines[] = {
	{ "esd16", 0x100000, 0x200000, 0x300000, 0x400000, 0x500000, 0x600000, 0, 4000000, false, false, 0, 0 },
	{ "fantstry", 0x100000, 0x200000, 0x300000, 0x400000, 0x500000, 0x600000, 0, 0, false, false, 0, 0 },
	{ "fantstrya", 0x900000, 0x200000, 0x300000, 0x400000, 0x500000, 0x600000, 0, 0, false, false, 0, 0 },
	{ "jumppop", 0x1A0000, 0x140000, 0x160000, 0x300000, 0x380000, 0x180000, 0, 3500000, false, true, 0, 0 },
	{ "hedpanio", 0x100000, 0x800000, 0x900000, 0xA00000, 0xB00000, 0xC00000, 0xD00008, 4000000, true, false, 0, 0 },
	{ "hedpanic", 0x100000, 0x800000, 0x900000, 0xA00000, 0xB00000, 0xC00000, 0xD00008, 4000000, true, false, -0x18, -0x100 },
	{ "mchampdx", 0x200000, 0x400000, 0x600000, 0x300000, 0x700000, 0x500000, 0xD00008, 4000000, true, false, -0x18, -0x100 },
	{ "tangtang", 0x700000, 0x100000, 0x200000, 0x300000, 0x400000, 0x500000, 0x600008, 4000000, true, false, -0x18, -0x100 },
};
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const struct ArcMemory* tiles;
	struct ArcTiles things;
	struct Oki6295Rom samples;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() / (BASE_HERTZ / 1000000));
}

// --- The sound ---

static void strokeNext(void) {                     // (a frame's first is at its start)
	board.sound.event = arcCycleFrom(&board.soundClock, (uint64_t) board.strokes * (TICKS_FRAME / STROKES));
}

static void soundEvent(int64_t clock) {
	(void) clock;
	board.sound.nmi = 1;
	board.strokes++;
	strokeNext();
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->soundHertz) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
	}
}

static void saidTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.samples, arcCycles(&board.okiClock, ticks), &said);
}

static void bankSet(void) {
	const struct ArcMemory* const rom = arcMemory("audiocpu");
	if (rom) {
		arcZ80Map(&soundBus, 0x8000, 0xBFFF, rom->data + board.bank * BANK % rom->size, NULL);
	}
}

static uint8_t soundRead(uint16_t at) {
	return at >= 0xF800 ? board.soundRam[at - 0xF800] : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0xF800) {
		board.soundRam[at - 0xF800] = data;
	}
}

static uint8_t soundIn(uint16_t port) {
	if ((port & 0xFF) == 2) {
		saidTo(arcTicks(&board.soundClock, arcZ80Now()));
		return oki6295Read(&board.oki);
	} else if ((port & 0xFF) == 3) {
		board.waiting = 0, board.sound.irq = 0;
		return board.latch;
	}
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0: case 1:
		ym3812To(&board.opl, arcZ80Now(), &fm);
		ym3812Write(&board.opl, port & 1, data);
		break;
	case 2:
		saidTo(arcTicks(&board.soundClock, arcZ80Now()));
		oki6295Write(&board.oki, &hw.samples, data);
		break;
	case 5:
		board.bank = data & 15;
		bankSet();
		break;
	default: break;
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	switch ((at & 0xFFFFFE) - hw.machine->io) {
	case 2: return (uint16_t) *hw.port[PLAYERS];
	case 4: return (uint16_t) *hw.port[SYSTEM];
	case 6: return hw.machine->eeprom ? (eepromOut(&eeprom, microseconds()) ? 0x8000 : 0) : (uint16_t) *hw.port[SWITCHES];
	default: return 0;
	}
}

static void eepromWrite(uint8_t data) {
	eepromSet(&eeprom, data & 1, data & 2, data & 4, microseconds());
}

static void ioWrite(unsigned at, uint16_t data, uint16_t mask) {
	if (at == 8) {
		board.colors[0] = hw.machine->later ? 2 : data & 1, board.colors[1] = hw.machine->later;
		board.turned = data >> 7 & 1;
	} else if (at == 12 && mask & 0xFF && hw.machine->soundHertz) {
		soundTo(now());
		board.latch = (uint8_t) data;
		board.waiting = 1, board.sound.irq = 1;
		arc68kWait(ANSWER);
	} else if (at == 14 && hw.machine->eeprom) {
		if (mask >> 8) {
			eepromWrite((uint8_t) (data >> 8));
		}
		if (mask & 0xFF) {
			eepromWrite((uint8_t) data);
		}
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	at &= 0xFFFFFE;
	uint16_t* const to = at - m->objects < 2 * OBJECTS ? &board.objects[(at & (OBJECTS - 1)) / 2] : at - m->regs < 16 ? &board.regs[(at & 14) / 2] : NULL;
	if (to) {
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else if (at - m->io < 16) {
		ioWrite(at - m->io, data, mask);
	} else if (m->platform && at == m->platform) { // (a line of the map in this board's sense has 64 tiles)
		board.maps[1][(board.regs[4] + 0x40u * board.regs[5]) % (MAP / 2)] = data;
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// A line of a map, whose tiles are bytes in the ROM as they are: 128 by 64 of 8 dots, or 64 by 64 of 16, which are four of the others
static void mapLine(unsigned n, unsigned y, uint16_t* out) {
	bool const large = board.regs[7] >> n & 1;
	unsigned const across = board.regs[2 * n] + (n != board.turned ? 0x60 : 0x5E), down = (y + board.regs[2 * n + 1]) & (large ? 1023 : 511);
	uint32_t const count = hw.tiles->size / (large ? 256 : 64);
	for (unsigned x = 0; x < WIDTH;) {
		unsigned at = (across + x) & 1023;
		unsigned const code = board.maps[n][large ? down / 16 * 64 + at / 16 : down / 8 * 128 + at / 8] % count;
		const uint8_t* const line = hw.tiles->data + (large ? code * 256 + (down & 8) * 16 + (at & 8) * 8 : code * 64) + (down & 7) * 8;
		for (at &= 7; at < 8 && x < WIDTH; at++, x++) {
			out[x] = (uint16_t) (board.colors[n] * 256 + line[at]);
		}
	}
}

static void show(void) {
	static uint16_t things[WIDTH * DECO52_LINES];
	uint32_t colors[COLORS];
	bool const later = hw.machine->later;
	struct Deco52Look const look = { &hw.things, WIDTH, .copy = true, .mirrored = true, .right = hw.machine->right, .down = hw.machine->down };
	deco52Draw(board.objects, OBJECTS / 2, &look, board.turned, board.odd, TOP, TOP + HEIGHT, things);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint16_t maps[MAPS][WIDTH];
		const uint16_t* const thing = things + (y + TOP) * WIDTH;
		mapLine(0, board.turned ? 255 - TOP - y : y + TOP, maps[0]);
		mapLine(1, board.turned ? 255 - TOP - y : y + TOP, maps[1]);
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const at = board.turned ? WIDTH - 1 - x : x, s = thing[x];
			bool const front = maps[1][at] & 0xFF;
			unsigned dot = maps[front][at];
			if (s && !(s & 0x4000 && front)) {
				dot = later ? (s >> 8 & 31) * 16 | (s & 15) : 0x200 + ((s >> 8 & 7) * 32 | (s & 31));
			}
			arcPicture[y * arcOutput.width + x] = colors[dot];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.okiClock.rest };
	uint32_t const hertz = hw.machine->soundHertz ? hw.machine->soundHertz : 4000000;
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.soundClock, hertz, BASE_HERTZ);
	arcClockSet(&board.okiClock, hertz / 4, (uint64_t) BASE_HERTZ * oki6295Clocks(true));
	board.clock.rest = rests[0] % board.clock.base, board.soundClock.rest = rests[1] % board.soundClock.base, board.okiClock.rest = rests[2] % board.okiClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym3812Loaded(&board.opl);
	oki6295Loaded(&board.oki);
	eepromLoaded(&eeprom);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&said);
	board.oki.bank = 0;
	board.bank &= 15, board.waiting &= 1, board.turned &= 1, board.odd &= 1, board.late &= 1, board.colors[0] &= 3, board.colors[1] &= 3;
	board.strokes = board.strokes <= STROKES ? board.strokes : 0;
	bankSet();
	strokeNext();
}

static void unload(void) {
	arcTilesFree(&hw.things);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1_P2", "SYSTEM", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki"), *const spr = arcMemory("spr");
	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(arcGame.set->machine, machines[i].name)) {
			hw.machine = &machines[i];
		}
	}
	const struct Machine* const m = hw.machine;
	bool const silent = m && !m->soundHertz;
	uint32_t const part = spr && m ? (uint32_t) spr->size / (m->later ? 2 : 3) * 8 : 0;
	struct ArcLayout things = { 16, 16, 5, part / 512, 512, { part * 2, 0, 8, part, part + 8 }, { 0 }, { 0 } };
	if (m && m->later) {
		things.planes = 4, things.plane[0] = part + 8, things.plane[1] = part, things.plane[2] = 8, things.plane[3] = 0;
	}
	for (unsigned i = 0; i < 16; i++) {
		things.x[i] = i < 8 ? 256 + i : i - 8, things.y[i] = i * 16;
	}
	hw.tiles = arcMemory("bgs");
	if (!m || !program || program->size < 0x80000 || !hw.tiles || hw.tiles->size < 256 || (!silent && (!sound || sound->size < 0x8000 || !voices))
			|| !arcTilesLoad(&hw.things, spr, &things)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, 0x07FFFF, program->data, NULL);
	arc68kMap(&bus, m->ram, m->ram + (m->later ? 0x7FFF : 0xFFFF), board.ram, board.ram);
	if (m->later) {
		arc68kMap(&bus, MORE_RAM, MORE_RAM + 0x3FFF, board.ram + 0x10000 / 2, board.ram + 0x10000 / 2);
	}
	arc68kMap(&bus, m->shades, m->shades + 2 * COLORS - 1, board.shades, board.shades);
	for (unsigned i = 0; i < 2 * MAPS; i++) {      // (nothing reads the maps, the objects or the registers)
		uint32_t const at = m->maps + i / 2 * 0x20000 + i % 2 * MAP;
		arc68kMap(&bus, at, at + MAP - 1, NULL, board.maps[i / 2]);
	}
	if (!silent) {
		hw.samples = (struct Oki6295Rom) { voices->data, (uint32_t) voices->size, 0 };
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
		arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = silent ? SILENT_RATE : (double) m->soundHertz / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, 0x10000, m->ram };  // (half of it on one board)
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, MAPS * MAP, m->maps };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, m->objects };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, m->shades };
	arcWatched[4] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0xF800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&said);
	if (m->eeprom) {
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		if (first && first->size == sizeof(eeprom.data)) {
			memcpy(eeprom.data, first->data, sizeof(eeprom.data));
		}
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
		arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.sound);
	board.sound.vector = 0xFF;
	ym3812Power(&board.opl);
	oki6295Power(&board.oki, true);
	eepromPower(&eeprom, EEPROM_WORDS);
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, 0.3);
	arcStreamSet(&said, board.okiClock.hertz / (double) (board.okiClock.base / BASE_HERTZ), arcOutput.soundRate, 16 * 0.6);
	board.strokes = 1;         // (the first is one 32nd after the start)
	bankSet();
	strokeNext();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	board.odd ^= 1;
	unsigned n = SILENT_RATE / FRAMES;
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME), samples = arcClockFrame(&board.okiClock, TICKS_FRAME);
	if (hw.machine->soundHertz) {
		ym3812To(&board.opl, passed, &fm);
		oki6295To(&board.oki, &hw.samples, samples, &said);
		n = fm.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&fm, sums, n);
		arcStreamMix(&said, sums, n);
		arcZ80Frame(&board.sound, passed);
		ym3812Frame(&board.opl, passed);
		oki6295Frame(&board.oki, samples);
		board.strokes = board.strokes >= STROKES ? board.strokes - STROKES : 0;
		strokeNext();
	} else {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	eepromFrame(&eeprom, 1000000 / FRAMES);
}

static void mode(void) {
}

const struct ArcBoard esd16Board = { "ESD's boards with a 68000", load, unload, power, frame, mode };
