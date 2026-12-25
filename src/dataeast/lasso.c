/* Copyright (c) Phil Stroffolino, Nicola Salmoria, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's snk/lasso.cpp (BSD-3-Clause). */

// SNK's board of 1982, which Jaleco then had too: a 6502 with a map of letters and sprites of 16 by 16 dots. A second 6502 plays two SN76489,
// or a Z80 two AY-3-8910. The first game's third 6502 paints into a memory with a bit for each dot, and one has a race track out of ROM.

#include "lasso.h"

#include <stdio.h>
#include <string.h>

#include "../cpu6502.h"
#include "../psg.h"
#include "../sn.h"
#include "../tiles.h"

enum {
	SIDE = 256, TOP = 16, HEIGHT = 224, CELLS = 32, LETTERS = CELLS * CELLS, SLICES = 100,
	CPU_DIVIDER = 16, HIDDEN_DIVIDER = 24,                       // of the crystals of 11.289 and 18 MHz
	SN_CYCLES = SN_CLOCKS / 4, SN_READY = 8, SN_STEPS = 4,       // in the cycles of the 6502 that plays them: a write takes the chip eight
	Z80_HERTZ = 3000000, PSG_CYCLES = 16, PSG_STEPS = 4,
	TRACK_COLUMNS = 128, TRACK_ROWS = 64, HUES = 256, DOTS_HUE = 0x3F, DOTS_BYTES = SIDE * SIDE / 8,
};
enum Kind { LASSO, CHAMELEO, WWJGTIN, PINBO };
enum Port { P1804, P1805, P1806, P1807, PORTS };
enum Part { MAIN, SOUND, PAINTER, PROCESSORS };
struct Block {
	uint16_t from, to;
	uint16_t at;                         // in the memory that all share, or in a ROM
};
struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t crystal;
	uint8_t divider, refresh, planes;    // (the refresh rates are guesses: MAME's, by how long a tune took)
	uint16_t objects;                    // the bytes of the sprites' list
	struct Block rams[6], roms[4], soundRoms[3];
};
// All the 6502s' memories in one
enum Area { WORK, LETTER_CODES = 0x800, LETTER_HUES = 0xC00, OBJECTS = 0x1000, MORE = 0x1400, SOUND_WORK = 0x1C00, DOTS = 0x2000, RAM = DOTS + DOTS_BYTES };

static const struct Machine machines[] = {
	{ "lasso", LASSO, 11289000, CPU_DIVIDER, 61, 2, 0x80,
		{ { 0x0000, 0x03FF, WORK }, { 0x0400, 0x07FF, LETTER_CODES }, { 0x0800, 0x0BFF, LETTER_HUES }, { 0x0C00, 0x0CFF, OBJECTS }, { 0x1000, 0x17FF, MORE } },
		{ { 0x8000, 0xBFFF, 0x8000 }, { 0xC000, 0xFFFF, 0x8000 } }, { { 0x5000, 0x7FFF, 0x5000 }, { 0xF000, 0xFFFF, 0x7000 } } },
	{ "chameleo", CHAMELEO, 18000000, HIDDEN_DIVIDER, 59, 2, 0x80,
		{ { 0x0000, 0x03FF, WORK }, { 0x0400, 0x07FF, LETTER_CODES }, { 0x0800, 0x0BFF, LETTER_HUES }, { 0x0C00, 0x0FFF, MORE }, { 0x1000, 0x10FF, OBJECTS } },
		{ { 0x4000, 0xBFFF, 0x4000 }, { 0xE000, 0xFFFF, 0xA000 } }, { { 0x1000, 0x1FFF, 0x1000 }, { 0x6000, 0x7FFF, 0x6000 }, { 0xF000, 0xFFFF, 0x7000 } } },
	{ "wwjgtin", WWJGTIN, 18000000, HIDDEN_DIVIDER, 59, 2, 0x100,
		{ { 0x0000, 0x07FF, WORK }, { 0x0800, 0x0BFF, LETTER_CODES }, { 0x0C00, 0x0FFF, LETTER_HUES }, { 0x1000, 0x10FF, OBJECTS } },
		{ { 0x4000, 0xBFFF, 0x4000 }, { 0xC000, 0xFFFF, 0x8000 } }, { { 0x4000, 0x7FFF, 0x4000 }, { 0xC000, 0xFFFF, 0x4000 } } },
	{ "pinbo", PINBO, 18000000, HIDDEN_DIVIDER, 59, 3, 0x100,
		{ { 0x0000, 0x03FF, WORK }, { 0x0400, 0x07FF, LETTER_CODES }, { 0x0800, 0x0BFF, LETTER_HUES }, { 0x1000, 0x10FF, OBJECTS } },
		{ { 0x2000, 0x3FFF, 0x2000 }, { 0x6000, 0xBFFF, 0x6000 }, { 0xE000, 0xFFFF, 0xA000 } }, { { 0 } } },
};

