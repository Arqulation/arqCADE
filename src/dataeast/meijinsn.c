/* Copyright (c) Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/meijinsn.cpp (BSD-3-Clause). */

// Alpha Denshi's board for a board game: a 68000 with a bitmap of 16 colors, a microcontroller that counts the coins and reads the switches, whose program
// isn't known, and a Z80 with an AY-3-8910 and a DAC.

#include "meijinsn.h"

#include <stdio.h>
#include <string.h>

#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"
#include "../slices.h"

enum {
	TICKS = 24000000, REFRESH = 60, TICKS_FRAME = TICKS / REFRESH, LINES = 256, REST_LINES = 16, SIDE = 256,
	LEFT = 12, WIDTH = 232, TOP = 16, HEIGHT = 224, HERTZ = 16000000 / 2, SOUND_HERTZ = 16000000 / 4, PSG_HERTZ = 16000000 / 8,
	WAKE_CYCLES = 0x800 / 4, RATE = 50000, DAC_CYCLES = SOUND_HERTZ / RATE, PSG_STEPS = PSG_HERTZ / PSG_CLOCKS / RATE,
	SHARED = 0xE00 / 2,                  // where in the RAM the microcontroller's words begin
};
enum Port { P1, P2, COINS, SWITCHES, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, psgClock;
	struct Psg psg;
	struct ArcDac dac;
	uint16_t ram[0x1000], bitmap[0x4000];
	uint8_t soundRam[0x800];
	uint8_t asks, latch, late;           // asks: the 68000's interrupts 1 and 2, a bit each
	uint8_t seen, credits, coins[2];
	uint8_t spare;
} board;
static struct {
	const uint32_t* port[PORTS];
	uint32_t hues[32];
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream notes, spoken;
static uint16_t dots[SIDE * SIDE];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };

// --- The sound ---

static uint8_t latchRead(unsigned port) {
	return port ? 0xFF : board.latch;
}

static const struct PsgWiring wiring = { .steps = PSG_STEPS, .in = latchRead };

static void notesTo(int64_t cycle) {
	psgTo(&board.psg, &wiring, arcCycles(&board.psgClock, arcTicks(&board.soundClock, cycle)), &notes);
}

static uint8_t soundRead(uint16_t a) {
	(void) a;
	return 0;
}

static uint8_t soundIn(uint16_t port) {
	return (port & 0xFF) == 1 ? psgRead(&board.psg, &wiring) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	int64_t const now = arcZ80Now();
	switch (port & 0xFF) {
	case 0: psgAddress(&board.psg, data); break;
	case 1:
		notesTo(now);
		psgWrite(&board.psg, &wiring, data);
		break;
	case 2: board.latch = 0; break;
	case 4:
		arcDacTo(&board.dac, DAC_CYCLES, now, &spoken);
		arcDacWrite(&board.dac, (uint8_t) (data << 2));
		break;
	default: break;
	}
}

static void soundEvent(int64_t now) {
	(void) now;
	board.sound.irq = 1;
	board.sound.event += WAKE_CYCLES;
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The microcontroller ---

// The program asks whether a coin has come in: so many coins of a slot are so many credits.
static void coinAsk(uint16_t* credits) {
	static const uint8_t few[2][2][2] = { { { 1, 1 }, { 1, 2 } }, { { 1, 5 }, { 2, 1 } } };  // for each slot and switch: coins, credits
	uint8_t const slots = ~*hw.port[COINS] & 3;
	board.credits = 0, board.seen = slots ? board.seen : 0;
	if (slots && !board.seen) {
		unsigned const slot = slots & 1 ? 0 : 1;
		const uint8_t* const price = few[slot][~*hw.port[SWITCHES] >> 3 & 1];
		board.seen = 1, *credits &= 0xFF00;
		if (++board.coins[slot] == price[0]) {
			board.credits = price[1], board.coins[slot] = 0;
		}
	}
}

static uint16_t readOther(uint32_t a, uint16_t mask) {
	enum { THE_SWITCHES = 0x00, CREDITS = 0x22, COIN = 0x29, ANSWER = 0x22 };
	(void) mask;
	if (a >= 0x080E00 && a < 0x081000) {
		unsigned const at = (a & 0x1FF) >> 1;
		uint16_t* const words = &board.ram[SHARED];
		if (at == COIN) {
			coinAsk(&words[CREDITS]);
		}
		if (at == THE_SWITCHES || at == CREDITS || at == COIN) {
			words[at] = (uint16_t) ((words[at] & 0xFF00) | (at == COIN ? ANSWER : at == CREDITS ? board.credits : *hw.port[SWITCHES] & 0xFF));
		}
		return 0;
	}
	return a >> 1 == 0x1C0000 >> 1 ? (uint16_t) *hw.port[P2] : a >> 1 == 0x1A0000 >> 1 ? (uint16_t) *hw.port[P1] : 0;
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	if (a >> 1 == 0x1A0000 >> 1 && mask & 0xFF) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, arcTicks(&board.clock, arc68kNow())));
		board.latch = (uint8_t) data;
	}
}

