/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/gumbo.cpp and misc/pass.cpp (BSD-3-Clause). */

// Two boards of 1992 to 1995 from Korea with the same picture: a map of tiles, and one of quarters of a tile over it that stands in for objects. The later
// one has a 68000 and an MSM6295 and no more; the first a Z80 beside them, with a YM2203 and the MSM6295.

#include "gumbo.h"
#include "../capcom/capsound.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 7159090,
	WIDTH = 320, HEIGHT = 224, LEFT = 64, TOP = 16, RAM = 0x4000, FRONT = 0x4000, BACK = 0x1000, MOST = 2, COLORS = 0x200, COLOR_RAM = 2 * COLORS,
};
enum Port { SWITCHES, BUTTONS, PORTS };

static struct {
	struct CapSound sound;
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2], front[MOST * FRONT / 2], back[MOST * BACK / 2], shades[COLORS];  // (one board has twice the maps' RAM and shows half)
	uint8_t late;
	uint8_t spare[7];
} board;
struct Map {                                       // where a kind of board has what
	const char* machine;
	uint32_t ram, front, back, colors, ports, latch;
	uint16_t switches, buttons;                    // from `ports` on
	uint8_t times;                                 // how much RAM its maps have
};
static struct Map const maps[] = {
	{ "gumbo", 0x080000, 0x1F0000, 0x1E0000, 0x1B0000, 0x1C0000, 0, 0x200, 0x100, 1 },
	{ "dblpoint", 0x080000, 0x1E0000, 0x1F0000, 0x1B0000, 0x1C0000, 0, 0x200, 0x100, 1 },
	{ "mspuzzle", 0x100000, 0x190000, 0x1C0000, 0x1A0000, 0x1B0000, 0, 0x200, 0x100, MOST },
	{ "pass", 0x080000, 0x210000, 0x200000, 0x220000, 0x230000, 0x230000, 0x100, 0x200, 1 },
};
static struct {
	const struct Map* map;
	const uint32_t* port[PORTS];
	struct CapSoundWiring wiring;
	struct ArcTiles front, back;
} hw;
static struct Arc68kBus bus;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - hw.map->colors < COLOR_RAM) {
		return board.shades[(at - hw.map->colors) / 2];
	} else if (at == hw.map->ports + hw.map->switches) {
		return (uint16_t) *hw.port[SWITCHES];
	} else if (at == hw.map->ports + hw.map->buttons) {
		return (uint16_t) *hw.port[BUTTONS];
	}
	return at == hw.map->ports + 0x300 && !hw.map->latch && mask & 0xFF ? capSoundVoices(now()) : 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE, data &= mask;
	if (at - hw.map->colors < COLOR_RAM) {
		uint16_t* const to = &board.shades[(at - hw.map->colors) / 2];
		*to = (uint16_t) ((*to & ~mask) | data);
	} else if (!(mask & 0xFF)) {
		return;
	} else if (hw.map->latch && at == hw.map->latch) {
		capSoundTo(now());
		capSoundWrite(0, (uint8_t) data);
	} else if (!hw.map->latch && at == hw.map->ports + 0x300) {
		capSoundChip(now(), 0, 0, (uint8_t) data);
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static void soundOut(uint16_t at, uint8_t data) {  // the Z80 has read the latch, and clears it
	(void) data;
	if (at == 0x1C0) {
		capSoundWrite(0, 0);
	}
}

// --- The picture ---

static struct ArcCell cell(unsigned data, unsigned from, unsigned clear) {
	static uint16_t pens[256];
	bool const turns = hw.map->latch;              // only the first one's tiles can be turned round
	for (unsigned i = 0; i < 256; i++) {
		pens[i] = i == clear ? ARC_CLEAR : (uint16_t) (from + i);
	}
	return (struct ArcCell) { turns ? data & (clear < 256 ? 0x3FFF : 0x1FFF) : data, pens, turns && data & 0x4000, turns && data & 0x8000 };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cell(board.back[row * 64 + column], 0, 256);
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return cell(board.front[row * 128 + column], 256, 255);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.back, 64, 32, LEFT, TOP, false, false, backCell);
	arcMap(&canvas, &hw.front, 128, 64, LEFT, TOP, false, false, frontCell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	board.clock.rest = rest % BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	capSoundLoaded();
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.back);
	memset(&hw, 0, sizeof(hw));
}

// Eight bits to a dot: every other dot from the second half of the ROMs, or all in their order, but by columns in the first board's quarters
static bool tilesLoad(struct ArcTiles* to, const struct ArcMemory* from, unsigned edge) {
	bool const halves = !hw.map->latch;
	struct ArcLayout l = { (uint8_t) edge, (uint8_t) edge, 8, 0, edge * edge * (halves ? 4 : 8), { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0 }, { 0 } };
	uint32_t const half = from ? from->size * 4 : 0;
	l.count = from ? from->size / (edge * edge) : 0;
	for (unsigned i = 0; i < edge; i++) {
		l.x[i] = halves ? i / 2 * 8 + (i & 1) * half : i * 8, l.y[i] = i * edge * (halves ? 4 : 8);
	}
	return l.count && arcTilesLoad(to, from, &l);
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const voices = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(maps) / sizeof(maps[0]); i++) {
		hw.map = !strcmp(arcGame.set->machine, maps[i].machine) ? &maps[i] : hw.map;
	}
	if (!hw.map || !program || program->size < 0x40000 || !voices || voices->size < 0x40000 || (hw.map->latch && (!sound || sound->size < 0x8000))
			|| !tilesLoad(&hw.front, arcMemory("fgtiles"), 4) || !tilesLoad(&hw.back, arcMemory("bgtiles"), 8)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[SWITCHES] = arcPort("DSW"), hw.port[BUTTONS] = arcPort(hw.map->latch ? "INPUTS" : "P1_P2");
	if (hw.map->latch) {
		hw.wiring = (struct CapSoundWiring) {
			.chips = CAPSOUND_OPN, .hertz = 3579545, .chipHertz = 3579545, .programEnd = 0x7FFF, .ram = 0xF800, .latches = 1, .latch = { 0x100 }, .chip = { 0x170 },
			.ports = true, .every = 3579545, .of = 60, .fm = 0.60, .psg = 0.60, .oki = 0.60, .also = 0x180, .okiHertz = 792000,
			.voices = { voices->data, 0x40000, 0 }, .write = soundOut,
		};
	} else {
		hw.wiring = (struct CapSoundWiring) { .chips = CAPSOUND_OKI, .chipHertz = 894886, .oki = 0.47, .voices = { voices->data, 0x40000, 0 } };
	}
	capSoundWire(&board.sound, &hw.wiring, sound ? sound->data : NULL, BASE_HERTZ);
	arcWordsToHost(program->data, program->size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arc68kMap(&bus, 0x000000, (program->size < 0x80000 ? program->size : 0x80000) - 1, program->data, NULL);
	arc68kMap(&bus, hw.map->ram, hw.map->ram + RAM - 1, board.ram, board.ram);
	arc68kMap(&bus, hw.map->front, hw.map->front + hw.map->times * FRONT - 1, board.front, board.front);
	arc68kMap(&bus, hw.map->back, hw.map->back + hw.map->times * BACK - 1, board.back, board.back);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = capSoundRate();
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, hw.map->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.front, FRONT, hw.map->front };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.back, BACK, hw.map->back };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, COLOR_RAM, hw.map->colors };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	capSoundPower();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc68kIrq(&board.cpu, 1);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	arcSoundFinish(sums, capSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard gumboBoard = { "Min's and Oksan's boards", load, unload, power, frame, mode };
