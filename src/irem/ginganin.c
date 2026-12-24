/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/ginganin.cpp (BSD-3-Clause). */

// Jaleco's board of ginganin: a 68000, a scenery whose map is a ROM of 8,192 by 512 dots, a map of 4,096 by 512 in RAM, 256 sprites and letters, and a
// 6809 with a YM2149 and a Y8950, which a counter of a 6840 wakes for its music.

#include "ginganin.h"
#include "../cpu6809.h"
#include "../psg.h"
#include "../ptm6840.h"
#include "../tiles.h"
#include "../y8950.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, LINES = 256, HEIGHT = 224, TOP = 16, TICKS_FRAME = LINES * WIDTH, BASE_HERTZ = 60 * TICKS_FRAME,  // (MAME's guess, for want of a measurement)
	MAIN_HERTZ = 6000000, SOUND_HERTZ = 3579545, CYCLE = 4,  // the sound's crystal, and how much of it a cycle of the 6809 is
	RATE = 48000, FM_HERTZ = SOUND_HERTZ, PSG_CYCLES = 4, PSG_STEPS = 2,  // cycles of the 6809 to a step of the PSG; its steps to a sample
	WORK = 0x2000, MAP = 0x2000, COLORS = 0x400, SMALL = 0x800, SOUND_RAM = 0x800, CLEAR = 15,
	ACCESS = 4,                                              // cycles from the beginning of an instruction that stores a byte to when it does
};
enum Port { CONTROLS, SWITCHES, PORTS };
enum { ACROSS = 1, FRONT_DOWN = 0, REAR_DOWN = 2, REAR_ACROSS = 3, SHOWN = 4, UPRIGHT = 6, COMMAND = 7, REGISTERS = 8 };
enum { SHOW_REAR = 1, SHOW_FRONT = 2, SHOW_LETTERS = 4, SHOW_BODIES = 8 };

static struct {
	struct Arc68k cpu;
	struct Arc6809 sound;
	struct ArcClock clock, soundClock;
	struct Y8950 fm;
	struct Psg psg;
	struct Ptm6840 counters;
	int64_t psgRest;             // cycles that the PSG was short of a step when the frame began
	uint64_t mixRest;
	uint16_t work[WORK], map[MAP], letters[SMALL], bodies[SMALL], palette[SMALL], registers[REGISTERS];  // (half of three of them isn't there)
	uint8_t soundRam[SOUND_RAM];
	uint8_t latch, turned, shown, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint16_t* program;
	const uint8_t* soundProgram;
	const uint8_t* scenery;
	struct ArcTiles rear, front, letters, bodies;
} hw;
static uint8_t samples[Y8950_MEMORY];
static struct Arc68kBus bus;
static struct Arc6809Bus soundBus;
static struct ArcStream tones, music;
static uint16_t dots[LINES * WIDTH], pens[COLORS / 16][16];
static struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, TOP, WIDTH, TOP + HEIGHT };

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

static struct ArcCell rearCell(unsigned column, unsigned row) {
	const uint8_t* const w = hw.scenery + (column * 32 + row) * 2;
	return (struct ArcCell) { (w[0] & 15u) << 8 | w[1], pens[48 + (w[0] >> 4)], false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const w = board.map[column * 32 + row];
	return (struct ArcCell) { w & 0x0FFF, pens[32 + (w >> 12)], false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const w = board.letters[row * 32 + column];
	return (struct ArcCell) { w & 0x0FFF, pens[w >> 12], false, false };
}

static void bodiesDraw(void) {
	for (const uint16_t* s = board.bodies; s < board.bodies + 0x400; s += 4) {
		int const x = (s[1] & 0xFF) - (s[1] & 0x100), y = (s[0] & 0xFF) - (s[0] & 0x100);
		bool const t = board.turned;
		arcDraw(&canvas, &hw.bodies, s[2] & 0x3FFF, pens[16 + (s[3] >> 12)], !(s[2] & 0x4000) == t, !(s[2] & 0x8000) == t, t ? 240 - x : x, t ? 240 - y : y);
	}
}

static void draw(void) {
	static uint32_t hues[COLORS];
	const uint16_t* const r = board.registers;
	bool const t = board.turned;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i];
		hues[i] = ((c >> 12) << 16 | (c >> 8 & 15) << 8 | (c >> 4 & 15)) * 17;
	}
	arcCanvasStart(&canvas, 0);
	canvas.top = TOP, canvas.bottom = TOP + HEIGHT;
	if (board.shown & SHOW_REAR) {
		arcMap(&canvas, &hw.rear, 512, 32, r[REAR_ACROSS] & 0x1FFF, r[REAR_DOWN] & 0x1FF, t, t, rearCell);
	}
	if (board.shown & SHOW_FRONT) {
		arcMap(&canvas, &hw.front, 256, 32, r[ACROSS] & 0x0FFF, r[FRONT_DOWN] & 0x1FF, t, t, frontCell);
	}
	if (board.shown & SHOW_BODIES) {
		bodiesDraw();
	}
	if (board.shown & SHOW_LETTERS) {
		arcMap(&canvas, &hw.letters, 32, 32, 0, 0, t, t, letterCell);
	}
	arcCanvasShow(&canvas, 0, TOP, hues);
}

