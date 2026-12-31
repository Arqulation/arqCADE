/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/cischeat.cpp, jaleco_road.cpp and jaleco_zoomspr.cpp (BSD-3-Clause). */

// Jaleco's driving games of 1989 to 1993: a 68000 for the game, one for each of two roads, one for the sound and on the last two boards one more for what
// is linked to them. The picture has three of the Mega System's maps (jalmaps.h), sprites that change their size (jalbodies.h), and the roads: every line
// of the screen shows any line of a picture of 1,024 dots, moved, and on the later boards also wider or narrower. Roads and sprites have numbers from 0
// to 7 that say what lies in front.

#include "cischeat.h"
#include "../simd.h"
#include "../ym2151.h"
#include "jalbodies.h"
#include "jalgate.h"
#include "jalmaps.h"
#include "msm6295.h"

#include <stdio.h>
#include <string.h>

enum {
	LINE = 1000, LINES = 256, TICKS_FRAME = LINES * LINE, HERTZ = 60 * TICKS_FRAME,  // (60 Hz and the blank's length are guesses of MAME's)
	BLANK = 38400, SLICES = 4,                                                       // ticks; slices of a line in which the processors take turns
	WIDTH = 256, TOP = 16, LAYERS = 3, ROADS = 2,
	SOUND_HERTZ = 6000000, IO_HERTZ = 10000000, FM_HERTZ = 3500000, OKI_HERTZ = 4000000,
	WORK = 0x8000, SHARED = 0x4000, COLORS = 0x4000, ROAD_RAM = 0x800, ROAD_WORK = 0x2000, SOUND_RAM = 0x10000, LINK = 0x400,  // words
	ROAD_LINE = 512, ROAD_TILE = 64, SAMPLES = 0x40000,                              // bytes, dots, bytes
};
enum Kind { BIG, CISCO, STAR, STAR_2, PILOT };
enum Part { MAIN, ROAD_0, ROAD_1, SOUND, IO, PARTS };
enum Port { IN0, IN1, IN2, IN3, IN4, IN5, IN6, PEDAL, COMMON, MUX_1, MUX_2, X_1, Y_1, X_2, Y_2, PORTS };
enum { RESETS = 1, ASKS = 2 };                                                       // what the main 68000 has stopped for

static const struct Machine {
	const char* name;
	uint8_t kind, gate, colorBits;
	uint32_t hertz;                  // of the main 68000 and the roads'
	int height;
	uint16_t maps[LAYERS], roads[ROADS], bodies, palettes, behind;  // the first colors, how many palettes the sprites have, and the color where nothing is
} machines[] = {
	{ "bigrun_d65006", BIG, JAL_D65006, 4, 10000000, 224, { 0x700, 0xB00, 0x1B00 }, { 0x1000, 0xC00 }, 0x1400, 64, 0x1000 },
	{ "cischeat", CISCO, JAL_GS88000, 5, 10000000, 216, { 0xE00, 0x1600, 0x3600 }, { 0x1C00, 0x2400 }, 0x2800, 128, 0 },
	{ "f1gpstar", STAR, JAL_PLAIN, 4, 12000000, 224, { 0xF00, 0x1700, 0x3700 }, { 0x1C00, 0x2400 }, 0x2800, 128, 0 },
	{ "f1gpstr2", STAR_2, JAL_PLAIN, 4, 12000000, 224, { 0xF00, 0x1700, 0x3700 }, { 0x1C00, 0x2400 }, 0x2800, 128, 0 },
	{ "wildplt", PILOT, JAL_PLAIN, 4, 12000000, 224, { 0xF00, 0x1700, 0x3700 }, { 0x1C00, 0x2400 }, 0x2800, 128, 0 },
};

