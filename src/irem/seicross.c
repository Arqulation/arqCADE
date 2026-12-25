/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/seicross.cpp (BSD-3-Clause). */

// Nichibutsu's board of 1981 to 1984: a Z80, a map whose columns scroll each by itself, sprites, an AY-3-8910, and a second processor (an NSC8105, or a 6802 on
// two of them) that shares the Z80's RAM, sees its ROMs, reads the switches and speaks through a DAC of four bits.

#include "seicross.h"
#include "../cpu6801.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 6144000, CPU_HERTZ = 3072000, SUB_HERTZ = 768000, SOUND_HERTZ = 1536000,  // a tick is a dot, a third of the crystal's
	LINE = 384, LINES = 264, BLANKED = 40, TICKS_FRAME = LINE * LINES,  // (the first lines are the blank)
	STEPS = 4,
	WIDTH = 256, HEIGHT = 224, TOP = 16, SIZE = 256,
	WORK = 0x800, MAP = 0x400, COLUMNS = 32, COLORS = 64, KEPT = 0x100,
	B_IRQ = 1, B_TURNED = 2, B_RUNS = 4, B_OUTPUT = 0x80,         // the AY-3-8910's port B, and the bit of its register 7 that makes that an output
};
enum Port { IN0, IN1, TEST, SWITCHES1, SWITCHES2, SWITCHES3, DEBUG, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct Arc6801 sub;
	struct ArcClock clock, subClock, stepClock;
	struct Psg psg;
	struct ArcDac dac;
	uint8_t work[WORK];                // which both processors see
	uint8_t tiles[MAP], looks[MAP], scroll[256];
	uint8_t bodies[2][0x80];           // the lists of sprites at 8800 (from 20 on) and 9880 (its first 20)
	uint8_t kept[KEPT];
	uint8_t control;                   // what port B holds
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	struct ArcTiles letters, bodies;
	uint32_t colors[COLORS];
	uint16_t pens[16][4];
	bool keeps;                        // battery RAM in the place of switches
	bool jumpers;                      // something on port B's upper pins
} hw;
static struct ArcZ80Bus bus;
static struct Arc6801Bus subBus;
static struct ArcStream noise, voice;
static uint16_t dots[SIZE][WIDTH];
static int drawn;                      // the lines that are, since the last blank: of those shown

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static void mapDraw(struct ArcCanvas* c) {
	for (int column = 0; column < COLUMNS; column++) {
		unsigned const down = board.scroll[column];
		for (int y = -(int) (((unsigned) c->top + down) & 7) + c->top; y < c->bottom; y += 8) {
			unsigned const at = (((unsigned) y + down) >> 3 & 31) * COLUMNS + (unsigned) column, look = board.looks[at];
			arcDraw(c, &hw.letters, board.tiles[at] | (look & 0x10u) << 4, hw.pens[look & 15], look & 0x40, look & 0x80, column * 8, y);
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c, const uint8_t* list, unsigned bytes, unsigned bank) {
	for (const uint8_t* s = list + bytes - 4; s >= list; s -= 4) {
		unsigned const code = (s[0] & 0x3Fu) | (s[1] & 0x10u) << 2 | bank;
		for (int x = s[3]; x > -16; x -= 256) {
			arcDraw(c, &hw.bodies, code, hw.pens[s[1] & 15], s[0] & 0x40, s[0] & 0x80, x, 240 - s[2]);
		}
	}
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.control & B_TURNED;
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = SIZE, .left = 0, .right = WIDTH };
	c.top = turned ? SIZE - TOP - end : TOP + drawn, c.bottom = turned ? SIZE - TOP - drawn : TOP + end;
	memset(dots[c.top], 0, sizeof(dots[0]) * (size_t) (c.bottom - c.top));
	mapDraw(&c);
	bodiesDraw(&c, board.bodies[0] + 0x20, 0x60, 0x80);
	bodiesDraw(&c, board.bodies[1], 0x20, 0);
	for (int y = drawn; y < end; y++) {
		const uint16_t* const from = dots[turned ? SIZE - 1 - TOP - y : TOP + y];
		for (int x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hw.colors[from[turned ? WIDTH - 1 - x : x]];
		}
	}
	drawn = end;
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - BLANKED);
	}
}

