/* Copyright (c) Mirko Buffoni, Nicola Salmoria, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/superqix.cpp and superqix_v.cpp (BSD-3-Clause). */

// Kaneko's boards of 1986 and 1987 for Taito. Both have a Z80, a map of characters and 64 objects over it. The first plays a voice from a ROM,
// and its guard, a 68705, counts what two dials and two plungers do. The second has two pictures of dots to paint in, two sound chips, and
// for a guard an 8751 that reads the coins and can stop the Z80. Copies go without a guard, or have an 8031 for it.

#include "superqix.h"
#include "../cpu6805.h"
#include "../cpu8051.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, TICKS_FRAME = BASE_HERTZ / 60,  // (60 Hz as measured, if to no more places; the lines at 15.67 kHz)
	CPU_HERTZ = BASE_HERTZ / 2, P5_HERTZ = BASE_HERTZ / 4 / 4, I51_HERTZ = BASE_HERTZ / 2 / ARC_8051_DIVIDER,
	STEP_HERTZ = BASE_HERTZ / 8 / PSG_CLOCKS, STEPS = 4,     // (of the sound chips: 46,875 samples a second)
	VOICE_STEPS = 3072 / 64,         // of those from one byte of the voice to the next
	BLANK = BASE_HERTZ / 400,        // ticks: how long a blank is (2.5 ms, as MAME's authors guess)
	SLICE = 384,                     // ticks: the guard and the Z80 are never further apart
	WIDTH = 256, LINES_ALL = 256, TOP = 16, HEIGHT = 224,
	RAM = 0x2000, OBJECTS = 0x100, MAP = 0x800, DOTS = 0x7000, COLORS = 0x200,
	PULL = 4, PUSH = 64,             // how far a plunger comes out in a frame at the most, and goes back
};
enum Port { SWITCHES_A, SWITCHES_B, SYSTEM, BUTTONS, SECOND, DIAL, PLUNGER = DIAL + 2, LAUNCH = PLUNGER + 2, STICK = LAUNCH + 2, PORTS = STICK + 2 };
enum Guard { NONE, P5, I8751, I8031 };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock, stepClock;
	struct Arc6805 p5;
	struct Arc8051 i51;
	struct Psg psg[2];
	struct ArcDac dac;
	int64_t voiceNext;                    // the step at which the voice's next byte is due
	uint32_t voiceAt, voiceLeft;
	uint8_t ram[RAM];                     // E000: the objects, E800: the map
	uint8_t dots[2][DOTS];
	uint8_t colors[COLORS];
	uint8_t control;                      // 0410
	uint8_t asks;                         // the NMI line
	uint8_t asked, answer, waits, had;    // the bytes to the guard and from it, and whether the other side has yet to take them
	uint8_t restart;                      // the guard has let the Z80 go
	uint8_t turned, playing, late;
	uint8_t portIn, portOut, select;      // the 68705's: what it has latched, what it puts on port B, and port C
	uint8_t latch, lines, given;          // the 8751's port 2; the 8031's port 1, and what it has on port 3
	uint8_t dialFrom[2], dialTo[2], dialBack[2], dialLast[2];
	int16_t plungerFrom[2], plungerTo[2];
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *program, *voice;
	uint32_t voiceSize;
	enum Guard guard;
	bool area;                            // the second board
	bool crossed;                         // the second dial's two wires are the other way round
	bool locksLow;                        // how the coin locks are wired
	struct ArcTiles characters, back, objects;
	uint16_t whole[32][16], seen[32][16], rest[32][16];  // the pens of each color: all, all but the first, and the first alone
} hw;
static struct ArcZ80Bus bus;
static struct Arc6805Bus p5Bus;
static struct Arc8051Bus i51Bus;
static struct PsgWiring chips[2];
static struct ArcStream noises[3];

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The guard ---

static void guardTo(uint64_t ticks) {
	if (hw.guard == P5) {
		arc6805Run(&board.p5, &p5Bus, arcCycles(&board.guardClock, ticks));
	} else if (hw.guard) {
		arc8051Run(&board.i51, &i51Bus, arcCycles(&board.guardClock, ticks));
	}
}