// --- The 6809's side. Its cycles are the counters' clocks; the Y8950 has four to each, and the PSG a step in four ---

static const struct PsgWiring wiring = { .yamaha = true, .steps = PSG_STEPS };

static void chipsTo(int64_t cycle) {
	y8950To(&board.fm, samples, cycle * CYCLE, &music);
	psgTo(&board.psg, &wiring, (cycle + board.psgRest) / PSG_CYCLES, &tones);
}

static int64_t soundNow(void) {
	return board.sound.clock + ACCESS;
}

static uint8_t soundRead(uint16_t at) {
	if (at >= 0x0800 && at < 0x0808) {
		ptm6840To(&board.counters, 1, soundNow());
		return ptm6840Read(&board.counters, at, 1, soundNow());
	}
	return at == 0x1800 ? board.latch : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at >= 0x0800 && at < 0x0808) {
		ptm6840To(&board.counters, 1, soundNow());
		ptm6840Write(&board.counters, at, data, 1, soundNow());
		arc6809Stop();                   // (its interrupt can go, or come sooner than was thought)
	} else if ((at & 0xFFFE) == 0x2000) {
		chipsTo(soundNow());
		y8950Write(&board.fm, samples, at & 1, data);
	} else if (at == 0x2800) {
		psgAddress(&board.psg, data);
	} else if (at == 0x2801) {
		chipsTo(soundNow());
		psgWrite(&board.psg, &wiring, data);
	}
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	while (board.sound.clock < until) {
		int64_t const next = ptm6840Next(&board.counters);
		arc6809Run(&board.sound, &soundBus, next < until ? next : until);
		ptm6840To(&board.counters, 1, board.sound.clock);
		board.sound.irq = ptm6840Shows(&board.counters, 0);
	}
}

// --- The 68000's bus ---

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address) {
	case 0x070000: return (uint16_t) *hw.port[CONTROLS];
	case 0x070002: return (uint16_t) *hw.port[SWITCHES];
	default: return address >= 0x060000 && address < 0x060010 ? board.registers[address >> 1 & 7] : 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	if (address < 0x060000 || address >= 0x060010) {
		return;
	}
	unsigned const n = address >> 1 & 7;
	put(&board.registers[n], data, mask);
	switch (n) {
	case SHOWN: board.shown = (uint8_t) (board.registers[n] & 15); break;
	case UPRIGHT: board.turned = !(board.registers[n] & 1); break;
	case COMMAND:
		soundTo(arcTicks(&board.clock, arc68kNow()));
		board.latch = (uint8_t) board.registers[n];
		arc6809Nmi(&board.sound);
		break;
	default: break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.clock.rest %= BASE_HERTZ;
	board.soundClock.hertz = SOUND_HERTZ, board.soundClock.base = (uint64_t) BASE_HERTZ * CYCLE;
	board.soundClock.rest %= board.soundClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.turned &= 1, board.shown &= 15;
	board.psgRest &= PSG_CYCLES - 1, board.mixRest %= BASE_HERTZ;
	arc68kLoaded(&board.cpu), arc6809Loaded(&board.sound);
	y8950Loaded(&board.fm), psgLoaded(&board.psg), ptm6840Loaded(&board.counters);
	arcStreamLoaded(&tones), arcStreamLoaded(&music);
}

// Four bits a dot; a large tile's right half comes after the left one's 16 lines
static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side) {
	const struct ArcMemory* const rom = arcMemory(tag);
	if (!rom || rom->size < 0x1000) {
		return false;
	}
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side * 4, .plane = { 0, 1, 2, 3 } };
	l.count = (uint32_t) rom->size * 8 / l.step;
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i & 7) * 4 + (i >> 3) * 512, l.y[i] = i * 32;
	}
	return arcTilesLoad(to, rom, &l);
}