static struct {
	struct Processor {
		struct Arc68k cpu;
		struct ArcClock clock;
		uint8_t asks, spare[7];      // the levels that are asked for, a bit each
	} parts[PARTS];
	struct Ym2151 fm;
	struct ArcClock fmClock, okiClock;
	struct Msm6295 oki[2];
	int64_t okiAt;                   // the clocks up to which they have played
	struct JalMap maps[LAYERS];
	uint16_t more[LAYERS][JAL_MAP];  // the upper halves of the maps' RAMs, that no map shows
	uint16_t work[WORK], shared[ROADS][SHARED], palette[COLORS], link[LINK];
	uint16_t roads[ROADS][ROAD_RAM], roadWork[ROADS][ROAD_WORK];
	uint16_t soundRam[SOUND_RAM], ioRam[ROAD_WORK], ioShared[ROAD_RAM], bodies[JAL_BODY_WORDS];
	struct JalGate gate;
	uint16_t latch, answer, comms, ready, copies, select, mux, toIo;
	uint8_t bank[2];                 // of the samples
	uint8_t chipAsks, stops, odd, late;
	uint8_t spare[2];
} board;
static struct {
	const struct Machine* machine;
	unsigned parts;
	const uint32_t* port[PORTS];
	uint16_t* sound;                 // its program
	struct JalMapWires maps[LAYERS];
	struct JalBodyWires bodies;
	const struct ArcMemory *roads[ROADS], *samples[2];
} hw;
static struct Arc68kBus buses[PARTS];
static struct ArcStream fm, spoken[2];
static uint32_t hues[2 * COLORS];    // and those in the shadow
static uint16_t dots[LINES][WIDTH];
static unsigned running;             // the processor that is

static void put(uint16_t* word, uint16_t data, uint16_t mask) {
	*word = (uint16_t) ((*word & ~mask) | (data & mask));
}

static uint16_t input(enum Port port) {
	return (uint16_t) *hw.port[port];
}

// --- The picture ---

static void hueSet(unsigned at) {
	unsigned const c = board.palette[at];
	unsigned const red = (c >> 11 & 30) | (c >> 3 & 1), green = (c >> 7 & 30) | (c >> 2 & 1), blue = (c >> 3 & 30) | (c >> 1 & 1);
	unsigned const r = red << 3 | red >> 2, g = green << 3 | green >> 2, b = blue << 3 | blue >> 2;
	hues[at] = r << 16 | g << 8 | b;
	hues[at + COLORS] = r * 3 / 5 << 16 | g * 3 / 5 << 8 | b * 3 / 5;
}

static inline void roadDot(uint16_t* to, const uint8_t* line, unsigned at, unsigned color, bool over) {
	unsigned const dot = line[at >> 1] >> (at & 1 ? 0 : 4) & 15;
	if (!over || dot != JAL_CLEAR) {
		*to = (uint16_t) (color + dot);
	}
}

static void roadPlain(uint16_t* to, const uint8_t* line, unsigned at, unsigned color, bool over) {  // the first boards', a dot for a dot
	uint16_t room[WIDTH + 16];
	unsigned const first = at & (ROAD_LINE * 2 - 8), inside = at & 7;
	for (unsigned x = 0; x < WIDTH + 8; x += 8) {
		dotsStore(room + x, dotsOf(dotsInOrder(line + ((first + x) & (ROAD_LINE * 2 - 1)) / 2), false) + (uint16_t) color);
	}
	if (!over) {
		memcpy(to, room + inside, WIDTH * sizeof(*to));
		return;
	}
	for (unsigned x = 0; x < WIDTH; x += 8) {  // (a color is a multiple of 16)
		Dots const eight = dotsLoad(room + inside + x);
		dotsStore(to + x, dotsPick((Dots) ((eight & 15) != JAL_CLEAR), eight, dotsLoad(to + x)));
	}
}

static void roadWide(uint16_t* to, const uint8_t* line, const uint16_t* r, unsigned color, bool over) {  // the later boards', made wider or narrower
	int const scale = (int) (((r[1] & 0x3FF) + 1) << 7), tile = scale * ROAD_TILE;                        // in 65536ths; it stays in its middle
	int const width = ((scale + 1024) * ROAD_TILE + 0x8000) >> 16;                                        // (tiles of 64 dots, that leave no gap)
	int at = (1024 - (r[0] & 2047)) * 65536 - 512 * scale;
	if (width < 1) {
		return;
	}
	int const step = (ROAD_TILE << 16) / width, last = arcMameLike ? (WIDTH - 1) << 16 : (WIDTH << 16) - 1;  // (MAME leaves out a tile that begins within the last dot)
	for (unsigned i = 0; i < ROAD_LINE * 2 / ROAD_TILE && at <= last; i++, at += tile) {
		int const left = at >> 16;
		for (int x = left < 0 ? -left : 0; x < width && left + x < WIDTH; x++) {
			roadDot(&to[left + x], line, i * ROAD_TILE + (unsigned) (x * step >> 16), color, over);
		}
	}
}