static int along(int from, int to) {      // where something is that moves from one place to another in this frame
	int64_t const ticks = (int64_t) arcTicks(&board.guardClock, board.p5.clock);
	int64_t const at = ticks < 0 ? 0 : ticks > TICKS_FRAME ? TICKS_FRAME : ticks;
	return from + (int) ((to - from) * at / TICKS_FRAME);
}

// A dial has a wire that changes with each step and one for the way it turns; a plunger two that show the last bits of its place in Gray's
// code. The contact is closed while the plunger is all the way in: then the guard's program sets its count to 0, and takes the strength that
// was last there for the shot. (MAME has a button for the contact, and the plunger's wires the other way round.)
static uint8_t handsAt(unsigned player) {
	uint8_t const dial = (uint8_t) along(board.dialFrom[player], board.dialFrom[player] + (int8_t) (board.dialTo[player] - board.dialFrom[player]));
	if (dial != board.dialLast[player]) {
		board.dialBack[player] = (uint8_t) (dial - board.dialLast[player]) >> 7;
		board.dialLast[player] = dial;
	}
	int const pulled = along(board.plungerFrom[player], board.plungerTo[player]);
	unsigned const place = (unsigned) (arcMameLike ? pulled : -pulled), contact = input(LAUNCH + player) & (arcMameLike || pulled ? 1 : 0);
	unsigned const step = dial & 1, back = board.dialBack[player];
	bool const crossed = hw.crossed && player;
	return (uint8_t) (contact << 4 | (crossed ? back : step) << 2 | (crossed ? step : back) << 3 | (place & 2) | ((place ^ place >> 1) & 1));
}

static uint8_t p5In(unsigned port) {
	return port ? 0xFF : board.portIn;
}

static void p5Out(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 1) {
		board.portOut = data;
	} else if (port == 2) {
		uint8_t const down = board.select & ~data;
		board.select = data;
		if (!(down & 8)) {
			return;
		}
		board.portIn = 0xFF;
		switch (data & 7) {
		case 0: case 1:
			board.portIn = input(data & 1 ? SWITCHES_B : SWITCHES_A);
			break;
		case 3:
			arc6805Line(&board.p5, false);
			board.portIn = board.asked, board.waits = 0;
			break;
		case 5:
			board.answer = board.portOut, board.had = 1;
			break;
		case 6: case 7:
			board.portIn = handsAt(data & 1);
			break;
		default:
			break;
		}
	}
}

// The 8751's port 2: six bits for a latch, the first of the byte to clock it, and the last to say that it has had what the Z80 sent
static void latchSet(uint8_t data) {
	uint8_t const down = board.latch & ~data;
	board.latch = data;
	if (down & 1) {
		arcCoinLocks(3, (data >> 3 & 1) != hw.locksLow ? 3 : 0);
		board.turned = data >> 4 & 1;
		board.had = data >> 6 & 1;
		if (!(data & 0x20)) {
			board.cpu.held = 1, board.restart = 0;
		} else if (board.cpu.held) {
			board.restart = 1;
		}
	}
	if (down & 0x80) {
		board.waits = 0;
	}
}

static uint8_t sent(void) {     // what the second sound chip puts on the wires between it and the guard
	return board.psg[1].chip.regs[7] & 0x80 ? board.psg[1].chip.regs[15] : 0xFF;
}

static uint8_t coins(void) {
	return (uint8_t) ((input(SYSTEM) & 0x7F) | board.waits << 7);
}

static uint8_t i51In(unsigned port) {
	if (hw.guard == I8751) {
		return port == 0 ? coins() : port == 1 ? input(SWITCHES_A) : port == 3 ? sent() : 0xFF;
	}
	return port != 3 ? 0xFF : !(board.lines & 0x10) ? input(SWITCHES_A) : !(board.lines & 0x20) ? coins() : !(board.lines & 0x40) ? sent() : 0xFF;
}