// --- The Z80's bus ---

static uint8_t portPins(unsigned port) {
	return port ? (uint8_t) ((board.control & 0x0F) | (hw.jumpers ? *hw.port[DEBUG] & 0xF0 : 0)) : 0xFF;
}

static const struct PsgWiring wiring = { .steps = STEPS, .in = portPins };

// The Z80 makes port B an input at times, and what hangs on it stays as it was
static void portB(void) {
	uint8_t const data = board.psg.chip.regs[15];
	if (!(board.psg.chip.regs[7] & B_OUTPUT) || data == board.control) {
		return;
	}
	changes();
	if (data & ~board.control & B_RUNS) {
		arc6801Reset(&board.sub, &subBus);
		board.sub.held = 0;
	}
	board.control = data;
}

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA000: return (uint8_t) *hw.port[IN0];
	case 0xA800: return (uint8_t) *hw.port[IN1];
	case 0xB000: return (uint8_t) *hw.port[TEST];
	default: return at >= 0x8820 && at < 0x8880 ? board.bodies[0][at & 0x7F] : 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* to = NULL;
	switch (at >> 8) {
	case 0x88: to = at >= 0x8820 && at < 0x8880 ? &board.bodies[0][at & 0x7F] : NULL; break;
	case 0x90: case 0x91: case 0x92: case 0x93: to = &board.tiles[at & (MAP - 1)]; break;
	case 0x98: to = at < 0x9820 ? &board.scroll[at & 31] : at >= 0x9880 && at < 0x98A0 ? &board.bodies[1][at & 31] : NULL; break;
	case 0x9C: case 0x9D: case 0x9E: case 0x9F: to = &board.looks[at & (MAP - 1)]; break;
	default: break;
	}
	if (to && *to != data) {
		changes();
		*to = data;
		if (at >= 0x9C00) {            // (two rows of tiles have one row of these)
			board.looks[(at ^ 0x20) & (MAP - 1)] = data;
		}
	}
}

static uint8_t portIn(uint16_t port) {
	return (port & 0xF7) == 4 ? psgRead(&board.psg, &wiring) : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	if ((port & 0xF7) == 0) {
		psgAddress(&board.psg, data);
	} else if ((port & 0xF7) == 1) {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, nowTicks()), &noise);
		psgWrite(&board.psg, &wiring, data);
		portB();
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The second's ---

// (It waits a cycle for everything from 8000 on)
static uint8_t subRead(uint16_t at) {
	if (at >= 0x8000) {
		board.sub.clock++;
		return at >= 0xF800 ? board.work[at & (WORK - 1)] : hw.program[at & 0x7FFF];
	}
	if (hw.keeps) {
		return at >> 8 == 0x10 ? board.kept[at & 0xFF] : 0;
	}
	return at == 0x1003 ? (uint8_t) *hw.port[SWITCHES1] : at == 0x1005 ? (uint8_t) *hw.port[SWITCHES2] : at == 0x1006 ? (uint8_t) *hw.port[SWITCHES3] : 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >= 0x8000) {
		board.sub.clock++;
		if (at >= 0xF800) {
			board.work[at & (WORK - 1)] = data;
		}
	} else if (at == 0x2000) {
		arcDacTo(&board.dac, STEPS, arcCycles(&board.stepClock, arcTicks(&board.subClock, board.sub.clock)), &voice);
		arcDacWrite(&board.dac, (uint8_t) ((data & 0xF0) | data >> 4));
	} else if (hw.keeps && at >> 8 == 0x10) {
		board.kept[at & 0xFF] = data;
	}
}

static uint8_t subIn(unsigned port) {
	(void) port;
	return 0xFF;
}