static void roadDraw(unsigned which, unsigned from, unsigned to, bool over) {     // the lines with these numbers
	const struct ArcMemory* const rom = hw.roads[which];
	unsigned const lines = (unsigned) (rom->size / ROAD_LINE), first = hw.machine->roads[which];
	bool const wide = hw.machine->kind >= STAR;
	for (int y = TOP; y < TOP + hw.machine->height; y++) {
		const uint16_t* const r = board.roads[which] + y * 4;
		unsigned const number = wide ? r[0] >> 12 & 7 : r[2] >> 8 & 7;
		if (number < from || number > to) {
			continue;
		}
		const uint8_t* const line = rom->data + (size_t) (r[wide ? 3 : 0] % lines) * ROAD_LINE;
		unsigned const color = first + (wide ? r[2] >> 8 & 63u : r[2] & 63u) * 16;
		if (wide) {
			roadWide(dots[y], line, r, color, over);
		} else {
			roadPlain(dots[y], line, r[1] & 1023, color, over);
		}
	}
}

static void roadsDraw(unsigned from, unsigned to, bool bottom) {  // both; bottom: nothing lies below the first
	unsigned const first = hw.machine->kind >= STAR;
	roadDraw(first, from, to, !bottom);
	roadDraw(first ^ 1, from, to, true);
}

static void mapDraw(unsigned l) {
	uint16_t row[WIDTH];
	for (unsigned y = TOP; y < TOP + (unsigned) hw.machine->height; y++) {
		jalMapLine(&board.maps[l], &hw.maps[l], y, row, WIDTH);
		for (unsigned x = 0; x < WIDTH; x += 8) {
			Dots const dot = dotsLoad(row + x);
			dotsStore(dots[y] + x, dotsPick((Dots) ((dot & 15) != JAL_CLEAR), dot + (uint16_t) hw.machine->maps[l], dotsLoad(dots[y] + x)));
		}
	}
}

static void bodiesDraw(unsigned from, unsigned to) {
	const uint16_t* const list = hw.machine->kind == PILOT ? board.bodies : board.work + 0x4000;
	jalBodies(dots[0], TOP, TOP + hw.machine->height, list, &hw.bodies, from, to);
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned y = 0; y < LINES; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			dots[y][x] = hw.machine->behind;
		}
	}
	switch (hw.machine->kind) {
	case BIG:
		for (unsigned i = 7; i < 8; i--) {                       // (a sprite lies in front of the road of its number and of the next)
			if (i == 3) {
				mapDraw(0), mapDraw(1);
			}
			roadsDraw(i, i, i == 7);
			bodiesDraw(i, i + 1);
		}
		mapDraw(2);
		break;
	case CISCO:
		roadsDraw(5, 7, true);
		mapDraw(0), mapDraw(1);
		bodiesDraw(3, 7);
		roadsDraw(1, 4, false);
		bodiesDraw(2, 2);
		roadsDraw(0, 0, false);
		bodiesDraw(0, 1);
		mapDraw(2);
		break;
	default:
		roadsDraw(6, 7, true);
		mapDraw(0), mapDraw(1);
		roadsDraw(1, 5, false);
		bodiesDraw(2, 7);
		roadsDraw(0, 0, false);
		bodiesDraw(1, 1);
		mapDraw(2);
		bodiesDraw(0, 0);
		break;
	}
	for (int y = 0; y < hw.machine->height; y++) {
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hues[dots[y + TOP][x]];
		}
	}
}

// --- The interrupts ---

static void askSet(unsigned part) {
	int level = 7;
	while (level && !(board.parts[part].asks >> level & 1)) {
		level--;
	}
	arc68kIrq(&board.parts[part].cpu, level);
}

static void ask(unsigned part, int level) {                      // it is kept until the processor takes it
	board.parts[part].asks |= (uint8_t) (1 << level);
	askSet(part);
}

static void taken(int level) {
	board.parts[running].asks &= (uint8_t) ~(1 << level);
	askSet(running);
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.parts[running].clock, arc68kNow());
}

// --- The main 68000's bus ---

static uint16_t selected(void) {
	uint16_t const from = board.select & 3;
	switch (hw.machine->kind) {
	case BIG: return from == 0 ? input(IN6) : from == 3 ? input(PEDAL) : 0xFFFF;  // (between them the seat's places)
	case CISCO: return from == 0 ? input(IN6) : 0xFFFF;
	case PILOT:
		return board.select == 1 ? (uint16_t) (input(Y_2) | input(X_2) << 8) : board.select == 2 ? (uint16_t) (input(Y_1) | input(X_1) << 8) : 0xFFFF;
	default: return (uint16_t) ((input(PEDAL) & 0xFF) | (input(IN5) & 0xFF) << 8);
	}
}