static void i51Out(unsigned port, uint8_t data) {
	if (hw.guard == I8751) {
		if (port == 2) {
			latchSet(data);
		} else if (port == 3) {
			board.answer = data;
		}
	} else if (port == 3) {
		board.given = data;
	} else if (port == 1) {         // (the copy sets the bits of what was port 2 one by one)
		uint8_t const up = data & ~board.lines;
		unsigned const which = data >> 1 & 7;
		board.lines = data;
		board.answer = up & 0x80 ? board.given : board.answer;
		latchSet((uint8_t) ((board.latch & ~(1u << which)) | (data & 1u) << which));
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void bankSet(void) {
	unsigned const bank = hw.area ? board.control >> 4 & 3 : board.control >> 3 & 1;
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + 0x10000 + bank * 0x4000, NULL);
}

static uint64_t stepsAt(uint64_t ticks) {
	return (uint64_t) arcCycles(&board.stepClock, ticks);
}

static void chipTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &chips[n], (int64_t) stepsAt(ticks), &noises[n]);
}

static void voiceTo(uint64_t ticks) {
	int64_t const step = (int64_t) stepsAt(ticks);
	while (board.playing && board.voiceNext <= step) {
		arcDacTo(&board.dac, STEPS, board.voiceNext, &noises[2]);
		if (board.voiceLeft) {
			arcDacWrite(&board.dac, hw.voice[board.voiceAt]);
			board.voiceAt++, board.voiceLeft--, board.voiceNext += VOICE_STEPS;
		} else {
			arcDacWrite(&board.dac, 128);
			board.playing = 0;
		}
	}
	arcDacTo(&board.dac, STEPS, step, &noises[2]);
}

static bool blank(uint64_t ticks) {      // (on MAME the first board's blank takes no time)
	return ticks < BLANK && (hw.area || !arcMameLike);
}

static uint8_t firstPins(unsigned port) {
	uint64_t const now = nowTicks();
	guardTo(now);
	if (!hw.area) {
		return port ? (uint8_t) ((input(SYSTEM) & 0x7F) | blank(now) << 7)
			: hw.guard ? (uint8_t) ((input(BUTTONS) & 0x3F) | !board.waits << 6 | !board.had << 7) : input(BUTTONS);
	}
	return port ? (uint8_t) ((input(SECOND) & 0x3F) | board.had << 6 | board.waits << 7) : (uint8_t) ((input(BUTTONS) & 0xBF) | !blank(now) << 6);
}

static uint8_t secondPins(unsigned port) {
	if (!port) {
		return input(SWITCHES_B);
	}
	if (hw.guard) {
		guardTo(nowTicks());
		return board.answer;
	}
	uint8_t const from = input(SWITCHES_A);
	uint8_t data = 0;
	for (unsigned i = 0; i < 8; i++) {
		data |= (uint8_t) ((from >> i & 1) << (7 - i));
	}
	return data;
}

static uint8_t in(uint16_t port) {
	if (port < (hw.area ? 0x100 : 0x200)) {
		return board.colors[port];
	}
	if (hw.area && (port & 0x7FFF) >= 0x800 && (port & 0x7FFF) < 0x7800) {
		return board.dots[port >> 15][(port & 0x7FFF) - 0x800];
	}
	switch (port) {
	case 0x401:
		return psgRead(&board.psg[0], &chips[0]);
	case 0x405:
		return hw.area ? psgRead(&board.psg[1], &chips[1]) : 0;
	case 0x408:
		if (hw.area) {
			guardTo(nowTicks());
			board.waits = hw.guard != NONE;
			return 0;
		}
		guardTo(nowTicks());
		board.had = 0;
		return hw.guard ? board.answer : 0;
	case 0x418:
		board.asks = 0;
		return hw.guard ? 0xFF : input(SYSTEM);
	case 0xC00: case 0xC01: case 0xC06: case 0xC07:
		return hw.area || hw.guard ? 0 : input(port < 0xC06 ? (enum Port) (SWITCHES_A + (port & 1)) : (enum Port) (STICK + (port & 1)));
	default:
		return 0;
	}
}

