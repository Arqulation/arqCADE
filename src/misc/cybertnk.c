/* Copyright (c) Angelo Salese, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's misc/cybertnk.cpp (LGPL-2.1-or-later). */

// Coreland's tank of 1988, whose two monitors stand side by side and show one picture: two 68000s that share a memory, three maps, a road made of lines,
// objects of any size, and a Z80 with two Y8950s, one for each side

#include "cybertnk.h"
#include "../tiles.h"
#include "../y8950.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 10000000, SOUND_HERTZ = 3579545,
	TURNS = 1000,                                  // in a frame, between the 68000s
	WIDTH = 512, HEIGHT = 224, MAPS = 3, COLUMNS = 128, ROWS = 32,
	RAM = 0x8000, OBJECTS = 0x1000, MAP = 0x2000, SHARED = 0x1000, SHADES = 0x8000, SECOND_RAM = 0x4000, ROAD = 0x1000, SOUND_RAM = 0x2000,
	COLORS = 0x4000, ROAD_COLORS = 0x1000, MAP_COLORS = 0x1400, ROAD_LINES = 512, OBJECT_ROM = 0x200000,
};
enum Port { DSW1, DSW2, IN0, IN1, PORTS };
enum { MAIN, SECOND, CPUS };

static struct {
	struct Arc68k cpu[CPUS];
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock;
	struct Y8950 chip[2];
	uint16_t ram[RAM / 2], objects[OBJECTS / 2], maps[MAPS][MAP / 2], shared[SHARED / 2], shades[SHADES / 2];
	uint16_t secondRam[SECOND_RAM / 2], road[ROAD / 2];
	uint16_t scroll[MAPS][4];
	uint8_t soundRam[SOUND_RAM];
	uint8_t latch, waiting;                        // for the Z80
	uint8_t input;                                 // which of the four controls is read
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t *port[PORTS], *control[4];
	const uint8_t *road, *objects, *samples[2];
	struct ArcTiles tiles[MAPS];
	uint16_t pens[MAPS][64][16];
} hw;
static struct Arc68kBus bus[CPUS];
static struct ArcZ80Bus soundBus;
static struct ArcStream fm[2];

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The sound ---

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void chipTo(unsigned n, int64_t clock) {    // (on the Z80's clock)
	y8950To(&board.chip[n], hw.samples[n], clock, &fm[n]);
}

static uint8_t soundRead(uint16_t at) {
	if (at == 0xA001) {
		board.waiting = 0, board.sound.irq = 0;
		return board.latch;
	} else if (at == 0xA000 || (at & 0xFFFE) == 0xC000) {
		unsigned const n = at >> 14 & 1;
		chipTo(n, arcZ80Now());
		return y8950Read(&board.chip[n], hw.samples[n], at & 1);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0xA000 || (at & 0xFFFE) == 0xC000) {
		unsigned const n = at >> 14 & 1;
		chipTo(n, arcZ80Now());
		y8950Write(&board.chip[n], hw.samples[n], at & 1, data);
	}
}

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The 68000s' buses ---

static uint16_t* scrollOf(uint32_t at) {           // three words for each map
	static uint32_t const from[MAPS] = { 0x110040, 0x110048, 0x110080 };
	for (unsigned n = 0; n < MAPS; n++) {
		if (at - from[n] < 6) {
			return &board.scroll[n][(at - from[n]) / 2];
		}
	}
	return NULL;
}

static uint16_t mainRead(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	const uint16_t* const scroll = scrollOf(at);
	if (scroll) {
		return *scroll;
	}
	switch (at) {
	case 0x110002: return (uint16_t) *hw.port[DSW1];
	case 0x110006: return (uint16_t) *hw.port[IN0];
	case 0x110008: return (uint16_t) *hw.port[IN1];
	case 0x11000A: return (uint16_t) *hw.port[DSW2];
	case 0x1100D4: return *hw.control[board.input] & 0xFF;
	default: return 0;
	}
}

static void mainWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	uint16_t* const scroll = scrollOf(at);
	if (scroll) {
		*scroll = (uint16_t) ((*scroll & ~mask) | (data & mask));
	} else if (!(mask & 0xFF)) {
		return;
	} else if (at == 0x110000) {
		soundTo(now());
		board.latch = (uint8_t) data;
		board.sound.irq |= !board.waiting, board.waiting = 1;
	} else if (at == 0x110006) {
		board.input = data >> 5 & 3;
	} else if (at == 0x11000C) {
		arc68kIrq(&board.cpu[MAIN], 0);
	}
}