static uint16_t portRead(unsigned at) {
	unsigned const kind = hw.machine->kind;
	bool const old = kind == BIG || kind == CISCO, pilot = kind == PILOT;
	switch (at) {
	case 0x00: return input(pilot ? IN0 : IN1);
	case 0x02: return old ? input(IN2) : 0;
	case 0x04: return old ? input(IN3) : !pilot ? input(IN2) : input(COMMON) & (board.mux == 4 ? input(MUX_1) : board.mux == 8 ? input(MUX_2) : 0xFFFF);
	case 0x06: return old ? input(IN4) : pilot ? 0 : input(IN3);
	case 0x08: return kind == CISCO ? 0 : board.answer;
	case 0x0C: return old || pilot ? 0 : input(IN4);
	case 0x10: return selected();
	case 0x18: return kind < STAR_2 ? 0 : board.ready & 1 ? 0xFF : 0xF0;
	default: return 0;
	}
}

static void toIo(uint16_t data) {                                // two of its bits ask the last 68000 as they fall
	uint16_t const fell = board.toIo & ~data;
	board.toIo = data;
	if (fell & 6) {
		board.parts[IO].asks |= (uint8_t) ((fell & 4 ? 1 << 4 : 0) | (fell & 2 ? 1 << 2 : 0));
		board.stops |= ASKS;
		arc68kStop();
	}
}

static void soundAsk(void) {
	board.parts[SOUND].asks |= 1 << 4;
	board.stops |= ASKS;
	arc68kStop();
}

static void portWrite(unsigned at, uint16_t data, uint16_t mask) {
	unsigned const kind = hw.machine->kind;
	switch (at) {
	case 0x00:
		if (kind >= STAR_2 && mask & 0x00FF) {
			toIo(data & 0xFF);
		}
		break;
	case 0x04: board.mux = kind == PILOT ? data & 12 : board.mux; break;
	case 0x08: board.latch = kind >= STAR ? data : board.latch; break;
	case 0x0A: board.latch = kind < STAR ? data : board.latch; break;
	case 0x0C:
		if (kind == PILOT) {
			if (data & ~board.copies & 0x2000) {
				memcpy(board.bodies, board.work + 0x4000, sizeof(board.bodies));
			}
			put(&board.copies, data, mask);
		}
		break;
	case 0x10: board.select = data; break;
	case 0x12: board.select = kind == BIG ? (uint16_t) (data + 1) : board.select; break;
	case 0x18:
		if (kind >= STAR) {
			soundAsk();
		}
		break;
	default: break;
	}
}

static uint16_t* scroll(unsigned at) {                           // the maps' registers, at 0, 8 and 100h
	unsigned const l = at < 6 ? 0 : at >= 8 && at < 14 ? 1 : at >= 0x100 && at < 0x106 ? 2 : LAYERS;
	return l < LAYERS ? &board.maps[l].scroll[at >> 1 & 3] : NULL;
}

static uint16_t readMain(uint32_t address, uint16_t mask) {
	(void) mask;
	unsigned const page = address >> 12, at = address & 0xFFE;
	if (page == 0x80) {
		return portRead(at);
	} else if (page == 0x82) {
		const uint16_t* const s = scroll(at);
		return s ? *s : at == 0x200 && hw.machine->kind < STAR ? input(IN5) : at == 0x300 && hw.machine->kind == CISCO ? board.answer : 0;
	} else if (page == (hw.machine->kind == BIG ? 0x84u : 0x88u) && at < 2 * LINK) {
		return board.link[at / 2];
	}
	return 0;
}

static void writeMain(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const page = address >> 12, at = address & 0xFFE;
	if (page == 0x80) {
		portWrite(at, data, mask);
	} else if (page == 0x82) {
		uint16_t* const s = scroll(at);
		if (s) {
			put(s, data, mask);
		} else if (at == 0x300 && hw.machine->kind == CISCO) {
			board.latch = data;
			soundAsk();
		} else if (at == 0x308) {
			board.comms = data;
			board.stops |= RESETS;
			arc68kStop();
		}
	} else if (page >= (hw.machine->kind == BIG ? 0x9Cu : 0xB8u) && page < 0xC0) {
		unsigned const color = address >> 1 & (hw.machine->kind == BIG ? COLORS / 2 - 1 : COLORS - 1);
		put(&board.palette[color], data, mask);
		hueSet(color);
	} else if (page == (hw.machine->kind == BIG ? 0x84u : 0x88u) && at < 2 * LINK) {
		put(&board.link[at / 2], data, mask);
	}
}

static uint16_t readNothing(uint32_t address, uint16_t mask) {
	(void) address, (void) mask;
	return 0;
}