static void askSet(void) {
	arc68kIrq(&board.cpu, board.asks & 2 ? 2 : board.asks & 1);
}

static void taken(int level) {
	board.asks &= (uint8_t) ~level;
	askSet();
}

// --- The picture ---

// A word is four dots of a line, the leftmost in the highest bits of its four halves of a byte. The next one is a line lower.
static void show(void) {
	arcCanvasStart(&canvas, 0);
	for (unsigned at = 0; at < SIDE * SIDE / 4; at++) {
		uint16_t const word = board.bitmap[at];
		uint16_t* const to = dots + (size_t) (at & 0xFF) * SIDE + (at >> 8) * 4;
		for (unsigned i = 0; i < 4; i++) {
			unsigned const bit = 3 - i;
			to[i] = (uint16_t) ((word >> (12 + bit) & 1) << 3 | (word >> (8 + bit) & 1) << 2 | (word >> (4 + bit) & 1) << 1 | (word >> bit & 1));
		}
	}
	arcCanvasShow(&canvas, LEFT, TOP, hw.hues);
}

// --- Loading ---

static void colorsMake(const uint8_t* prom) {
	static const struct ArcWire wires[3] = { { 3, { 1000, 470, 220 }, 0, 2000 }, { 3, { 1000, 470, 220 }, 0, 2000 }, { 2, { 470, 220 }, 0, 2000 } };
	static uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < 32; i++) {
		hw.hues[i] = (uint32_t) levels[0][prom[i] & 7] << 16 | (uint32_t) levels[1][prom[i] >> 3 & 7] << 8 | levels[2][prom[i] >> 6];
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.psgClock.hertz = PSG_HERTZ;
	board.clock.base = board.soundClock.base = TICKS, board.psgClock.base = (uint64_t) TICKS * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.soundClock.rest %= board.soundClock.base, board.psgClock.rest %= board.psgClock.base;
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	psgLoaded(&board.psg);
	arcDacLoaded(&board.dac, DAC_CYCLES);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&spoken);
	board.asks &= 3, board.late &= 1, board.seen &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "COINS", "DSW" };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const prom = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x40000 || !sound || sound->size < 0x8000 || !prom || prom->size < 0x20) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);
	colorsMake(prom->data);
	bus = (struct Arc68kBus) { .readOther = readOther, .writeOther = writeOther, .acknowledge = taken };
	arc68kMap(&bus, 0, 0x03FFFF, program->data, NULL);
	arc68kMap(&bus, 0x100000, 0x107FFF, board.bitmap, board.bitmap);
	arc68kMap(&bus, 0x180000, 0x181FFF, board.ram, board.ram);
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&soundBus, 0, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x87FF, board.soundRam, board.soundRam);
	soundBus.readOther = soundRead, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent, soundBus.acknowledge = soundTaken;
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = REFRESH, arcOutput.soundRate = RATE;
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	arcStreamPart(&spoken);
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x180000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.bitmap, sizeof(board.bitmap), 0x100000 };
	return true;
}

// --- Running ---

static void power(void) {
	double const psgGain = 0.25, dacGain = 0.5;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.sound);
	board.sound.event = WAKE_CYCLES;
	psgPower(&board.psg);
	arcDacPower(&board.dac);
	arcStreamSet(&notes, RATE, RATE, psgGain / 2);
	arcStreamSet(&spoken, RATE, RATE, dacGain / 2);
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next: the first interrupt comes then, the second with the first line.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	enum { LINE_0 = TICKS_FRAME * REST_LINES / LINES };
	clocksSet();
	board.asks |= !board.late, board.late = 0;
	askSet();
	arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, LINE_0, REFRESH));
	board.asks |= 2;
	askSet();
	arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, TICKS_FRAME, REFRESH));
	show();
	int64_t const cycles = arcCycles(&board.soundClock, TICKS_FRAME);
	arcZ80Run(&board.sound, &soundBus, cycles);
	notesTo(cycles);
	arcDacTo(&board.dac, DAC_CYCLES, cycles, &spoken);
	unsigned const n = (notes.count < spoken.count ? notes.count : spoken.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.psgClock, TICKS_FRAME));
	arcDacFrame(&board.dac, cycles);
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard meijinsnBoard = { "Alpha Denshi's board for a board game", load, unload, power, frame, mode };