static void unload(void) {
	arcTilesFree(&hw.rear), arcTilesFree(&hw.front), arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static void busSet(void) {
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0x000000, 0x01FFFF, hw.program, NULL);
	arc68kMap(&bus, 0x020000, 0x023FFF, board.work, board.work);
	arc68kMap(&bus, 0x030000, 0x030FFF, board.letters, board.letters);
	arc68kMap(&bus, 0x040000, 0x040FFF, board.bodies, board.bodies);
	arc68kMap(&bus, 0x050000, 0x050FFF, board.palette, board.palette);
	arc68kMap(&bus, 0x068000, 0x06BFFF, board.map, board.map);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6809Map(&soundBus, 0x0000, 0x07FF, board.soundRam, board.soundRam);
	arc6809Map(&soundBus, 0x4000, 0xFFFF, hw.soundProgram + 0x4000, NULL);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const map = arcMemory("bgrom"), *const spoken = arcMemory("ymsnd");
	bool const good = program && program->size >= 0x20000 && sound && sound->size >= 0x10000 && map && map->size >= 0x8000 && spoken
		&& tilesLoad(&hw.rear, "bgtiles", 16) && tilesLoad(&hw.front, "fgtiles", 16) && tilesLoad(&hw.letters, "txttiles", 8) && tilesLoad(&hw.bodies, "sprites", 16);
	if (!good) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data, hw.soundProgram = sound->data, hw.scenery = map->data;
	arcWordsToHost(program->data, program->size);
	memset(samples, 0, sizeof(samples));
	memcpy(samples, spoken->data, spoken->size < sizeof(samples) ? spoken->size : sizeof(samples));
	hw.port[CONTROLS] = arcPort("P1_P2"), hw.port[SWITCHES] = arcPort("DSW");
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 4][i & 15] = (uint16_t) ((i & 15) == CLEAR && i < 0x300 ? ARC_CLEAR : i);  // (the scenery covers everything)
	}
	busSet();
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = 60;
	arcOutput.soundRate = RATE;
	arcWork = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0x020000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x068000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.letters, 0x800, 0x030000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.bodies, 0x800, 0x040000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.palette, 0x800, 0x050000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.registers, sizeof(board.registers), 0x060000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones), arcStreamPart(&music);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	ptm6840Reset(&board.counters);
	y8950Power(&board.fm), psgPower(&board.psg);
	arcStreamSet(&tones, (double) SOUND_HERTZ / CYCLE / PSG_CYCLES / PSG_STEPS, RATE, 0.10 * 0.5);
	arcStreamSet(&music, (double) FM_HERTZ / Y8950_SAMPLE, RATE, 1.0);
	arc68kPower(&board.cpu, &bus);
	arc6809Power(&board.sound, &soundBus);
	board.sound.clock = 4;    // (a 6809's cycles for the fetch of its reset vector)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);                // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));

	int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME);
	chipsTo(cycles);
	board.sound.clock -= cycles;
	ptm6840Frame(&board.counters, cycles);
	y8950Frame(&board.fm, cycles * CYCLE);
	psgFrame(&board.psg, (cycles + board.psgRest) / PSG_CYCLES);
	board.psgRest = (cycles + board.psgRest) % PSG_CYCLES;
	uint64_t const due = (uint64_t) TICKS_FRAME * RATE + board.mixRest;
	unsigned const n = (unsigned) (due / BASE_HERTZ);
	board.mixRest = due % BASE_HERTZ;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&tones, sums, n), arcStreamMix(&music, sums, n);
	arcSoundFinish(sums, n);
}

static void mode(void) {
}

const struct ArcBoard ginganinBoard = { "Jaleco's board of ginganin", load, unload, power, frame, mode };
