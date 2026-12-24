/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/epos.cpp (BSD-3-Clause). */

// Epos's Tristar boards of 1982 to 1984: a Z80 that draws every dot of a picture of sixteen colors by itself, and an AY-3-8910. The Tristar 8000 has
// its colors in a PROM. The Tristar 9000 has them in RAM, memory with a battery, and a program encrypted in four ways that it goes round as it runs.

#include "epos.h"
#include "../ppi.h"
#include "../psg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 272, HEIGHT = 236, SPAN = 136, LINES = 258, BLANK = LINES - HEIGHT, LINE_DOTS = 352,
	CPU_CLOCKS = 8, STEP_CLOCKS = 256,            // of the time's ticks: two to one of the crystal's on the Tristar 8000, one on the 9000
	RAM = 0x1000, SCREEN = 0x8000, WAYS = 4, CODE = 0x8000, WATCH = 180,
};
enum Port { DSW, SYSTEM, INPUTS, SECOND, COIN, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, stepClock;
	struct Psg psg;
	struct ArcPpi ppi;
	uint8_t ram[RAM], screen[SCREEN], colors[16];
	uint8_t way;                                  // which of the four the program is read in
	uint8_t bank;                                 // of the PROM's colors
	uint8_t coins, coinWas;
	uint8_t portB;                                // the AY-3-8910's: 80 the picture is turned, 40 its port A is cut off
	uint8_t watch;                                // blanks until the watchdog starts it anew, or 0 for one that sleeps
	uint8_t late;
	uint8_t spare[9];
} board;
static struct {
	bool newer;                                   // a Tristar 9000
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint8_t* ways;                                // the program as each way reads it
	const uint8_t* prom;
	uint32_t pens[256];
	uint32_t base, ticks;
	unsigned drawn;                               // lines
} hw;
static uint8_t kept[RAM];                         // the 9000's work RAM, which has the battery
static struct ArcZ80Bus bus;
static struct ArcStream notes;

// --- The AY-3-8910 ---

static uint8_t switches(unsigned port) {
	return port == 0 && !(board.portB & 0x40) ? (uint8_t) *hw.port[DSW] : 0xFF;
}

static void turn(unsigned port, uint8_t data) {
	board.portB = port == 1 ? data : board.portB;
}

static struct PsgWiring const older = { .steps = 1 }, newer = { .steps = 1, .in = switches, .out = turn };

static const struct PsgWiring* wiring(void) {
	return hw.newer ? &newer : &older;
}

static void notesTo(uint64_t ticks) {
	psgTo(&board.psg, wiring(), arcCycles(&board.stepClock, ticks), &notes);
}

// --- The bus ---

static void waySet(void) {
	const uint8_t* const from = hw.ways + board.way * CODE;
	arcZ80Map(&bus, 0x0000, 0x5FFF, from, NULL);
	arcZ80Map(&bus, 0x6000, 0x6FFF, hw.ways + 0x6000 + (arcPpiPins(&board.ppi, 2, 0xFF) & 1) * 0x1000, NULL);
}