static void out(uint16_t port, uint8_t data) {
	if (port < (hw.area ? 0x100 : 0x200)) {
		board.colors[port] = data;
		return;
	}
	if (hw.area && (port & 0x7FFF) >= 0x800 && (port & 0x7FFF) < 0x7800) {
		board.dots[port >> 15][(port & 0x7FFF) - 0x800] = data;
		return;
	}
	switch (port) {
	case 0x402:
		chipTo(0, nowTicks());
		psgWrite(&board.psg[0], &chips[0], data);
		break;
	case 0x403:
		psgAddress(&board.psg[0], data);
		break;
	case 0x406:
		if (hw.area) {
			guardTo(nowTicks());
			chipTo(1, nowTicks());
			psgWrite(&board.psg[1], &chips[1], data);
		}
		break;
	case 0x407:
		if (hw.area) {
			psgAddress(&board.psg[1], data);
		}
		break;
	case 0x408:
		if (hw.guard == P5) {
			guardTo(nowTicks());
			board.asked = data, board.waits = 1;
			arc6805Line(&board.p5, true);
		}
		break;
	case 0x410:
		board.control = data;
		if (!hw.area) {
			board.asks &= data >> 4 & 1;
			board.turned = data >> 5 & 1;
		}
		bankSet();
		break;
	case 0x41A:
		if (!hw.area) {
			voiceTo(nowTicks());
			board.voiceAt = board.voiceLeft = data * 128u;
			while (board.voiceLeft < hw.voiceSize && hw.voice[board.voiceLeft] != 0xFF) {  // (that byte ends it)
				board.voiceLeft++;
			}
			board.voiceLeft -= board.voiceAt, board.voiceNext = board.dac.at, board.playing = 1;
		}
		break;
	default:
		break;
	}
}

// --- The picture ---

static bool frontOnly;                    // the characters' dots that are drawn now are those before the objects, not those behind them

static struct ArcCell plainCell(unsigned column, unsigned row) {
	const uint8_t* const c = board.ram + MAP + row * 32 + column;
	return (struct ArcCell) { c[0] | (c[0x400] & 7u) << 8, hw.whole[16 + (c[0x400] >> 4)], false, false };
}

static struct ArcCell cellOf(unsigned column, unsigned row, bool from) {
	static const uint16_t none[16] = { ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR,
		ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR, ARC_CLEAR };
	const uint8_t* const c = board.ram + MAP + row * 32 + column;
	uint8_t const what = c[0x400];
	bool const front = what & 8;
	unsigned const color = what >> 4;
	const uint16_t* const pens = !(what & 4) != from ? none : frontOnly ? (front ? hw.seen[color] : none) : front ? hw.rest[color] : hw.whole[color];
	return (struct ArcCell) { c[0] | (what & 3u) << 8 | (from ? (board.control & 3u) << 10 : 0), pens, false, false };
}

static struct ArcCell characterCell(unsigned column, unsigned row) {
	return cellOf(column, row, false);
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	return cellOf(column, row, true);
}