static void writeNothing(uint32_t address, uint16_t data, uint16_t mask) {
	(void) address, (void) data, (void) mask;
}

static void writeIo(uint32_t address, uint16_t data, uint16_t mask) {
	if ((address & ~1u) == 0x100000) {
		put(&board.ready, data, mask);
	}
}

// --- The sound ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) racerOki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a) + board.bank[(s) - board.oki] * SAMPLES)
#include "msm6295.inc"

static int64_t fmNow(uint64_t ticks) {
	return arcCycles(&board.fmClock, ticks);
}

static void okiTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.okiClock, ticks), each = racerOkiDivider(&board.oki[0]);
	for (; board.okiAt + each <= until; board.okiAt += each) {
		for (unsigned i = 0; i < 2; i++) {
			int32_t level = 0;
			if (!racerOkiRun(hw.samples[i], &board.oki[i], &level, 1)) {
				level = 0;
			}
			arcStreamAdd(&spoken[i], level, level);
		}
	}
}

static void chipLine(int64_t clock) {                            // the edge of its interrupt is kept
	bool const on = ym2151Irq(&board.fm, clock);
	if (on && !board.chipAsks) {
		ask(SOUND, 4);
	}
	board.chipAsks = on;
}

static uint8_t chipRead(unsigned port) {
	int64_t const now = fmNow(nowTicks());
	ym2151To(&board.fm, now, &fm);
	uint8_t const data = ym2151Read(&board.fm, port, now);
	chipLine(now);
	return data;
}

static void chipWrite(unsigned port, uint8_t data) {
	int64_t const now = fmNow(nowTicks());
	ym2151To(&board.fm, now, &fm);
	ym2151Write(&board.fm, port, data);
	chipLine(now);
	arc68kStop();                                                // (its timers may ask earlier now)
}

static void soundMap(void) {
	arc68kMap(&buses[SOUND], 0, JAL_GATED - 1, hw.sound, NULL);
	if (board.gate.answers) {
		buses[SOUND].read[jalGatePlace(&board.gate) >> ARC_68K_PAGE] = NULL;
	}
}

static uint16_t readSound(uint32_t address, uint16_t mask) {
	(void) mask;
	unsigned const kind = hw.machine->kind, at = address & 0xFFFE;
	switch (address >> 16) {
	case 0x0: case 0x1: case 0x2: case 0x3: {
		uint16_t data = hw.sound[address >> 1];
		jalGateRead(&board.gate, hw.machine->gate, address, &data);
		return data;
	}
	case 0x4: return kind == BIG && !at ? board.latch : 0;
	case 0x6: return kind != BIG && at == (kind == STAR ? 0u : 4u) ? board.latch : 0;
	case 0x8: return at < 4 ? chipRead(at >> 1) : 0;
	case 0xA: case 0xC:
		okiTo(nowTicks());
		return at < 4 ? racerOkiRead(&board.oki[address >> 16 == 0xC]) : 0;
	default: return 0;
	}
}

static void bankSet(unsigned which, unsigned bank) {
	okiTo(nowTicks());
	board.bank[which] = bank & 1;
}