static uint8_t readOther(uint16_t at) {
	(void) at;
	return 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t in(uint16_t port) {
	port &= 0xFF;
	if (!hw.newer) {
		switch (port) {
		case 0: return (uint8_t) *hw.port[DSW];
		case 1: return (uint8_t) ((*hw.port[SYSTEM] & ~3u) | board.coins);
		case 2: return (uint8_t) *hw.port[INPUTS];
		default: return 0;
		}
	}
	if (port == 0x38) {
		notesTo(arcTicks(&board.clock, arcZ80Now()));
		return psgRead(&board.psg, wiring());
	}
	if ((port & 0xFC) != 0x10) {
		return 0;
	}
	uint8_t const pins = arcPpiPins(&board.ppi, 2, 0xFF);
	return arcPpiRead(&board.ppi, port & 3, port != 0x10 ? 0 : (uint8_t) ((pins & 0x20 ? 0xFF : *hw.port[INPUTS]) & (pins & 0x40 ? 0xFF : *hw.port[SECOND])));
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == (hw.newer ? 0x40 : 0)) {
		board.watch = WATCH;
	} else if (port == (hw.newer ? 0x3C : 6)) {
		psgAddress(&board.psg, data);
	} else if (port == (hw.newer ? 0x34 : 2)) {
		notesTo(arcTicks(&board.clock, arcZ80Now()));
		psgWrite(&board.psg, wiring(), data);
	} else if (!hw.newer) {
		if (port == 1) {                          // (and the start buttons' lamps, and the coin counter)
			board.bank = data >> 3 & 1;
		} else if (port == 3) {
			board.coins = 0;
		}
	} else if (port < 0x10) {
		board.colors[port] = data;
	} else if ((port & 0xFC) == 0x10) {
		arcPpiWrite(&board.ppi, port & 3, data);
		waySet();
	} else if (port >= 0x20 && port <= 0x24) {
		board.way = (board.way + (port & 4 ? 1 : 3)) & 3;
		waySet();
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

static void drawTo(unsigned lines) {
	const uint8_t* const colors = hw.newer ? board.colors : hw.prom + board.bank * 16;
	bool const turned = board.portB & 0x80;
	for (; hw.drawn < lines; hw.drawn++) {
		uint32_t* const to = arcPicture + hw.drawn * WIDTH;
		unsigned const row = turned ? 240 - hw.drawn : hw.drawn;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const from = turned ? WIDTH - 1 - x : x, at = row * SPAN + from / 2;
			unsigned const pair = at < SCREEN ? board.screen[at] : 0;
			to[x] = hw.pens[colors[from & 1 ? pair >> 4 : pair & 15]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = board.stepClock.hertz = 1;
	board.clock.base = CPU_CLOCKS, board.stepClock.base = STEP_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.clock.rest %= CPU_CLOCKS, board.stepClock.rest %= STEP_CLOCKS;
	board.way &= WAYS - 1, board.bank &= 1, board.coins &= 3, board.coinWas &= 3, board.late &= 1;
	board.watch = board.watch <= WATCH ? board.watch : WATCH;
	if (hw.newer) {
		waySet();
	}
}

static void unload(void) {
	free(hw.ways);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t mixed(uint8_t data, const uint8_t order[8]) {  // order: where bits 7 to 0 come from
	uint8_t to = 0;
	for (unsigned i = 0; i < 8; i++) {
		to = (uint8_t) (to << 1 | (data >> order[i] & 1));
	}
	return to;
}

static bool waysLoad(const uint8_t* rom) {
	static const uint8_t orders[WAYS][8] = { { 2, 6, 4, 0, 5, 7, 1, 3 }, { 7, 5, 4, 6, 3, 2, 1, 0 }, { 7, 6, 5, 4, 3, 0, 2, 1 }, { 7, 5, 4, 6, 3, 0, 2, 1 } };
	hw.ways = malloc(WAYS * CODE);
	for (unsigned at = 0; hw.ways && at < CODE; at++) {
		uint8_t const first = mixed(rom[at] ^ 0xBD, orders[0]);
		hw.ways[at] = first, hw.ways[CODE + at] = mixed(first, orders[1]);
		hw.ways[2 * CODE + at] = mixed(first ^ 1, orders[2]), hw.ways[3 * CODE + at] = mixed(first ^ 1, orders[3]);
	}
	return hw.ways;
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const prom = arcMemory("proms"), *const first = arcMemory("nvram");
	memset(&hw, 0, sizeof(hw));
	hw.newer = !strcmp(arcGame.set->machine, "tristar9000");
	if (!program || program->size < CODE || (hw.newer ? !waysLoad(program->data) : !prom || prom->size < 32)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	static const char* const tags[PORTS] = { "DSW", "SYSTEM", "INPUTS", "INPUTS2", "COIN" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 256; i++) {          // each bit's resistor: 240, 510 and 1,000 ohms
		unsigned const red = (i >> 7) * 0x92 + (i >> 6 & 1) * 0x4A + (i >> 5 & 1) * 0x23;
		unsigned const green = (i >> 4 & 1) * 0x92 + (i >> 3 & 1) * 0x4A + (i >> 2 & 1) * 0x23;
		hw.pens[i] = red << 16 | green << 8 | ((i >> 1 & 1) * 0xAD + (i & 1) * 0x52);
	}
	hw.program = program->data, hw.prom = hw.newer ? NULL : prom->data;
	hw.base = hw.newer ? 22118400 : 22000000;
	hw.ticks = hw.newer ? hw.base / 60 : LINE_DOTS * LINES * 4;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	if (hw.newer) {
		memcpy(kept, first && first->size >= RAM ? first->data : memset(kept, 0, RAM), RAM);
		arcKept = (struct ArcKept) { kept, RAM };
		arcZ80Map(&bus, 0x7000, 0x7FFF, kept, kept);
	} else {
		arcZ80Map(&bus, 0x0000, 0x77FF, hw.program, NULL);
		arcZ80Map(&bus, 0x7800, 0x7FFF, board.ram, board.ram);
	}
	arcZ80Map(&bus, 0x8000, 0xFFFF, board.screen, board.screen);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) hw.base / hw.ticks;
	arcOutput.soundRate = (double) hw.base / STEP_CLOCKS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { hw.newer ? kept : board.ram, RAM, hw.newer ? 0x7000 : 0x7800 };
	arcWatched[1] = (struct ArcWork) { board.screen, SCREEN, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	psgPower(&board.psg);
	arcPpiReset(&board.ppi);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.5);
	if (hw.newer) {
		waySet();
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void restart(void) {    // by the watchdog
	arcZ80Reset(&board.cpu);
	psgPower(&board.psg);
	arcPpiReset(&board.ppi);
	board.cpu.irq = 0, board.way = 0, board.portB = 0, board.bank = 0;
	if (hw.newer) {
		waySet();
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (board.watch && !--board.watch) {
		restart();
	}
	uint8_t const coins = (uint8_t) *hw.port[COIN] & 3;
	board.coins |= hw.newer ? 0 : coins & ~board.coinWas, board.coinWas = coins;
	board.cpu.irq |= !board.late, board.late = 0;
	hw.drawn = 0;
	for (unsigned line = 1; line <= HEIGHT && !arcMameLike; line++) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) hw.ticks * (BLANK + line) / LINES));
		drawTo(line);
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.ticks));
	drawTo(HEIGHT);
	notesTo(hw.ticks);
	unsigned const n = notes.count ? notes.count - 1 : 0;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	psgFrame(&board.psg, arcClockFrame(&board.stepClock, hw.ticks));
}

static void mode(void) {
}

const struct ArcBoard eposBoard = { "Epos's Tristar", load, unload, power, frame, mode };