static void show(void) {
	static uint16_t dots[WIDTH * LINES_ALL];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = LINES_ALL };
	bool const turned = board.turned;
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i], least = c & 3;
		colors[i] = ((c & 0x0C) | least) * 0x110000u | ((c >> 2 & 0x0C) | least) * 0x1100u | ((c >> 4 & 0x0C) | least) * 0x11u;
	}
	arcCanvasStart(&canvas, 0);
	if (hw.area) {
		frontOnly = false;
		arcMap(&canvas, &hw.characters, 32, 32, 0, 0, turned, turned, characterCell);
		arcMap(&canvas, &hw.back, 32, 32, 0, 0, turned, turned, backCell);
		const uint8_t* const from = board.dots[board.control >> 2 & 1];
		for (unsigned at = 0; at < DOTS * 2; at++) {
			unsigned const pen = from[at / 2] >> (at & 1 ? 0 : 4) & 15;
			unsigned const to = turned ? DOTS * 2 - 1 - at : at;
			dots[TOP * WIDTH + to] = pen ? (uint16_t) pen : dots[TOP * WIDTH + to];
		}
	} else {
		arcMap(&canvas, &hw.characters, 32, 32, 0, 0, turned, turned, plainCell);
	}
	for (unsigned at = 0; at < OBJECTS; at += 4) {
		const uint8_t* const o = board.ram + at;
		int const across = hw.area ? o[1] : o[1] | (o[0] & 1) << 8;
		unsigned const code = hw.area ? o[0] | (o[3] & 1u) << 8 : o[0] >> 2 | (o[3] & 15u) << 6;
		arcDraw(&canvas, &hw.objects, code, hw.seen[o[3] >> 4], (hw.area && o[3] & 4) != turned, (hw.area && o[3] & 8) != turned,
			turned ? 240 - across : across, turned ? 240 - o[2] : o[2]);
	}
	if (hw.area) {
		frontOnly = true;
		arcMap(&canvas, &hw.characters, 32, 32, 0, 0, turned, turned, characterCell);
		arcMap(&canvas, &hw.back, 32, 32, 0, 0, turned, turned, backCell);
	}
	arcCanvasShow(&canvas, 0, TOP, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.stepClock.hertz = STEP_HERTZ;
	board.guardClock.hertz = hw.guard == P5 ? P5_HERTZ : I51_HERTZ;
	board.clock.base = board.guardClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.clock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	if (hw.guard == P5) {
		arc6805Loaded(&board.p5);
	} else if (hw.guard) {
		arc8051Loaded(&board.i51);
	}
	psgLoaded(&board.psg[0]);
	psgLoaded(&board.psg[1]);
	arcDacLoaded(&board.dac, STEPS);
	for (unsigned i = 0; i < 3; i++) {
		arcStreamLoaded(&noises[i]);
	}
	board.voiceAt = board.voiceAt < hw.voiceSize ? board.voiceAt : 0;
	board.voiceLeft = board.voiceLeft < hw.voiceSize - board.voiceAt ? board.voiceLeft : hw.voiceSize - board.voiceAt;
	board.voiceNext = board.voiceNext < 0 ? 0 : board.voiceNext > VOICE_STEPS ? VOICE_STEPS : board.voiceNext;
	board.asks &= 1, board.waits &= 1, board.had &= 1, board.restart &= 1, board.turned &= 1, board.playing &= 1, board.late &= 1;
	bankSet();
}