static struct {
	struct Arc6502 cpus[PROCESSORS];
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock;
	struct Sn beeps[2];
	struct Psg notes[2];
	int64_t readyAt[2];                  // in the sound processor's cycles
	uint8_t latch, pending, toChip, coins, started;
	uint8_t backHue, lastHues[3], scroll[4], control;
	uint8_t chipRest;                    // cycles of the sound processor's that made no step of its chips yet when the frame began
	uint8_t late;
	uint8_t ram[RAM], z80Ram[0x1000];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const struct ArcMemory *proms, *track;
	struct ArcTiles letters, objects, ground;
	uint32_t length;                     // of a frame, in ticks
} hw;
static struct Arc6502Bus buses[PROCESSORS];
static struct ArcZ80Bus z80Bus;
static uint16_t pens[HUES / 4][8], groundPens[16][16];
static uint16_t dots[SIDE * HEIGHT];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = HEIGHT };
static struct ArcStream streams[2];
static const struct PsgWiring wiring = { .steps = PSG_STEPS };

// Ticks are the crystal's, in so many that a frame has a whole number of them: a second has the crystal's rate times the refresh rate.
static uint64_t second(void) {
	return (uint64_t) hw.machine->crystal * hw.machine->refresh;
}

static bool psgs(void) {
	return hw.machine->kind == PINBO;
}

// --- The sound ---

static int64_t soundNow(void) {
	return psgs() ? arcZ80Now() : board.cpus[SOUND].clock;
}

// The chips' steps up to then, from the frame's start
static int64_t stepOf(int64_t cycles) {
	return (cycles + board.chipRest) / (psgs() ? PSG_CYCLES : SN_CYCLES);
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	if (psgs()) {
		board.z80.irq = board.pending;
		arcZ80Run(&board.z80, &z80Bus, until);
	} else {
		board.cpus[SOUND].cpu.irq = board.pending;
		arc6502Run(&board.cpus[SOUND], &buses[SOUND], until);
	}
}

static uint8_t latchRead(void) {
	board.pending = 0;
	board.cpus[SOUND].cpu.irq = 0, board.z80.irq = 0;
	return board.latch;
}

static uint8_t soundRead(uint16_t a) {
	enum { READY = 0xB004, LATCH = 0xB005 };
	int64_t const now = soundNow();
	return a == LATCH ? latchRead() : a == READY ? (uint8_t) ((now >= board.readyAt[0]) | (now >= board.readyAt[1]) << 1) : 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	enum { DATA = 0xB000, SELECT = 0xB001 };
	if (a == DATA) {
		board.toChip = data;
	} else if (a == SELECT) {
		uint8_t turned = 0;                          // (its data lines are the other way round)
		for (unsigned bit = 0; bit < 8; bit++) {
			turned |= (uint8_t) ((board.toChip >> bit & 1) << (7 - bit));
		}
		int64_t const now = soundNow();
		for (unsigned i = 0; i < 2; i++) {
			if (!(data >> i & 1)) {
				snTo(&board.beeps[i], SN_STEPS, stepOf(now), &streams[i]);
				snWrite(&board.beeps[i], turned);
				board.readyAt[i] = now + SN_READY;
			}
		}
	}
}

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFF) {
	case 2: case 6: return psgRead(&board.notes[port >> 2 & 1], &wiring);
	case 8: return latchRead();
	default: return 0xFF;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const n = port >> 2 & 1;
	switch (port & 0xFF) {
	case 0: case 4: psgAddress(&board.notes[n], data); break;
	case 1: case 5:
		psgTo(&board.notes[n], &wiring, stepOf(arcZ80Now()), &streams[n]);
		psgWrite(&board.notes[n], &wiring, data);
		break;
	default: break;
	}
}

// --- The game's 6502 ---

