/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segag80v.cpp and sega/segag80v_v.cpp (BSD-3-Clause). */

// Sega's G-80 with pictures made of lines, of 1981 and 1982: the Z80 of the G-80 that has dots, its chip that scrambles where one instruction writes,
// and a vector generator of two boards that goes through a list of symbols in RAM forty times a second: each has a place, a size, an angle and a
// list of lines. A line is an angle too, looked up in a table of sines, and counted out step by step.

#include "segag80v.h"
#include "../vector.h"
#include "g80.h"
#include "g80sound.h"
#include "usb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 15468480 / 4, FRAMES = 40, CYCLES_FRAME = BASE_HERTZ / FRAMES,
	STEPS_FRAME = 15468480 / 6 / FRAMES, STEPS_PHASE = 16,  // the generator's clock: it draws a step of a line in one, and fetches a byte in 16
	CODE = 0xC000, RAM = 0x800, VECTORS = 0x1000, SINES = 0x400, COINS = 4,
	WAIT = 2, ACCESS = 4,
};
enum Port { D7D6, D5D4, D3D2, D1D0, FC, SERVICESW, COINS_FOUR, SPINNER, PORTS };
enum Panel { PLAIN, DIAL, FOUR };              // what port FC reads: switches, a dial, or the panels of players three and four and four coins

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock;
	uint32_t drawn;                        // ticks of this frame until the generator is done
	uint16_t product;                      // the multiplier's
	uint8_t factor[2];
	uint8_t chosen, count, sign, turned;   // the panel's: what FC reads; the dial's count and which way it last went; and that this frame's turn is in it
	uint8_t late, service;
	uint8_t coins, level;                  // the switches that the interrupt's flip-flops saw closed, or open
	uint8_t impulse[COINS], pushed;        // four coins' own, closed for a frame
	uint8_t spare[5];
	uint8_t ram[RAM], vectors[VECTORS];
} board;
static struct {
	enum G80Kind kind;
	enum Panel panel;
	unsigned chip;
	const uint32_t* port[PORTS];
	const uint8_t *program, *sines;
} hw;
static struct ArcZ80Bus bus;

// --- The picture ---

static uint8_t fetch(uint16_t* at) {
	return board.vectors[(*at)++ & (VECTORS - 1)];
}

// Where the beam is for the counters' values, which have a bit more than the screen: beyond its edges the beam stays there, and is off
static bool placed(uint16_t x, uint16_t y, int32_t* across, int32_t* down) {
	unsigned const place[2] = { (x & 0x7FFu) ^ 0x200, (y & 0x7FFu) ^ 0x200 };
	int32_t* const to[2] = { across, down };
	bool inside = true;
	for (unsigned i = 0; i < 2; i++) {
		unsigned const beyond = place[i] & 0x600;
		inside &= beyond != 0x200 && beyond != 0x400;
		*to[i] = (int32_t) ((beyond == 0x200 ? 0 : beyond == 0x400 ? 0x3FF : place[i] & 0x3FF) - (i ? 96 : 0)) * 65536;
	}
	return inside;
}

static uint32_t colored(unsigned bits) {
	return (bits >> 4 & 3) * 0x550000 | (bits >> 2 & 3) * 0x5500 | (bits & 3) * 0x55;
}

static int symbolDraw(uint16_t x, uint16_t y, uint16_t at, uint16_t angle, unsigned size, int left) {
	int32_t across, down;
	bool inside = placed(x, y, &across, &down);
	if (inside) {
		arcVectorAdd(across, down, 0, 0);
	}
	while (left >= 0) {
		uint8_t const look = fetch(&at);
		unsigned length = fetch(&at) * size >> 7;
		unsigned turn = fetch(&at);
		turn += (fetch(&at) & 3u) << 8;
		turn += angle;
		uint8_t const stepX = hw.sines[(turn & 0x1FF) << 1], stepY = hw.sines[((turn + 0x100) & 0x1FF) << 1];
		unsigned const goX = stepX + (stepX >> 7), goY = stepY + (stepY >> 7);
		uint16_t const wayX = turn & 0x200 ? 0xFFFF : 1, wayY = (turn + 0x100) & 0x200 ? 0xFFFF : 1;
		uint32_t const color = colored(look >> 1 & 0x3F);
		int const light = look & 1 ? 255 : 0;
		unsigned restX = 0, restY = 0;
		left -= 4 * STEPS_PHASE;
		inside = placed(x, y, &across, &down);
		for (; length && left >= 0; length--, left--) {
			restX += goX, restY += goY;
			x = (uint16_t) (x + wayX * (restX >> 8)), y = (uint16_t) (y + wayY * (restY >> 8));
			restX &= 0xFF, restY &= 0xFF;
			bool const now = placed(x, y, &across, &down);
			if (now != inside) {
				arcVectorAdd(across, down, now ? 0 : color, now ? 0 : light);
				inside = now;
			}
		}
		if (inside) {
			arcVectorAdd(across, down, color, light);
		}
		if (look & 0x80) {
			break;
		}
	}
	return left;
}