static void writeSound(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const kind = hw.machine->kind, at = address & 0xFFFE;
	bool const low = mask & 0x00FF;
	switch (address >> 16) {
	case 0x2:
		if (jalGateWrite(&board.gate, hw.machine->gate, address, data, mask)) {
			soundMap();
		}
		break;
	case 0x4:
		if (low && kind == BIG && !at) {
			bankSet(0, data), bankSet(1, data >> 4);
		} else if (low && kind != BIG && (at == (kind == CISCO ? 2u : 4u) || at == (kind == CISCO ? 4u : 8u))) {
			bankSet(at == (kind == CISCO ? 4u : 8u), data);
		}
		break;
	case 0x6: board.answer = at == (kind == BIG || kind == STAR ? 0u : 2u) ? data : board.answer; break;
	case 0x8:
		if (low && at < 4) {
			chipWrite(at >> 1, (uint8_t) data);
		}
		break;
	case 0xA: case 0xC:
		if (low && at < 4) {
			unsigned const which = address >> 16 == 0xC;
			okiTo(nowTicks());
			racerOkiWrite(hw.samples[which], &board.oki[which], (uint8_t) data);
		}
		break;
	default: break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	for (unsigned i = 0; i < PARTS; i++) {
		uint32_t const own = i == SOUND ? SOUND_HERTZ : i == IO ? IO_HERTZ : hw.machine->hertz;
		board.parts[i].clock.hertz = i == SOUND ? own : (uint64_t) own * arcCpuPercent / 100;
		board.parts[i].clock.base = HERTZ;
		board.parts[i].clock.rest %= HERTZ;
	}
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = HERTZ, board.fmClock.rest %= HERTZ;
	board.okiClock.hertz = OKI_HERTZ, board.okiClock.base = HERTZ, board.okiClock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.chipAsks &= 1, board.stops = 0, board.odd &= 1, board.late &= 1, board.gate.answers &= hw.machine->gate != JAL_PLAIN;
	ym2151Loaded(&board.fm);
	for (unsigned i = 0; i < 2; i++) {
		racerOkiLoaded(&board.oki[i]);
		board.bank[i] &= 1;
		arcStreamLoaded(&spoken[i]);
	}
	board.okiAt = board.okiAt <= 0 && board.okiAt > -165 ? board.okiAt : 0;
	arcStreamLoaded(&fm);
	soundMap();
	for (unsigned i = 0; i < PARTS; i++) {
		board.parts[i].asks &= 0xFE;
		arc68kLoaded(&board.parts[i].cpu);
		askSet(i);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

static void unload(void) {
	arcTilesFree(&hw.bodies.tiles);
	for (unsigned l = 0; l < LAYERS; l++) {
		arcTilesFree(&hw.maps[l].tiles);
	}
	memset(&hw, 0, sizeof(hw));
}

static void ram(enum Part part, uint32_t at, void* words, uint32_t size) {
	arc68kMap(&buses[part], at, at + size - 1, words, words);
}

static void mainMap(const struct ArcMemory* program, const struct ArcMemory* second) {
	bool const big = hw.machine->kind == BIG;
	arc68kMap(&buses[MAIN], 0, 0x7FFFF, program->data, NULL);
	arc68kMap(&buses[MAIN], 0x100000, 0x100000 + (big ? 0x40000 : 0x80000) - 1, second->data, NULL);
	ram(MAIN, big ? 0x88000 : 0x90000, board.shared[1], big ? SHARED : 2 * SHARED);
	ram(MAIN, big ? 0x8C000 : 0x98000, board.shared[0], big ? SHARED : 2 * SHARED);
	for (uint32_t l = 0; l < LAYERS; l++) {
		ram(MAIN, big ? 0x90000 + l * 0x4000 : 0xA0000 + l * 0x8000, board.maps[l].ram, sizeof(board.maps[l].ram));
		if (!big) {
			ram(MAIN, 0xA4000 + l * 0x8000, board.more[l], sizeof(board.more[l]));
		}
	}
	arc68kMap(&buses[MAIN], big ? 0x9C000 : 0xB8000, big ? 0x9FFFF : 0xBFFFF, board.palette, NULL);
	ram(MAIN, 0xF0000, board.work, sizeof(board.work));
	if (hw.machine->kind >= STAR_2) {
		ram(MAIN, 0x81000, board.ioShared, sizeof(board.ioShared));
	}
	buses[MAIN].readOther = readMain, buses[MAIN].writeOther = writeMain;
}

static void roadMap(unsigned r, const struct ArcMemory* program) {
	enum Part const part = r ? ROAD_1 : ROAD_0;
	bool const later = hw.machine->kind >= STAR;
	arc68kMap(&buses[part], 0, 0x3FFFF, program->data, NULL);
	if (hw.machine->kind == CISCO) {
		arc68kMap(&buses[part], 0x200000, 0x23FFFF, program->data + 0x40000, NULL);
	}
	ram(part, later ? 0x80000 : 0x40000, board.shared[r], hw.machine->kind == BIG ? SHARED : 2 * SHARED);
	ram(part, later ? 0x100000 : 0x80000, board.roads[r], sizeof(board.roads[r]));  // (its second half has nothing to say)
	ram(part, later ? 0x180000 : 0xC0000, board.roadWork[r], sizeof(board.roadWork[r]));
	buses[part].readOther = readNothing, buses[part].writeOther = writeNothing;
}

static bool romsLoad(struct ArcMemory** programs) {              // the processors', and what the picture and the sound are made of
	static const char* const names[PARTS] = { "maincpu", "road1cpu", "road2cpu", "soundcpu", "iocpu" };
	static const char *const mapTags[LAYERS] = { "scroll0", "scroll1", "scroll2" }, *const roadTags[ROADS] = { "road0", "road1" }, *const okiTags[2] = { "oki1", "oki2" };
	for (unsigned i = 0; i < hw.parts; i++) {
		programs[i] = (struct ArcMemory*) arcMemory(names[i]);
		if (!programs[i] || programs[i]->size < (i == MAIN || i == IO || (hw.machine->kind == CISCO && i != SOUND) ? 0x80000u : 0x40000u)) {
			return false;
		}
	}
	programs[PARTS] = (struct ArcMemory*) arcMemory("user1");
	bool good = programs[PARTS] && programs[PARTS]->size >= (hw.machine->kind == BIG ? 0x40000u : 0x80000u);
	for (unsigned i = 0; i < ROADS; i++) {
		hw.roads[i] = arcMemory(roadTags[i]), hw.samples[i] = arcMemory(okiTags[i]);
		good = good && hw.roads[i] && hw.roads[i]->size >= ROAD_LINE && hw.samples[i];
	}
	for (unsigned l = 0; l < LAYERS; l++) {
		good = good && jalMapLoad(&hw.maps[l], mapTags[l], 1, hw.machine->colorBits);
	}
	return good && jalBodiesLoad(&hw.bodies, hw.machine->bodies, hw.machine->palettes, hw.machine->kind == BIG);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "IN2", "IN3", "IN4", "IN5", "IN6", "PEDAL", "IN1_COMMON", "IN1_1", "IN1_2", "P1X", "P1Y", "P2X", "P2Y" };
	unload();
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(arcGame.set->machine, machines[i].name)) {
			hw.machine = &machines[i];
		}
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.parts = hw.machine->kind >= STAR_2 ? PARTS : IO;
	struct ArcMemory* rom[PARTS + 1] = { NULL };
	if (!romsLoad(rom)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	struct ArcMemory* const second = rom[PARTS];
	for (unsigned i = 0; i < hw.parts; i++) {
		arcWordsToHost(rom[i]->data, rom[i]->size);
	}
	arcWordsToHost(second->data, second->size);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.sound = (uint16_t*) (void*) rom[SOUND]->data;
	jalUncross(hw.machine->gate, hw.sound, JAL_GATED);

	memset(buses, 0, sizeof(buses));
	mainMap(rom[MAIN], second);
	roadMap(0, rom[ROAD_0]), roadMap(1, rom[ROAD_1]);
	soundMap();
	ram(SOUND, 0xF0000, board.soundRam, SOUND_RAM);
	if (hw.machine->kind >= STAR) {
		ram(SOUND, 0xE0000, board.soundRam + SOUND_RAM / 2, SOUND_RAM);
	}
	buses[SOUND].readOther = readSound, buses[SOUND].writeOther = writeSound;
	if (hw.parts > IO) {
		arc68kMap(&buses[IO], 0, 0x7FFFF, rom[IO]->data, NULL);
		ram(IO, 0x80000, board.ioShared, sizeof(board.ioShared));
		ram(IO, 0x180000, board.ioRam, sizeof(board.ioRam));
		buses[IO].readOther = readNothing, buses[IO].writeOther = writeIo;
	}
	for (unsigned i = 0; i < hw.parts; i++) {
		buses[i].acknowledge = taken;
	}

	arcOutput.width = WIDTH, arcOutput.height = (unsigned) hw.machine->height;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) FM_HERTZ / YM2151_SAMPLE;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0xF0000 };
	arcWatched[0] = arcWork;
	for (unsigned l = 0; l < LAYERS; l++) {
		arcWatched[1 + l] = (struct ArcWork) { (uint8_t*) board.maps[l].ram, sizeof(board.maps[l].ram), 0 };
	}
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.roads[0], ROAD_RAM, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.roads[1], ROAD_RAM, 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm), arcStreamPart(&spoken[0]), arcStreamPart(&spoken[1]);
	return true;
}

