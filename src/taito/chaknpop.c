/* Copyright (c) BUT
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/chaknpop.cpp (BSD-3-Clause). */

// A board of Taito's of 1983: a Z80 with a 68705 that guards it, two AY-3-8910s, a map of characters and 48 objects. Over both lie four
// planes of single dots, each of which moves the colors below it on by some places.

#include "chaknpop.h"
#include "../psg.h"
#include "../taitoguard.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18000000, LINE = 396 * 3, TICKS_FRAME = LINE * 256,  // (59.186 frames a second; 59.1828 were measured, and 15,143 lines)
	CPU_HERTZ = BASE_HERTZ / 6, GUARD_HERTZ = CPU_HERTZ / 4, STEP_HERTZ = BASE_HERTZ / 12 / PSG_CLOCKS, STEPS = 4,
	WIDTH = 256, TOP = 16, HEIGHT = 224, COLORS = 1024, SETS = 8,
	RAM = 0x800, TEXT = 0x400, LISTS = 0x100, PLANE = 0x2000, PLANES = 4,
	OBJECTS = 0x40, ONE_COLOR = 0x0B, OTHER_COLOR = 0x01, ONE = 0x74,  // in the lists: the first object, and the text's colors, of which one is this character's alone
};
enum Port { P1, P2, SYSTEM, DSWA, DSWB, DSWC, PORTS };
enum Look { TURN_X = 1, TURN_Y = 2, UPPER = 4, MORE_1 = 0x20, MORE_2 = 0x80 };  // (880C)

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock, stepClock;
	struct TaitoGuard guard;
	struct Psg psg[2];
	uint8_t ram[RAM], text[TEXT], lists[LISTS], planes[PLANES * PLANE];
	uint32_t over;                         // on MAME, what its frames leave
	uint8_t look, late;
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles characters, objects;
	uint16_t textPens[SETS][4], objectPens[SETS][4];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct TaitoGuardWiring wiring;
static struct PsgWiring sound[2];
static struct ArcStream notes[2];

// --- The bus ---

static void guardTo(uint64_t ticks) {
	taitoGuardRun(arcCycles(&board.guardClock, ticks));
}

static void chipTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &sound[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

static uint8_t switches(unsigned port) {
	return (uint8_t) *hw.port[port ? DSWB : DSWA];
}

static void upperSet(void) {
	uint8_t* const at = board.planes + (board.look & UPPER ? 2 * PLANE : 0);
	arcZ80Map(&bus, 0xC000, 0xFFFF, at, at);
}

static uint8_t read(uint16_t at) {
	uint64_t const now = arcTicks(&board.clock, arcZ80Now());
	switch (at) {
	case 0x8800:
		guardTo(now);
		return taitoGuardRead();
	case 0x8801:
		guardTo(now);
		return (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0));
	case 0x8804: case 0x8805: case 0x8806: case 0x8807: {
		unsigned const n = at >> 1 & 1;
		chipTo(n, now);
		return psgRead(&board.psg[n], &sound[n]);
	}
	case 0x8808: return (uint8_t) *hw.port[DSWC];
	case 0x8809: return (uint8_t) *hw.port[P1];
	case 0x880A: return (uint8_t) *hw.port[SYSTEM];
	case 0x880B: return (uint8_t) *hw.port[P2];
	case 0x880C: return board.look;
	default: return 0;
	}
}