// All of a frame's symbols, from what is in RAM when the generator starts; returns how many of its steps they take.
static int symbolsDraw(void) {
	int left = STEPS_FRAME;
	uint16_t at = 0;
	arcVectorClear();
	while (left >= 0) {
		uint8_t const draw = fetch(&at);
		unsigned x = fetch(&at);
		x |= (fetch(&at) & 7u) << 8;
		unsigned y = fetch(&at);
		y |= (fetch(&at) & 7u) << 8;
		unsigned lines = fetch(&at);
		lines |= (fetch(&at) & 15u) << 8;
		unsigned angle = fetch(&at);
		angle |= (fetch(&at) & 3u) << 8;
		unsigned const size = fetch(&at);
		left -= 10 * STEPS_PHASE;
		if (draw & 1) {
			left = symbolDraw((uint16_t) (x | (x << 1 & 0x800)), (uint16_t) (y | (y << 1 & 0x800)), (uint16_t) lines, (uint16_t) angle, size, left);
		}
		if (draw & 0x80) {
			break;
		}
	}
	return STEPS_FRAME - left;
}

// --- The bus ---

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static bool usbThere(void) {
	return hw.kind == G80_TACSCAN || hw.kind == G80_STARTREK;
}

static uint8_t memoryRead(uint16_t at) {
	arcZ80Wait(WAIT);
	if (at < CODE) {
		return hw.program[at];
	} else if ((at & 0xF000) == 0xE000) {
		return board.vectors[at & (VECTORS - 1)];
	} else if ((at & 0xF800) == 0xC800) {
		return board.ram[at & (RAM - 1)];
	}
	return usbThere() && (at & 0xF000) == 0xD000 ? segaUsbProgramRead(at & 0xFFF) : 0;
}

static void memoryWrite(uint16_t at, uint8_t data) {
	arcZ80Wait(WAIT);
	if (at < CODE) {
		return;
	}
	at = g80Address(hw.chip, &bus, at);
	if ((at & 0xF000) == 0xE000) {
		board.vectors[at & (VECTORS - 1)] = data;
	} else if ((at & 0xF800) == 0xC800) {
		board.ram[at & (RAM - 1)] = data;
	} else if (usbThere() && (at & 0xF000) == 0xD000) {
		segaUsbProgramWrite(at & 0xFFF, data);
	}
}

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// Four coins' switches, a frame each
static uint8_t fourCoins(void) {
	uint8_t open = 0xFF;
	for (unsigned i = 0; i < COINS; i++) {
		open &= (uint8_t) ~((board.impulse[i] > 0) << i);
	}
	return open;
}

static uint8_t inputs(unsigned port) {
	uint64_t const ticks = now();
	bool const drawing = (ticks > ACCESS ? ticks - ACCESS : 0) < board.drawn;
	uint8_t rows[4] = { (uint8_t) ((input(D7D6) & ~0x20) | drawing << 5), input(D5D4), input(D3D2), input(D1D0) };
	if (hw.panel == FOUR) {
		rows[0] = (uint8_t) ((rows[0] & ~1) | (fourCoins() == 0xFF));
	}
	return g80Inputs(rows, port);
}

// The count goes up whichever way the dial is turned.
static uint8_t dial(void) {
	int const moved = (int8_t) input(SPINNER);
	if (moved && (arcMameLike || !board.turned)) {  // (MAME has this frame's turn in it again whenever the program looks)
		board.sign = moved < 0, board.count = (uint8_t) (board.count + abs(moved));
	}
	board.turned = 1;
	return (uint8_t) ~(board.count << 1 | board.sign);
}

static uint8_t panel(void) {
	if (hw.panel == DIAL && !(board.chosen & 1)) {
		return dial();
	} else if (hw.panel == FOUR) {
		unsigned const which = board.chosen & 15;
		return (uint8_t) ~(which == 14 ? input(FC) : which == 15 ? fourCoins() : 0);
	}
	return input(FC);
}

static uint8_t portRead(uint16_t place) {
	uint8_t const port = (uint8_t) place;
	if (port == 0xBE) {
		uint8_t const low = (uint8_t) board.product;
		board.product >>= 8;
		return low;
	} else if ((port & 0xFC) == 0xF8) {
		return inputs(port & 3);
	} else if (port == 0xFC) {
		return panel();
	}
	return g80SoundRead(now(), port, 0);
}