static void power(void) {
	double const rate = arcOutput.soundRate;
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;
	clocksSet();
	for (unsigned l = 0; l < LAYERS; l++) {
		jalMapPower(&board.maps[l]);
	}
	ym2151Power(&board.fm);
	arcStreamSet(&fm, rate, rate, 0.5);
	for (unsigned i = 0; i < 2; i++) {
		racerOkiPower(&board.oki[i], true);
		arcStreamSet(&spoken[i], (double) OKI_HERTZ / racerOkiDivider(&board.oki[i]), rate, 0.25 * 16);
	}
	soundMap();
	for (unsigned i = 0; i < hw.parts; i++) {
		running = i;
		arc68kPower(&board.parts[i].cpu, &buses[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hueSet(i);
	}
}

// --- Running ---

static void soundTo(uint64_t ticks) {
	struct Processor* const p = &board.parts[SOUND];
	int64_t const until = arcCycles(&p->clock, ticks);
	running = SOUND;
	while (p->cpu.clock < until) {
		int64_t const now = fmNow(arcTicks(&p->clock, p->cpu.clock)), next = ym2151Next(&board.fm);
		if (next <= now) {
			ym2151To(&board.fm, now, &fm);
			chipLine(now);
		}
		int64_t const due = ym2151Next(&board.fm);
		int64_t stop = due == INT64_MAX ? until : arcCycles(&p->clock, arcTicks(&board.fmClock, due)) + 1;
		stop = stop > p->cpu.clock ? stop : p->cpu.clock + 1;
		arc68kRun(&p->cpu, &buses[SOUND], stop < until ? stop : until);
	}
}

static void othersTo(uint64_t ticks) {
	for (unsigned i = ROAD_0; i < hw.parts; i++) {
		if (i != SOUND) {
			running = i;
			arc68kRun(&board.parts[i].cpu, &buses[i], arcCycles(&board.parts[i].clock, ticks));
		}
	}
	soundTo(ticks);
}

static void hold(enum Part part, bool held) {
	struct Arc68k* const cpu = &board.parts[part].cpu;
	if (held && !cpu->held) {
		running = part;
		arc68kReset(cpu, &buses[part]);
	}
	cpu->held = held;
}

static void stopped(void) {                                      // what the main 68000 has asked of the others, as they get there
	bool const later = hw.machine->kind >= STAR;
	if (board.stops & RESETS) {
		hold(ROAD_0, board.comms >> (later ? 0 : 1) & 1);
		hold(ROAD_1, board.comms >> 1 & 1);
		hold(SOUND, board.comms >> (later ? 2 : 0) & 1);
	}
	askSet(SOUND), askSet(IO);
	board.stops = 0;
}

static void runTo(uint64_t ticks) {
	struct Processor* const p = &board.parts[MAIN];
	int64_t const until = arcCycles(&p->clock, ticks);
	while (p->cpu.clock < until) {
		running = MAIN;
		arc68kRun(&p->cpu, &buses[MAIN], until);
		if (board.stops) {
			othersTo(arcTicks(&p->clock, p->cpu.clock));
			stopped();
		}
	}
	othersTo(ticks);
}

static void linesAsk(unsigned line) {                            // counted from the picture's; the main 68000 has them every second frame
	if (line == TOP + (unsigned) hw.machine->height) {
		ask(ROAD_0, 4), ask(ROAD_1, 4);
	}
	if (line == 240) {
		ask(MAIN, board.odd ? 1 : 4);
	} else if (line == LINES && !board.odd) {
		ask(MAIN, 2);
	}
}

static void soundOut(uint32_t length) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	ym2151To(&board.fm, fmNow(length), &fm);
	okiTo(length);
	unsigned const n = fm.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n), arcStreamMix(&spoken[0], sums, n), arcStreamMix(&spoken[1], sums, n);
	arcSoundFinish(sums, n);
}

