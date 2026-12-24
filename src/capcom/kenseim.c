/* Copyright (c) David Haywood, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's capcom/kenseim.cpp (BSD-3-Clause). */

// The board beside a CPS1 that makes a cabinet with two rows of moles of it: a TMPZ84C011 (a Z80 with four counters and five ports) reads the
// coins, the switches and which moles are hit, raises and drops the moles, and tells the CPS1 what to show through the wires that are its joysticks
// elsewhere. The CPS1 answers with its coin outputs.

#include "kenseim.h"

#include <string.h>

#include "../ppi.h"
#include "../z80ctc.h"

enum { HERTZ = 8000000, PORTS = 5, PORT_C = 2, PORT_D = 3, PORT_E = 4 };

static struct {
	const uint8_t* rom;
	const uint32_t* in[7];  // the two rows of switches, the cabinet, and each side's moles
} hw;

static struct {
	uint8_t ram[0x8000];
	uint8_t latch[PORTS], driven[PORTS];  // the Z80's ports, and which of their lines are outputs
	uint8_t answers;                      // the CPS1's: ACK, ST2, ST3, ST4 in bits 4 to 7
	uint8_t clocked, held;                // the meters' lines
	uint32_t shifted, meters;
	struct ArcPpi ppi[2];
	struct Z80Ctc ctc;
} board;

static struct ArcZ80 z80_;
static struct ArcZ80Bus bus;
static struct ArcClock clock_;

static void ctcAsks(void) {
	int const vector = z80CtcAsks(&board.ctc);
	z80_.irq = vector >= 0;
	z80_.vector = (uint8_t) (vector < 0 ? 0xFF : vector);
	z80_.event = z80CtcNext(&board.ctc);
}

static void event(int64_t cycle) {
	z80CtcTo(&board.ctc, cycle, NULL);
	ctcAsks();
}

static void taken(void) {
	z80CtcTaken(&board.ctc);
	ctcAsks();
}

static void returned(void) {
	z80CtcReturned(&board.ctc);
	ctcAsks();
}

static void portWrite(unsigned n, uint8_t data) {
	board.latch[n] = data;
	if (n == PORT_C) {
		arcCoinLocks(1, !(data & board.driven[n] & 0x10));  // (bit 5 counts the coins)
	}
}

static uint8_t portRead(unsigned n) {
	uint8_t const outside = (uint8_t) (n < PORT_D ? *hw.in[n] : n == PORT_D ? board.answers : 0);
	return (uint8_t) ((outside & ~board.driven[n]) | (board.latch[n] & board.driven[n]));
}

// The meters' lamps are at the end of shift registers: bit 0 is the data, bit 1 the clock, and both 1 and 2 show what has come
static void metersWrite(uint8_t data) {
	if (!(data & 8)) {
		return;
	}
	if (!(data & 2)) {
		board.held = data & 5;
	} else if (data & 4) {
		board.meters = board.shifted;
		board.held = 0, board.shifted = 0;
	} else if (!board.clocked) {
		board.shifted = (board.shifted << 1 | (board.held & 1)) & 0xFFFFF;
	}
	board.clocked = data >> 1 & 1;
}

static uint8_t in(uint16_t address) {
	uint8_t const at = (uint8_t) address;
	switch (at) {
	case 0x10: case 0x11: case 0x12: case 0x13:
		z80CtcTo(&board.ctc, arcZ80Now(), NULL);
		return z80CtcRead(&board.ctc, at & 3, arcZ80Now());
	case 0x20: case 0x21: case 0x22: case 0x23:
		return arcPpiRead(&board.ppi[0], at & 3, 0xFF);
	case 0x24: case 0x25: case 0x26: case 0x27:
		return arcPpiRead(&board.ppi[1], at & 3, (at & 3) < 2 ? (uint8_t) *hw.in[3 + (at & 3)] : 0xFF);
	case 0x30: return portRead(PORT_D);
	case 0x34: return board.driven[PORT_D];
	case 0x40: return portRead(PORT_E);
	case 0x44: return board.driven[PORT_E];
	case 0x50: case 0x51: case 0x52: return portRead(at & 3);
	case 0x54: case 0x55: case 0x56: return board.driven[at & 3];
	default: return 0xFF;
	}
}