static uint8_t mainRead(uint16_t a) {
	enum { FIRST = 0x1804, LAST = 0x1807 };
	return a >= FIRST && a <= LAST ? (uint8_t) *hw.port[a - FIRST] : 0;
}

static void mainWrite(uint16_t a, uint8_t data) {
	enum { LATCH = 0x1800, BACK = 0x1801, CONTROL = 0x1802, HUES_LAST = 0x1C00, SCROLL = 0x1C04, SCROLL_LAST = 0x1C07 };
	if (a == LATCH) {
		soundTo(arcTicks(&board.clock, board.cpus[MAIN].clock));
		board.latch = data, board.pending = 1;
	} else if (a == BACK) {
		board.backHue = data;
	} else if (a == CONTROL) {
		board.control = data;
	} else if (a >= HUES_LAST && a < HUES_LAST + 3 && hw.machine->kind == WWJGTIN) {
		board.lastHues[a - HUES_LAST] = data;
	} else if (a >= SCROLL && a <= SCROLL_LAST && hw.machine->kind == WWJGTIN) {
		board.scroll[a - SCROLL] = data;
	}
}

static uint8_t noRead(uint16_t a) {
	(void) a;
	return 0;
}

static void noWrite(uint16_t a, uint8_t data) {
	(void) a, (void) data;
}

static void interruptTaken(void) {
	board.cpus[MAIN].cpu.irq = 0;
}

// --- The picture ---

static unsigned bank(void) {
	unsigned const c = board.control;
	return hw.machine->kind == WWJGTIN ? (~c >> 2 & 1) | (c >> 4 & 1) << 1 : hw.machine->kind == PINBO ? c >> 2 & 3 : c >> 2 & 1;
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const n = row * CELLS + column, code = board.ram[LETTER_CODES + n], hue = board.ram[LETTER_HUES + n];
	unsigned const upper = hw.machine->kind == PINBO ? hue >> 4 & 3 : bank();
	return (struct ArcCell) { .tile = code | upper << 8, .pens = pens[hue & 15] };
}

static struct ArcCell trackCell(unsigned column, unsigned row) {
	unsigned const n = row * TRACK_COLUMNS + column;
	return (struct ArcCell) { .tile = hw.track->data[n], .pens = groundPens[hw.track->data[n + TRACK_COLUMNS * TRACK_ROWS] & 15] };
}

static void objectsDraw(bool backwards) {
	bool const flipX = board.control & 1, flipY = board.control & 2;
	unsigned const count = hw.machine->objects / 4;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t* const o = board.ram + OBJECTS + 4 * (backwards ? i : count - 1 - i);
		int const x = flipX ? 240 - o[3] : o[3], y = (flipY ? o[0] : 240 - o[0]) - TOP;
		uint32_t const tile = (o[1] & 0x3F) | bank() << 6;
		bool const turnX = !(o[1] & 0x40) == flipX, turnY = !(o[1] & 0x80) == flipY;
		arcDraw(&canvas, &hw.objects, tile, pens[o[2] & 15], turnX, turnY, x, y);
		arcDraw(&canvas, &hw.objects, tile, pens[o[2] & 15], turnX, turnY, flipX ? x + SIDE : x - SIDE, y);
	}
}

static void paintedDraw(void) {  // the picture that has a bit for each dot
	unsigned const flipX = board.control & 1 ? 0xFF : 0, flipY = board.control & 2 ? 0xFF : 0;
	for (unsigned n = 0; n < DOTS_BYTES; n++) {
		unsigned const data = board.ram[DOTS + n], y = ((n >> 5) ^ flipY) - TOP;
		for (unsigned bit = 0; data && y < HEIGHT && bit < 8; bit++) {
			if (data << bit & 0x80) {
				dots[y * SIDE + (((n & 31) * 8 + bit) ^ flipX)] = DOTS_HUE;
			}
		}
	}
}

static uint32_t eightBits(unsigned data) {
	static const uint8_t weights[3] = { 0x21, 0x47, 0x97 }, blues[2] = { 0x52, 0xAD };
	unsigned levels[3] = { 0, 0, 0 };
	for (unsigned bit = 0; bit < 3; bit++) {
		levels[0] += data >> bit & 1 ? weights[bit] : 0, levels[1] += data >> (3 + bit) & 1 ? weights[bit] : 0;
		levels[2] += bit < 2 && data >> (6 + bit) & 1 ? blues[bit] : 0;
	}
	return levels[0] << 16 | levels[1] << 8 | levels[2];
}