// Each sixteen bytes of a memory in another order
static void shuffle(struct ArcMemory* m, const uint8_t order[16]) {
	for (size_t at = 0; at + 16 <= m->size; at += 16) {
		uint8_t was[16];
		memcpy(was, m->data + at, 16);
		for (unsigned i = 0; i < 16; i++) {
			m->data[at + i] = was[order[i]];
		}
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[2][PORTS] = {
		{ "DSW1", "DSW2", "SYSTEM", "BUTTONS", "", "DIAL1", "DIAL2", "PLUNGER1", "PLUNGER2", "LAUNCH1", "LAUNCH2", "CONTROLS", "CONTROLS2" },
		{ "DSW1", "DSW2", "SYSTEM", "P1", "P2", "", "", "", "", "", "", "", "" } };
	static const struct { const char* machine; bool area; enum Guard guard; } kinds[] = {
		{ "pbillian", false, P5 }, { "pbillianb", false, NONE }, { "sqix", true, I8751 }, { "sqix_8031", true, I8031 }, { "sqix_nomcu", true, NONE } };
	struct ArcLayout characters = { 8, 8, 4, 0, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	struct ArcLayout objects = { 16, 16, 4, 0, 1024, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28, 256, 260, 264, 268, 272, 276, 280, 284 },
		{ 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } };
	struct ArcMemory *const program = arcMemory("maincpu"), *const first = arcMemory("gfx1"), *const second = arcMemory("gfx2"), *const third = arcMemory("gfx3");
	const struct ArcMemory *const guard = arcMemory("mcu"), *const voice = arcMemory("samples");
	const char* const machine = arcGame.set->machine;
	bool known = false;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (!strcmp(kinds[i].machine, machine)) {
			hw.area = kinds[i].area, hw.guard = kinds[i].guard, known = true;
		}
	}
	bool good = known && program && program->size >= (hw.area ? 0x20000 : 0x18000) && first
		&& (!hw.guard || (guard && guard->size >= (hw.guard == P5 ? 0x800 : 0x1000)))
		&& (hw.area ? first->size >= 0x8000 && second && second->size >= 0x20000 && third && third->size >= 0x10000 : first->size >= 0x18000 && voice && voice->size >= 0x8000);
	if (good && !strcmp(arcGame.set->init, "perestro")) {  // (these have the lowest address lines crossed)
		static const uint8_t programs[16] = { 12, 9, 11, 10, 8, 13, 15, 14, 4, 1, 3, 2, 0, 5, 7, 6 };
		uint8_t firsts[16], seconds[16], thirds[16];
		for (unsigned i = 0; i < 16; i++) {
			firsts[i] = (uint8_t) ((i & 12) | (i & 1) << 1 | (i >> 1 & 1));
			seconds[i] = (uint8_t) ((i & 1) << 3 | (i & 2) << 1 | (i >> 1 & 2) | i >> 3);
			thirds[i] = (uint8_t) ((i & 3) << 2 | i >> 2);
		}
		shuffle(program, programs);
		shuffle(first, firsts);
		shuffle(second, seconds);
		shuffle(third, thirds);
	}
	if (good) {
		characters.count = hw.area ? (uint32_t) first->size / 32 : 0x800;
		good = arcTilesLoad(&hw.characters, first, &characters);
		objects.count = (uint32_t) (hw.area ? third : first)->size / 128;
		good = good && arcTilesLoad(&hw.objects, hw.area ? third : first, &objects);
		if (hw.area) {
			characters.count = (uint32_t) second->size / 32;
			good = good && arcTilesLoad(&hw.back, second, &characters);
		}
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[hw.area][i]);
	}
	hw.program = program->data, hw.crossed = !strcmp(arcGame.set->init, "hotsmash"), hw.locksLow = strcmp(arcGame.set->init, "sqixr0") != 0;
	hw.voice = hw.area ? NULL : voice->data, hw.voiceSize = hw.area ? 0 : (uint32_t) voice->size;
	for (unsigned i = 0; i < 32 * 16; i++) {
		hw.whole[i / 16][i % 16] = (uint16_t) i;
		hw.seen[i / 16][i % 16] = i % 16 ? (uint16_t) i : ARC_CLEAR;
		hw.rest[i / 16][i % 16] = i % 16 ? ARC_CLEAR : (uint16_t) i;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0xE000, 0xFFFF, board.ram, board.ram);
	bankSet();
	p5Bus = (struct Arc6805Bus) { hw.guard == P5 ? guard->data : NULL, false, p5In, p5Out };
	i51Bus = (struct Arc8051Bus) { .rom = hw.guard > P5 ? guard->data : NULL, .mask = 0xFFF, .in = i51In, .out = i51Out };
	chips[0] = (struct PsgWiring) { .tied = hw.area, .steps = STEPS, .in = firstPins };
	chips[1] = (struct PsgWiring) { .tied = true, .steps = STEPS, .in = secondPins };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xE000 };
	if (hw.area) {
		arcWatched[1] = (struct ArcWork) { board.dots[0], DOTS, 0x10800 };
		arcWatched[2] = (struct ArcWork) { board.dots[1], DOTS, 0x18800 };
		arcWatched[3] = (struct ArcWork) { board.colors, COLORS / 2, 0x10000 };
	} else {
		arcWatched[1] = (struct ArcWork) { board.colors, COLORS, 0x10000 };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < 3; i++) {
		arcStreamPart(&noises[i]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Reset(&board.cpu);
	if (hw.guard == P5) {
		arc6805Power(&board.p5, &p5Bus);
	}
	board.latch = hw.guard == I8031 ? 0x80 : 0xFF, board.lines = board.given = 0xFF;
	arc8051Reset(&board.i51);
	board.answer = hw.guard == I8751 ? 0xFF : 0;
	arcCoinLocks(3, 0);
	psgPower(&board.psg[0]);
	psgPower(&board.psg[1]);
	arcDacPower(&board.dac);
	arcStreamSet(&noises[0], arcOutput.soundRate, arcOutput.soundRate, hw.area ? 0.25 : 0.30 * 0.5);
	arcStreamSet(&noises[1], arcOutput.soundRate, arcOutput.soundRate, 0.25);
	arcStreamSet(&noises[2], arcOutput.soundRate, arcOutput.soundRate, 0.50);
	board.select = board.portOut = board.portIn = 0xFF;
	board.cpu.held = hw.guard > P5 && !arcMameLike;  // (the latch that holds it starts with zeros; on MAME it runs until the guard stops it)
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
	for (unsigned i = 0; i < 2; i++) {
		board.dialFrom[i] = board.dialTo[i] = board.dialLast[i] = input(DIAL + i);
	}
	bankSet();
}

static void hands(void) {       // where the dials and plungers go in this frame
	for (unsigned i = 0; i < 2; i++) {
		int const pulled = board.plungerTo[i], wanted = input(PLUNGER + i);
		board.dialFrom[i] = board.dialTo[i], board.dialTo[i] = input(DIAL + i);
		board.plungerFrom[i] = (int16_t) pulled;
		board.plungerTo[i] = (int16_t) (arcMameLike || (wanted <= pulled + PULL && wanted >= pulled - PUSH) ? wanted : wanted > pulled ? pulled + PULL : pulled - PUSH);
	}
}

static void ask(void) {
	if (board.control >> (hw.area ? 3 : 4) & 1 && !board.asks && !board.cpu.held) {
		board.asks = board.cpu.nmi = 1;
	}
}

// From one blank's start to the next
static void frame(void) {
	unsigned const turns = hw.area ? 4 : 1;  // (the second board asks four times a frame: a guess of MAME's authors, by how fast the game goes)
	clocksSet();
	if (!hw.area) {
		hands();
	}
	for (unsigned turn = 0; turn < turns; turn++) {
		if (turn || !board.late) {
			ask();
		}
		uint64_t const end = (uint64_t) TICKS_FRAME / turns * (turn + 1);
		for (uint64_t at = (uint64_t) TICKS_FRAME / turns * turn; at < end;) {
			uint64_t const until = hw.guard && at + SLICE < end ? at + SLICE : end;
			if (board.restart) {
				int64_t const from = arcCycles(&board.clock, at);
				arcZ80Reset(&board.cpu);
				board.cpu.clock = board.cpu.clock < from ? from : board.cpu.clock;
				board.cpu.held = board.restart = 0;
			}
			arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, until));
			guardTo(until);
			at = until;
		}
	}
	board.late = 0;
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const parts = hw.area ? 2 : 1;
	for (unsigned i = 0; i < parts; i++) {
		chipTo(i, TICKS_FRAME);
	}
	if (!hw.area) {
		voiceTo(TICKS_FRAME);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[hw.area ? 1 : 2], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const cycles = arcClockFrame(&board.guardClock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	if (hw.guard == P5) {
		board.p5.clock -= cycles;
	} else if (hw.guard) {
		board.i51.clock -= cycles;
	}
	for (unsigned i = 0; i < parts; i++) {
		psgFrame(&board.psg[i], steps);
	}
	if (!hw.area) {
		arcDacFrame(&board.dac, steps);
		board.voiceNext -= board.playing ? steps : board.voiceNext;
	}
}

static void mode(void) {
}

const struct ArcBoard superqixBoard = { "Kaneko's boards of 1986 for Taito", load, unload, power, frame, mode };