static void out(uint16_t address, uint8_t data) {
	uint8_t const at = (uint8_t) address;
	switch (at) {
	case 0x10: case 0x11: case 0x12: case 0x13:
		z80CtcTo(&board.ctc, arcZ80Now(), NULL);
		z80CtcWrite(&board.ctc, at & 3, data, arcZ80Now());
		ctcAsks();
		break;
	case 0x20: case 0x21: case 0x22: case 0x23:
		arcPpiWrite(&board.ppi[0], at & 3, data);
		if (at & 2) {
			metersWrite(arcPpiPins(&board.ppi[0], 2, 0xFF));
		}
		break;
	case 0x24: case 0x25: case 0x26: case 0x27:
		arcPpiWrite(&board.ppi[1], at & 3, data);
		break;
	case 0x30: portWrite(PORT_D, data); break;
	case 0x34: board.driven[PORT_D] = data; break;
	case 0x40: portWrite(PORT_E, data); break;
	case 0x44: board.driven[PORT_E] = data; break;
	case 0x50: case 0x51: case 0x52: portWrite(at & 3, data); break;
	case 0x54: case 0x55: case 0x56: board.driven[at & 3] = data; break;
	default: break;
	}
}

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0xFF;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void loaded(void) {
	arcZ80Loaded(&z80_);
	z80CtcLoaded(&board.ctc);
	board.clocked &= 1, board.held &= 5, board.answers &= 0xF0;
	board.shifted &= 0xFFFFF, board.meters &= 0xFFFFF;
	clock_.hertz = HERTZ, clock_.rest %= clock_.base;
	ctcAsks();
}

bool kenseiLoad(uint64_t second) {
	static const char* const tags[] = { "DSW1", "DSW2", "CAB-IN", "MOLEA", "MOLEB" };
	const struct ArcMemory* const rom = arcMemory("gamecpu");
	if (!rom || rom->size < 0x8000) {
		return false;
	}
	hw.rom = rom->data;
	for (unsigned i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out;
	bus.event = event, bus.acknowledge = taken, bus.returned = returned;
	arcZ80Map(&bus, 0, 0x7FFF, hw.rom, NULL);
	arcZ80Map(&bus, 0x8000, 0xFFFF, board.ram, board.ram);
	arcClockSet(&clock_, HERTZ, second);
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	arcStatePart(&clock_, sizeof(clock_), loaded);
	return true;
}

void kenseiPower(uint64_t second) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&clock_, HERTZ, second);
	arcZ80Power(&z80_);
	arcPpiReset(&board.ppi[0]);
	arcPpiReset(&board.ppi[1]);
	z80CtcPower(&board.ctc);
	portWrite(PORT_C, 0);
	ctcAsks();
}

void kenseiTo(uint64_t ticks) {
	arcZ80Run(&z80_, &bus, arcCycles(&clock_, ticks));
}

void kenseiFrame(uint64_t ticks) {
	kenseiTo(ticks);
	int64_t const cycles = arcClockFrame(&clock_, ticks);
	arcZ80Frame(&z80_, cycles);
	z80CtcFrame(&board.ctc, cycles);
	ctcAsks();
}

uint16_t kenseiIn(unsigned n, uint16_t outside) {
	uint8_t const d = board.latch[PORT_D] & board.driven[PORT_D], e = board.latch[PORT_E] & board.driven[PORT_E];
	if (n) {                                                         // D5 to D8 and D1 to D4, 0 for a 1
		return (uint16_t) ((outside & ~0xF0F) | (~(e >> 4 | e << 8) & 0xF0F));
	}
	return (uint16_t) ((outside & ~0x34) | (~((d & 1) << 2 | (d & 6) << 3) & 0x34));  // D9, REQ and LVM
}

void kenseiAnswer(uint16_t data) {
	board.answers = (uint8_t) ((data >> 8 & 1) << 4 | (data >> 10 & 3) << 5 | (data >> 9 & 1) << 7);  // ACK, ST2, ST3, ST4
}

struct KenseiPanel kenseiPanel(void) {
	return (struct KenseiPanel) {
		{ (uint8_t) (~arcPpiPins(&board.ppi[0], 0, 0xFF) & 0x3F), (uint8_t) (~arcPpiPins(&board.ppi[0], 1, 0xFF) & 0x3F) },
		{ !(board.latch[PORT_C] & board.driven[PORT_C] & 0x80), !(board.latch[PORT_C] & board.driven[PORT_C] & 0x40) }, board.meters,
	};
}