static void show(void) {
	static uint32_t hues[HUES + 1];
	enum { FOUR = 0x11, BLACK = HUES };
	enum Kind const kind = hw.machine->kind;
	unsigned const back = board.backHue;
	bool const flipX = board.control & 1, flipY = board.control & 2;
	const uint8_t* const proms = hw.proms->data;
	for (unsigned i = 0; i < HUES; i++) {
		static const uint8_t weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
		unsigned levels[3] = { 0, 0, 0 };
		for (unsigned gun = 0; gun < 3 && kind == PINBO; gun++) {
			for (unsigned bit = 0; bit < 4; bit++) {
				levels[gun] += proms[i + gun * HUES] >> bit & 1 ? weights[bit] : 0;
			}
		}
		hues[i] = kind == PINBO ? levels[0] << 16 | levels[1] << 8 | levels[2] : eightBits(proms[i & 0x3F]);
	}
	hues[0] = kind == PINBO ? (back & 7) * FOUR << 16 | (back >> 3 & 7) * FOUR << 8 | (back >> 4 & 12) * FOUR : eightBits(back);
	for (unsigned i = 0; i < 3 && kind == WWJGTIN; i++) {
		hues[0x3D + i] = eightBits(board.lastHues[i]);
	}
	if (kind == WWJGTIN) {
		enum { SHOWN = 8 };
		arcCanvasStart(&canvas, BLACK);
		if (board.control & SHOWN) {
			unsigned const x = board.scroll[0] | board.scroll[1] << 8, y = (unsigned) (board.scroll[2] | board.scroll[3] << 8) + TOP;
			arcMap(&canvas, &hw.ground, TRACK_COLUMNS, TRACK_ROWS, x & (TRACK_COLUMNS * 16 - 1), y & (TRACK_ROWS * 16 - 1), flipX, flipY, trackCell);
		}
		objectsDraw(true);
		arcMap(&canvas, &hw.letters, CELLS, CELLS, 0, TOP, flipX, flipY, letterCell);
	} else {
		arcCanvasStart(&canvas, 0);
		arcMap(&canvas, &hw.letters, CELLS, CELLS, 0, TOP, flipX, flipY, letterCell);
		if (kind == LASSO) {
			paintedDraw();
		}
		objectsDraw(false);
	}
	arcCanvasShow(&canvas, 0, 0, hues);
}

// --- Loading ---

static bool tilesLoad(void) {
	const struct ArcMemory *const from = arcMemory("gfx1"), *const ground = arcMemory("gfx2");
	unsigned const planes = hw.machine->planes, parts = 2 * planes;
	struct ArcLayout letters = { .width = 8, .height = 8, .planes = (uint8_t) planes, .step = 64 };
	struct ArcLayout objects = { .width = 16, .height = 16, .planes = (uint8_t) planes, .step = 256 }, track = { .width = 16, .height = 16, .planes = 4, .step = 256 };
	if (!from) {
		return false;
	}
	uint32_t const part = (uint32_t) (from->size / parts) * 8;
	for (unsigned i = 0; i < 16; i++) {
		objects.x[i] = track.x[i] = (i & 7) + (i & 8) * 8, objects.y[i] = track.y[i] = (i & 7) * 8 + (i & 8) * 16;
	}
	for (unsigned i = 0; i < 8; i++) {
		letters.x[i] = i, letters.y[i] = i * 8;
	}
	for (unsigned i = 0; i < planes; i++) {
		letters.plane[i] = 2 * i * part, objects.plane[i] = (2 * i + 1) * part;
	}
	letters.count = part / letters.step, objects.count = part / objects.step;
	if (!arcTilesLoad(&hw.letters, from, &letters) || !arcTilesLoad(&hw.objects, from, &objects)) {
		return false;
	}
	if (hw.machine->kind != WWJGTIN) {
		return true;
	}
	uint32_t const quarter = ground ? (uint32_t) (ground->size / 4) * 8 : 0;
	track.plane[0] = quarter, track.plane[1] = 3 * quarter, track.plane[2] = 0, track.plane[3] = 2 * quarter;
	track.count = quarter / track.step;
	return ground && arcTilesLoad(&hw.ground, ground, &track);
}

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	board.clock.hertz = arcCpuPercent, board.clock.base = (uint64_t) m->divider * m->refresh * 100;
	board.soundClock.hertz = psgs() ? Z80_HERTZ : 1, board.soundClock.base = psgs() ? second() : (uint64_t) m->divider * m->refresh;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base;
	for (unsigned i = 0; i < PROCESSORS; i++) {
		arc6502Loaded(&board.cpus[i]);
	}
	arcZ80Loaded(&board.z80);
	board.chipRest %= PSG_CYCLES;
	for (unsigned i = 0; i < 2; i++) {
		snLoaded(&board.beeps[i]);
		psgLoaded(&board.notes[i]);
		arcStreamLoaded(&streams[i]);
	}
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.objects);
	arcTilesFree(&hw.ground);
	memset(&hw, 0, sizeof(hw));
}