static void frame(void) {                                        // from the blank's end, when the picture is made, to the next one's
	unsigned const first = TOP + (unsigned) hw.machine->height, blank = BLANK / LINE + 1;  // the line that the blank begins with, and its lines
	uint32_t const length = board.late ? BLANK : TICKS_FRAME;    // (MAME's screens start with a blank, that nobody is told of)
	clocksSet();
	for (unsigned line = board.late ? first : first + blank - LINES; line < first + blank; line++) {
		int64_t const start = (int64_t) length - BLANK + ((int64_t) line - first) * LINE;     // (the frame began in the middle of a line)
		int64_t const end = start + LINE < length ? start + LINE : length;
		if (!board.late || line > first) {
			linesAsk(line);
		}
		for (int64_t at = start; at < end;) {
			at = at + LINE / SLICES < end ? at + LINE / SLICES : end;
			runTo((uint64_t) at);
		}
	}
	board.odd ^= 1, board.late = 0;
	draw();
	soundOut(length);
	for (unsigned i = 0; i < hw.parts; i++) {
		arc68kFrame(&board.parts[i].cpu, arcClockFrame(&board.parts[i].clock, length));
	}
	ym2151Frame(&board.fm, arcClockFrame(&board.fmClock, length));
	board.okiAt -= arcClockFrame(&board.okiClock, length);
}

static void mode(void) {
}

const struct ArcBoard cischeatBoard = { .name = "cischeat", .load = load, .unload = unload, .power = power, .frame = frame, .mode = mode };