static void portWrite(uint16_t place, uint8_t data) {
	uint8_t const port = (uint8_t) place;
	if (port == 0xBD) {
		board.factor[0] = data;
	} else if (port == 0xBE) {
		board.factor[1] = data;
		board.product = (uint16_t) (board.factor[0] * data);
	} else if (port == 0xF8) {
		board.chosen = data;
	} else {
		g80SoundWrite(now(), port, data);
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- Loading ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) BASE_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	board.cpu.event = INT64_MAX;
	board.clock.rest %= BASE_HERTZ;
	clockSet();
	board.drawn = board.drawn > 2 * CYCLES_FRAME ? 0 : board.drawn;
	board.sign &= 1, board.turned &= 1, board.late &= 1, board.service &= 1, board.coins &= 7, board.level &= 7, board.pushed &= 15;
	for (unsigned i = 0; i < COINS; i++) {
		board.impulse[i] &= 1;
	}
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static const struct Machine {
	const char* name;                      // of the machine, or where two boards have one, of what MAME does to them at load
	uint8_t chip, kind, panel;
} machines[] = {
	{ "elim4", 76, G80_ELIM, FOUR }, { "elim2", 70, G80_ELIM, PLAIN }, { "spacfury", 64, G80_SPACFURY, PLAIN }, { "spacfurybl", 0, G80_SPACFURY, PLAIN },
	{ "zektor", 82, G80_ZEKTOR, DIAL }, { "tacscan", 76, G80_TACSCAN, DIAL }, { "startrek", 64, G80_STARTREK, DIAL },
};

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "D7D6", "D5D4", "D3D2", "D1D0", "FC", "SERVICESW", "COINS", "SPINNER" };
	static const struct ArcVectorArea area = { 512, 1536, 608, 1440 };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory* const sines = arcMemory("proms");
	const struct Machine* m = machines;
	const struct Machine* const end = machines + sizeof(machines) / sizeof(machines[0]);
	memset(&hw, 0, sizeof(hw));
	while (m < end && strcmp(m->name, arcGame.set->init)) {
		m++;
	}
	bool const right = m < end && program && program->size >= CODE && sines && sines->size >= SINES;
	if (right) {
		hw.kind = (enum G80Kind) m->kind, hw.panel = (enum Panel) m->panel, hw.chip = m->chip;
		hw.program = program->data, hw.sines = sines->data;
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (!right || !g80SoundLoad(hw.kind, BASE_HERTZ, problem, size)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	// Every access waits, so each goes through the board's own functions, but for opcodes.
	memset(&bus, 0, sizeof(bus));
	bus.readOther = memoryRead, bus.writeOther = memoryWrite, bus.in = portRead, bus.out = portWrite, bus.acknowledge = taken;
	for (unsigned page = 0; page < CODE >> 8; page++) {
		bus.fetch[page] = program->data + (page << 8);
	}
	for (unsigned page = 0; page < RAM >> 8; page++) {
		bus.fetch[0xC8 + page] = board.ram + (page << 8);
	}
	bus.longerOf = 1;

	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = g80SoundRate();
	arcVectorLoad(&area, ARC_VECTOR_POINTS, false, ARC_VECTOR_FLIP_Y);
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC800 };
	arcWatched[1] = (struct ArcWork) { board.vectors, sizeof(board.vectors), 0xE000 };
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clockSet();
	arcZ80Power(&board.cpu);
	g80SoundPower();
	arcVectorClear();
	board.late = arcMameLike;  // (MAME's first interrupt comes with its second picture)
	board.coins = 7, board.level = arcMameLike ? 0 : 7;  // (and its first coin makes none)
}

// Coins and the service button make an interrupt at once.
static void coinsLook(void) {
	uint8_t const open = (uint8_t) ((hw.panel == FOUR ? 3 : (input(D7D6) & 1) | (input(D7D6) >> 3 & 2)) | (input(D5D4) & 1) << 2);
	uint8_t const changed = open ^ board.coins;
	board.cpu.irq |= (changed & (uint8_t) ~open & board.level) != 0;
	board.level = (uint8_t) ((board.level & ~changed) | (open & changed));
	board.coins = open;
}

// From one of the generator's interrupts to the next
static void frame(void) {
	clockSet();
	bus.longer = arcMameLike ? 2 * WAIT : WAIT;  // (MAME has an opcode wait twice)
	bool const tested = input(SERVICESW) & 1;
	board.cpu.nmi |= tested && !board.service;
	board.service = tested, board.turned = 0;
	uint8_t const four = (uint8_t) ~input(COINS_FOUR) & 15;
	for (unsigned i = 0; i < COINS; i++) {
		board.impulse[i] = (four & ~board.pushed) >> i & 1;
	}
	board.pushed = four;
	coinsLook();
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, CYCLES_FRAME));
	g80SoundFrame(CYCLES_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, CYCLES_FRAME));
	board.drawn = (uint32_t) symbolsDraw() * 3 / 2;
	arcVectorShow();
}

static void mode(void) {
}

const struct ArcBoard segag80vBoard = { "Sega's G-80 (vector)", load, unload, power, frame, mode };