static void busesMake(void) {
	const struct Machine* const m = hw.machine;
	const uint8_t *const rom = arcMemory("maincpu")->data, *const soundRom = arcMemory("audiocpu")->data;
	memset(buses, 0, sizeof(buses));
	memset(&z80Bus, 0, sizeof(z80Bus));
	for (const struct Block* b = m->rams; b->to; b++) {
		arc6502Map(&buses[MAIN], b->from, b->to, board.ram + b->at, board.ram + b->at);
	}
	for (const struct Block* b = m->roms; b->to; b++) {
		arc6502Map(&buses[MAIN], b->from, b->to, rom + b->at, NULL);
	}
	for (const struct Block* b = m->soundRoms; b->to; b++) {
		arc6502Map(&buses[SOUND], b->from, b->to, soundRom + b->at, NULL);
	}
	arc6502Map(&buses[SOUND], 0, 0x1FF, board.ram + SOUND_WORK, board.ram + SOUND_WORK);
	buses[MAIN].readOther = mainRead, buses[MAIN].writeOther = mainWrite, buses[MAIN].acknowledge = interruptTaken;
	buses[SOUND].readOther = soundRead, buses[SOUND].writeOther = soundWrite;
	buses[PAINTER].readOther = noRead, buses[PAINTER].writeOther = noWrite;
	if (m->kind == LASSO) {
		arc6502Map(&buses[PAINTER], 0, 0x7FF, board.ram + MORE, board.ram + MORE);
		arc6502Map(&buses[PAINTER], 0x2000, 0x3FFF, board.ram + DOTS, board.ram + DOTS);
		for (unsigned at = 0x8000; at < 0x10000; at += 0x1000) {
			arc6502Map(&buses[PAINTER], at, at + 0xFFF, arcMemory("blitter")->data + 0x8000, NULL);
		}
	}
	arcZ80Map(&z80Bus, 0, 0x1FFF, soundRom, NULL);
	arcZ80Map(&z80Bus, 0xF000, 0xFFFF, board.z80Ram, board.z80Ram);
	z80Bus.readOther = noRead, z80Bus.writeOther = noWrite, z80Bus.in = soundIn, z80Bus.out = soundOut;
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "1804", "1805", "1806", "1807" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(machines[i].name, arcGame.set->machine) ? hw.machine : &machines[i];
	}
	const struct Machine* const m = hw.machine;
	const struct ArcMemory *const a = arcMemory("maincpu"), *const b = arcMemory("audiocpu"), *const c = arcMemory("blitter");
	hw.proms = arcMemory("proms"), hw.track = arcMemory("user1");
	bool const whole = m && a && a->size >= 0x10000 && b && b->size >= 0x10000 && (m->kind != LASSO || (c && c->size >= 0x10000))
		&& hw.proms && hw.proms->size >= (m->kind == PINBO ? 3 * HUES : 0x40) && (m->kind != WWJGTIN || (hw.track && hw.track->size >= 2 * TRACK_COLUMNS * TRACK_ROWS));
	if (!whole || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.length = m->crystal;
	for (unsigned group = 0; group < 16; group++) {
		for (unsigned i = 0; i < 16; i++) {
			groundPens[group][i] = (uint16_t) (i & 3 ? (group * 4 + (i & 3)) & 0x3F : 0);
			pens[group][i & 7] = i & 7 ? (uint16_t) (group * (1u << m->planes) + (i & 7)) : ARC_CLEAR;
		}
	}
	busesMake();
	arcOutput.width = SIDE, arcOutput.height = HEIGHT, arcOutput.frameRate = m->refresh, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = psgs() ? (double) Z80_HERTZ / PSG_CYCLES / PSG_STEPS : (double) m->crystal / m->divider / SN_CYCLES / SN_STEPS;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram + WORK, LETTER_CODES - WORK, 0 };
	arcWatched[1] = (struct ArcWork) { board.ram + LETTER_CODES, LETTERS, 0 };
	arcWatched[2] = (struct ArcWork) { board.ram + LETTER_HUES, LETTERS, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + OBJECTS, 0x100, 0 };
	arcWatched[4] = (struct ArcWork) { board.ram + MORE, SOUND_WORK - MORE, 0 };
	arcWatched[5] = (struct ArcWork) { board.ram + DOTS, DOTS_BYTES, 0 };
	return true;
}