static void subOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) port, (void) data, (void) driven;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.subClock.hertz = SUB_HERTZ, board.subClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arc6801Loaded(&board.sub);
	psgLoaded(&board.psg), arcStreamLoaded(&noise);
	arcDacLoaded(&board.dac, STEPS), arcStreamLoaded(&voice);
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "TEST", "DSW1", "DSW2", "DSW3", "DEBUG" };
	static const struct ArcLayout letter = { 8, 8, 2, 512, 128, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	static const struct ArcLayout body = { 16, 16, 2, 256, 512, { 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11, 128, 129, 130, 131, 136, 137, 138, 139 },
		{ 0, 16, 32, 48, 64, 80, 96, 112, 256, 272, 288, 304, 320, 336, 352, 368 } };
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	bool const good = program && program->size >= 0x7800 && tiles && tiles->size >= 0x4000 && proms && proms->size >= COLORS;
	if (!good || !arcTilesLoad(&hw.letters, tiles, &letter) || !arcTilesLoad(&hw.bodies, tiles, &body)) {
		unload();
		snprintf(problem, size, "%s's ROMs aren't what its board needs", arcGame.set->name);
		return false;
	}
	hw.program = program->data;
	hw.keeps = !strcmp(machine, "nvram") || !strcmp(machine, "friskytb");
	for (unsigned i = 0; i < COLORS; i++) {
		static const uint8_t three[8] = { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0, 0x52, 0xAD, 0xFF };
		uint8_t const p = proms->data[i];
		hw.colors[i] = (uint32_t) three[p & 7] << 16 | (uint32_t) three[p >> 3 & 7] << 8 | two[p >> 6];
		hw.pens[i >> 2][i & 3] = i & 3 ? (uint16_t) i : (uint16_t) ARC_CLEAR;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.jumpers = *hw.port[DEBUG] != UINT32_MAX;  // (which is what a port reads as that the cabinet hasn't got)
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0x77FF, hw.program, NULL);
	arcZ80Map(&bus, 0x7800, 0x7FFF, board.work, board.work);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.tiles, NULL);
	arcZ80Map(&bus, 0x9800, 0x98FF, board.scroll, NULL);
	arcZ80Map(&bus, 0x9C00, 0x9FFF, board.looks, NULL);
	subBus = (struct Arc6801Bus) { .kind = !strcmp(machine, "friskytb") || !strcmp(machine, "sectznt") ? ARC_6802 : ARC_NSC8105, .read = subRead, .write = subWrite,
		.in = subIn, .out = subOut };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0x7800 };
	arcWatched[1] = (struct ArcWork) { board.tiles, MAP, 0x9000 };
	if (hw.keeps) {
		memset(board.kept, 0, KEPT);
		arcKept = (struct ArcKept) { board.kept, KEPT };
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise), arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void power(void) {
	static const uint8_t first[32] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 3, 0, 1 };  // (the settings, as MAME has them)
	uint8_t kept[KEPT];
	memcpy(kept, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, kept, KEPT);
	bool fresh = true;
	for (unsigned i = 0; i < KEPT; i++) {
		fresh = fresh && !kept[i];
	}
	if (hw.keeps && fresh) {
		memcpy(board.kept, first, sizeof(first));
	}
	clocksSet();
	arcZ80Power(&board.cpu);
	board.cpu.event = INT64_MAX, board.cpu.vector = 0xFF;
	arc6801Power(&board.sub, &subBus);
	board.sub.held = 1;
	psgPower(&board.psg), arcDacPower(&board.dac);
	arcStreamSet(&noise, arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.12);
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next. The two processors take turns of a line, which is often enough for how they wait for each other.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= (board.control & B_IRQ) && !board.late;
	board.late = 0;
	for (unsigned ticks = LINE; ticks <= TICKS_FRAME; ticks += LINE) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
		arc6801Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
	}
	drawTo(HEIGHT);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	psgTo(&board.psg, &wiring, end, &noise);
	arcDacTo(&board.dac, STEPS, end, &voice);
	unsigned const n = (noise.count < voice.count ? noise.count : voice.count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n), arcStreamMix(&voice, sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg, steps), arcDacFrame(&board.dac, steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arc6801Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard seicrossBoard = { "Nichibutsu's friskyt and seicross", load, unload, power, frame, mode };