static uint16_t secondRead(uint32_t at, uint16_t mask) {
	(void) at, (void) mask;
	return 0;
}

static void secondWrite(uint32_t at, uint16_t data, uint16_t mask) {
	(void) at, (void) data, (void) mask;
}

static void secondTaken(int level) {
	(void) level;
	arc68kIrq(&board.cpu[SECOND], 0);
}

// --- The picture ---

static unsigned shown;

static struct ArcCell cell(unsigned column, unsigned row) {
	unsigned const word = board.maps[shown][row * COLUMNS + column];
	return (struct ArcCell) { word & 0x1FFF, hw.pens[shown][word >> 13 | (word >> 7 & 0x38)], false, false };
}

static void mapDraw(struct ArcCanvas* canvas, unsigned n) {
	bool const moves = n;                          // (the first stands still)
	shown = n;
	arcMap(canvas, &hw.tiles[n], COLUMNS, ROWS, moves ? board.scroll[n][0] & (COLUMNS * 8 - 1) : 0, moves ? board.scroll[n][2] & (ROWS * 8 - 1) : 0, false, false, cell);
}

// Each line of the picture has a line of 1024 dots, which lies behind the maps or before them.
static void roadDraw(uint16_t* dots, unsigned front) {
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint16_t* const r = &board.road[y * 4];
		const uint8_t* const line = hw.road + r[2] % ROAD_LINES * 512;
		unsigned const pens = ROAD_COLORS + (r[1] & 0x3F) * 16;
		if ((r[1] & 0x80) != front || r[0] >= 1024) {
			continue;
		}
		unsigned const first = r[0] & ~7u, inside = r[0] & 7, count = 1024u - r[0] < WIDTH ? 1024u - r[0] : WIDTH;
		uint16_t room[WIDTH + 16];                 // 0 for a clear dot
		for (unsigned at = 0; at < inside + count; at += 8) {
			Dots const eight = dotsOf(dotsInOrder(line + (first + at) / 2), false);
			dotsStore(room + at, (Dots) (eight != 0) & (eight | (uint16_t) pens));
		}
		uint16_t* const to = dots + y * WIDTH;
		unsigned x = 0;
		for (; x + 8 <= count; x += 8) {
			Dots const eight = dotsLoad(room + inside + x);
			dotsStore(to + x, dotsPick((Dots) (eight != 0), eight, dotsLoad(to + x)));
		}
		for (; x < count; x++) {
			to[x] = room[inside + x] ? room[inside + x] : to[x];
		}
	}
}

// An object's zoom leaves out dots or shows them again, in the same places on each of its lines: which of a group of eight dots goes where
struct Steps {
	unsigned count;                                // of the groups that are seen
	uint16_t end[16];                              // each group's: its last step's place, and one
	struct { uint16_t x; uint8_t shift; } step[128 + 512 + WIDTH + 8];
};

static void stepsMake(struct Steps* s, unsigned dots, int x, unsigned size, bool flip) {
	unsigned rest = 0, n = 0;
	s->count = 0;
	for (unsigned i = 0; i < dots && x < WIDTH;) {
		if (x >= 0) {
			s->step[n].x = (uint16_t) x, s->step[n].shift = (uint8_t) (8 * ((flip ? 7 - i : i) & 7)), n++;
		}
		s->count = i / 8 + 1, s->end[i / 8] = (uint16_t) n;
		rest += size;
		if (rest >= 0x100) {
			x++, rest -= 0x100;
		} else {
			i++, x += rest >> 7, rest &= 0x7F;
		}
	}
}