static void write(uint16_t at, uint8_t data) {
	uint64_t const now = arcTicks(&board.clock, arcZ80Now());
	switch (at) {
	case 0x8800:
		guardTo(now);
		taitoGuardWrite(data);
		break;
	case 0x8804: case 0x8806:
		psgAddress(&board.psg[at >> 1 & 1], data);
		break;
	case 0x8805: case 0x8807: {
		unsigned const n = at >> 1 & 1;
		chipTo(n, now);
		psgWrite(&board.psg[n], &sound[n], data);
		break;
	}
	case 0x880C:
		board.look = data;
		upperSet();
		break;
	default:  // (8802 isn't known. 880D is the coin slots' lock, which way round isn't known either)
		break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static struct ArcCell character(unsigned column, unsigned row) {
	unsigned tile = board.text[row * 32 + column];
	uint8_t const color = board.lists[tile == ONE ? ONE_COLOR : OTHER_COLOR];
	if (board.look & MORE_1 && tile >= 0xC0) {
		tile += 0xC0;
	}
	return (struct ArcCell) { .tile = tile | (board.look & MORE_2) << 2, .pens = hw.textPens[color & (SETS - 1)] };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turnX = board.look & TURN_X, turnY = board.look & TURN_Y;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.characters, 32, 32, 0, TOP, turnX, turnY, character);
	for (const uint8_t* o = board.lists + OBJECTS; o < board.lists + LISTS; o += 4) {
		int const x = turnX ? 240 - o[3] : o[3], y = turnY ? 1 + o[0] : 241 - o[0];
		arcDraw(&canvas, &hw.objects, (o[1] & 0x3F) | (o[2] & 0x38u) << 3, hw.objectPens[o[2] & 7], !(o[1] & 0x40) == turnX, !(o[1] & 0x80) == turnY, x, y - TOP);
	}
	// (Their first byte is the dots at the right end of the lowest line.)
	static const uint16_t moves[PLANES] = { 0x200, 0x080, 0x100, 0x040 };
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = turnY ? y + TOP : 255 - TOP - y;
		for (unsigned column = 0; column < 32; column++) {
			uint16_t* const to = dots + y * WIDTH + (turnX ? column : 31 - column) * 8;
			for (unsigned n = 0; n < PLANES; n++) {
				uint8_t const bits = board.planes[n * PLANE + line * 32 + column];
				for (unsigned i = 0; bits && i < 8; i++) {
					to[i] |= bits >> (turnX ? i : 7 - i) & 1 ? moves[n] : 0;
				}
			}
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.guardClock.hertz = GUARD_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.guardClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	taitoGuardLoaded();
	board.clock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.cpu.held = 0, board.late &= 1, board.over %= 591828;
	upperSet();
}

static bool colorsSet(const struct ArcMemory* proms) {
	if (!proms || proms->size < 2 * COLORS) {
		return false;
	}
	static const uint8_t threes[8] = { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, twos[4] = { 0, 0x52, 0xAD, 0xFF };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const color = (proms->data[i] & 15u) | (proms->data[COLORS + i] & 15u) << 4;
		hw.colors[i] = (uint32_t) threes[color & 7] << 16 | (uint32_t) threes[color >> 3 & 7] << 8 | twos[color >> 6];
	}
	for (unsigned set = 0; set < SETS; set++) {
		for (unsigned i = 0; i < 4; i++) {
			hw.objectPens[set][i] = i ? (uint16_t) (set * 4 + i) : ARC_CLEAR, hw.textPens[set][i] = (uint16_t) (32 + set * 4 + i);
		}
	}
	return true;
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSWA", "DSWB", "DSWC" };
	static const struct ArcLayout small = { 8, 8, 2, 1024, 64, { 0, 0x10000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout large = { 16, 16, 2, 256, 256, { 0, 0x10000 }, { 0, 1, 2, 3, 4, 5, 6, 7, 64, 65, 66, 67, 68, 69, 70, 71 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 128, 136, 144, 152, 160, 168, 176, 184 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const guard = arcMemory("bmcu:mcu");
	const struct ArcMemory *const characters = arcMemory("chars"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xC000 || !guard || guard->size < 0x800 || !characters || characters->size < 0x4000 || !objects || objects->size < 0x4000
			|| !colorsSet(arcMemory("proms")) || !arcTilesLoad(&hw.characters, characters, &small) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.text, board.text);
	arcZ80Map(&bus, 0x9800, 0x98FF, board.lists, board.lists);
	arcZ80Map(&bus, 0xA000, 0xBFFF, program->data + 0xA000, NULL);
	upperSet();
	wiring = (struct TaitoGuardWiring) { .program = guard->data };
	taitoGuardWire(&board.guard, &wiring);
	sound[0] = (struct PsgWiring) { .steps = STEPS, .in = switches };
	sound[1] = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.planes, sizeof(board.planes), 0xC000 };
	arcWatched[2] = (struct ArcWork) { board.text, sizeof(board.text), 0x9000 };
	arcWatched[3] = (struct ArcWork) { board.lists, sizeof(board.lists), 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	taitoGuardPower();
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, (n ? 0.10 : 0.15) * 0.5);
	}
	upperSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	// (MAME has as many as were measured)
	uint32_t const ticks = arcMameLike ? (uint32_t) ((UINT64_C(10000) * BASE_HERTZ + board.over) / 591828) : TICKS_FRAME;
	board.over = arcMameLike ? (uint32_t) ((UINT64_C(10000) * BASE_HERTZ + board.over) % 591828) : 0;
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	guardTo(ticks);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	chipTo(0, ticks);
	chipTo(1, ticks);
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, ticks));
	board.guard.cpu.clock -= arcClockFrame(&board.guardClock, ticks);
	int64_t const steps = arcClockFrame(&board.stepClock, ticks);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard chaknpopBoard = { "Taito's board of 1983 with four planes over its picture", load, unload, power, frame, mode };