// --- Running ---

static void power(void) {
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned i = 0; i < PROCESSORS; i++) {
		if (i != PAINTER || hw.machine->kind == LASSO) {
			arc6502Power(&board.cpus[i], &buses[i]);
		}
		board.cpus[i].event = INT64_MAX;
	}
	arcZ80Power(&board.z80);
	for (unsigned i = 0; i < 2; i++) {
		snPower(&board.beeps[i]);
		psgPower(&board.notes[i]);
		arcStreamSet(&streams[i], rate, rate, psgs() ? 0.5 / 2 : 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void soundFinish(uint64_t ticks) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const steps = stepOf(arcCycles(&board.soundClock, ticks));
	for (unsigned i = 0; i < 2; i++) {
		if (psgs()) {
			psgTo(&board.notes[i], &wiring, steps, &streams[i]);
		} else {
			snTo(&board.beeps[i], SN_STEPS, steps, &streams[i]);
		}
	}
	unsigned const n = (streams[0].count < streams[1].count ? streams[0].count : streams[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	arcStreamMix(&streams[1], sums, n);
	arcSoundFinish(sums, n);
}

// From one blank's start to the next
static void frame(void) {
	enum { COINS = 0x30 };
	uint64_t const ticks = hw.length;
	uint8_t const coins = (uint8_t) ~*hw.port[P1807] & COINS;
	clocksSet();
	board.cpus[MAIN].cpu.irq |= !board.late;
	board.late = 0;
	board.cpus[MAIN].cpu.nmi |= board.started && coins & ~board.coins;  // (a coin pulls that line low)
	board.coins = coins, board.started = 1;
	for (unsigned slice = 1; slice <= SLICES; slice++) {
		uint64_t const until = ticks * slice / SLICES;
		int64_t const cycles = arcCycles(&board.clock, until) - arcMameLike;  // (MAME's 6502 looks at its interrupts a cycle earlier)
		arc6502Run(&board.cpus[MAIN], &buses[MAIN], cycles);
		if (hw.machine->kind == LASSO) {
			arc6502Run(&board.cpus[PAINTER], &buses[PAINTER], cycles);
		}
		soundTo(until);
	}
	show();
	soundFinish(ticks);
	int64_t const cycles = arcClockFrame(&board.clock, ticks), soundCycles = arcClockFrame(&board.soundClock, ticks);
	arc6502Frame(&board.cpus[MAIN], cycles);
	if (hw.machine->kind == LASSO) {
		arc6502Frame(&board.cpus[PAINTER], cycles);
	}
	board.cpus[MAIN].event = board.cpus[PAINTER].event = board.cpus[SOUND].event = INT64_MAX;
	if (psgs()) {
		arcZ80Frame(&board.z80, soundCycles);
	} else {
		arc6502Frame(&board.cpus[SOUND], soundCycles);
	}
	int64_t const steps = stepOf(soundCycles);
	board.chipRest = (uint8_t) ((soundCycles + board.chipRest) % (psgs() ? PSG_CYCLES : SN_CYCLES));
	for (unsigned i = 0; i < 2; i++) {
		if (psgs()) {
			psgFrame(&board.notes[i], steps);
		} else {
			snFrame(&board.beeps[i], steps);
			board.readyAt[i] = board.readyAt[i] > soundCycles ? board.readyAt[i] - soundCycles : 0;
		}
	}
}

static void mode(void) {
}

const struct ArcBoard lassoBoard = { "SNK's lasso board", load, unload, power, frame, mode };