static void objectLine(uint16_t* out, uint32_t from, unsigned groups, const struct Steps* s, bool flip, unsigned pens) {
	for (unsigned g = 0, n = 0; g < s->count; n = s->end[g++]) {
		const uint8_t* const at = hw.objects + (from + (flip ? groups - 1 - g : g)) % (OBJECT_ROM / 4) * 4;
		uint32_t const pairs = at[0] | (uint32_t) at[1] << 8 | (uint32_t) at[2] << 16 | (uint32_t) at[3] << 24;
		if (!pairs) {
			continue;
		}
		uint64_t const eight = (pairs >> 4 & 0x0F0F0F0F) | (uint64_t) (pairs & 0x0F0F0F0F) << 32;
		for (unsigned i = n; i < s->end[g]; i++) {
			unsigned const dot = eight >> s->step[i].shift & 15;
			out[s->step[i].x] = dot ? (uint16_t) (pens | dot) : out[s->step[i].x];
		}
	}
}

static void objectsDraw(uint16_t* dots) {
	static struct Steps steps;
	for (const uint16_t* o = board.objects; o < board.objects + OBJECTS / 2; o += 8) {
		int const left = (int) (o[5] & 0x3FF) - (int) (o[5] & 0x200) * 2, high = (o[4] & 0xFF) + 1;
		int y = (int) (o[2] & 0x1FF) - (int) (o[2] & 0x100) * 2;
		uint32_t from = (o[0] & 7u) << 16 | o[1];
		unsigned const groups = (o[6] & 15) + 1u, size = o[6] >> 8;
		unsigned rest = 0;
		if (o[0] & 8) {
			stepsMake(&steps, groups * 8, left, size, o[5] & 0x8000);
		}
		for (int line = 0; o[0] & 8 && line < high && y < HEIGHT;) {
			if (y >= 0) {
				objectLine(dots + y * WIDTH, from, groups, &steps, o[5] & 0x8000, (o[0] >> 8) << 4);
			}
			rest += size;
			if (rest >= 0x100) {
				y++, rest -= 0x100;
			} else {
				line++, from += groups, y += rest >> 7, rest &= 0x7F;
			}
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	static uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, COLORS);
	roadDraw(dots, 0);
	mapDraw(&canvas, 2);
	mapDraw(&canvas, 1);
	roadDraw(dots, 0x80);
	objectsDraw(dots);
	mapDraw(&canvas, 0);
	for (unsigned i = 0; i < COLORS / 2; i++) {    // (nothing shows the other half: there is one for each monitor, and both are the same)
		unsigned const raw = board.shades[i], b = raw >> 10 & 31, g = raw >> 5 & 31, r = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	uint64_t const rests[2] = { board.clock.rest, board.soundClock.rest };
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.soundClock, SOUND_HERTZ, BASE_HERTZ);
	board.clock.rest = rests[0] % board.clock.base, board.soundClock.rest = rests[1] % board.soundClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	for (unsigned n = 0; n < 2; n++) {
		arc68kLoaded(&board.cpu[n]);
		y8950Loaded(&board.chip[n]);
		arcStreamLoaded(&fm[n]);
	}
	arcZ80Loaded(&board.sound);
	board.input &= 3, board.late &= 1, board.waiting &= 1;
}

static void unload(void) {
	for (unsigned n = 0; n < MAPS; n++) {
		arcTilesFree(&hw.tiles[n]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW1", "DSW2", "IN0", "IN1" };
	static const char* const controls[4] = { "TRAVERSE", "ELEVATE", "ACCEL", "HANDLE" };
	static const char* const maps[MAPS] = { "tilemap0_gfx", "tilemap1_gfx", "tilemap2_gfx" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("slave"), *const sound = arcMemory("audiocpu");
	const struct ArcMemory *const road = arcMemory("road_data"), *const objects = arcMemory("spr_gfx"), *const samples[2] = { arcMemory("ym1"), arcMemory("ym2") };
	memset(&hw, 0, sizeof(hw));
	bool good = program && program->size >= 0x40000 && second && second->size >= 0x20000 && sound && sound->size >= 0x8000 && road && road->size >= ROAD_LINES * 512
			&& objects && objects->size >= OBJECT_ROM && samples[0] && samples[0]->size >= Y8950_MEMORY && samples[1] && samples[1]->size >= Y8950_MEMORY;
	for (unsigned n = 0; n < MAPS && good; n++) {
		const struct ArcMemory* const m = arcMemory(maps[n]);
		uint32_t const part = m ? m->size * 2 : 0;     // a quarter, in bits
		struct ArcLayout const layout = { 8, 8, 4, part / 64, 64, { part * 3, part, part * 2, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
		good = part && arcTilesLoad(&hw.tiles[n], m, &layout);
		for (unsigned i = 0; i < 64 * 16; i++) {
			hw.pens[n][i / 16][i % 16] = i % 16 ? (uint16_t) (MAP_COLORS + n * 0x400 + i) : ARC_CLEAR;
		}
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
		hw.control[i] = arcPort(controls[i]);
	}
	hw.road = road->data, hw.objects = objects->data, hw.samples[0] = samples[0]->data, hw.samples[1] = samples[1]->data;
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(second->data, second->size);

	memset(bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite;
	arc68kMap(&bus[MAIN], 0x000000, 0x03FFFF, program->data, NULL);
	arc68kMap(&bus[MAIN], 0x080000, 0x087FFF, board.ram, board.ram);
	arc68kMap(&bus[MAIN], 0x0A0000, 0x0A0FFF, board.objects, board.objects);
	for (unsigned n = 0; n < MAPS; n++) {
		arc68kMap(&bus[MAIN], 0x0C0000 + n * 0x4000, 0x0C0000 + n * 0x4000 + MAP - 1, board.maps[n], board.maps[n]);
	}
	arc68kMap(&bus[MAIN], 0x0E0000, 0x0E0FFF, board.shared, board.shared);
	arc68kMap(&bus[MAIN], 0x100000, 0x107FFF, board.shades, board.shades);
	bus[SECOND].readOther = secondRead, bus[SECOND].writeOther = secondWrite, bus[SECOND].acknowledge = secondTaken;
	arc68kMap(&bus[SECOND], 0x000000, 0x01FFFF, second->data, NULL);
	arc68kMap(&bus[SECOND], 0x080000, 0x083FFF, board.secondRam, board.secondRam);
	arc68kMap(&bus[SECOND], 0x0C0000, 0x0C0FFF, board.road, board.road);
	arc68kMap(&bus[SECOND], 0x100000, 0x100FFF, board.shared, board.shared);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x9FFF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) SOUND_HERTZ / Y8950_SAMPLE;
	arcOutput.aspect = 8.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0x080000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.maps, MAPS * MAP, 0x0C0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, 0x0A0000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.shades, SHADES, 0x100000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.road, ROAD, 0x0C0000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.shared, SHARED, 0x0E0000 };
	arcWatched[6] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm[0]);
	arcStreamPart(&fm[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned n = 0; n < 2; n++) {
		arc68kPower(&board.cpu[n], &bus[n]);
		y8950Power(&board.chip[n]);
		arcStreamSet(&fm[n], arcOutput.soundRate, arcOutput.soundRate, 1.0);
	}
	arcZ80Power(&board.sound);
	board.sound.vector = 0xFF;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sides[2][2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc68kIrq(&board.cpu[MAIN], 1);
		arc68kIrq(&board.cpu[SECOND], 3);
	}
	board.late = 0;
	for (unsigned turn = 1; turn <= TURNS; turn++) {
		int64_t const until = arcCycles(&board.clock, (uint64_t) turn * (TICKS_FRAME / TURNS));
		arc68kRun(&board.cpu[MAIN], &bus[MAIN], until);
		arc68kRun(&board.cpu[SECOND], &bus[SECOND], until);
	}
	soundTo(TICKS_FRAME);
	show();
	int64_t const cycles = arcClockFrame(&board.clock, TICKS_FRAME), passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	chipTo(0, passed);
	chipTo(1, passed);
	unsigned const n = fm[0].count - 1;
	memset(sides, 0, sizeof(sides));
	arcStreamMix(&fm[0], sides[0], n);
	arcStreamMix(&fm[1], sides[1], n);
	for (unsigned i = 0; i < n; i++) {
		sides[0][2 * i + 1] = sides[1][2 * i + 1];
	}
	arcSoundFinish(sides[0], n);
	for (unsigned i = 0; i < 2; i++) {
		arc68kFrame(&board.cpu[i], cycles);
		y8950Frame(&board.chip[i], passed);
	}
	arcZ80Frame(&board.sound, passed);
}

static void mode(void) {
}

const struct ArcBoard cybertnkBoard = { "Coreland's tank with two monitors", load, unload, power, frame, mode };
