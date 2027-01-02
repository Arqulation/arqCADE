/* Copyright (c) Jarek Burczynski, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's alpha/shougi.cpp (GPL-2.0+). */

// Alpha Denshi's board of 1982 for a board game: two Z80s that share a RAM and an interrupt, an ALPHA-8201, a picture of 256 by 256 dots of four bits each,
// and an AY-3-8910

#include "shougi.h"
#include "../alpha8201.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAMES = 60, TICKS_FRAME = 1000000, BASE_HERTZ = TICKS_FRAME * FRAMES, CPU_HERTZ = 2500000, PSG_HERTZ = 1250000,
	HELPER_HERTZ = CPU_HERTZ / 8 / ALPHA8201_CLOCKS,
	SLICE = 500,                         // ticks that one Z80 runs ahead of the other: about 21 cycles
	SIDE = 256, HUES = 32, VIDEO = 0x8000, PATIENCE = 16, PSG_STEPS = 4,
};
enum Port { P1, P2, DSW, PORTS };
enum Line { SHARED = 0x01, INTERRUPT = 0x02, HELPER_GO = 0x08, HELPER_BUS = 0x10 };  // of the main Z80's latch

static struct {
	struct ArcZ80 cpu, sub;
	struct ArcClock clock, subClock, helperClock, psgClock;
	struct Alpha8201 helper;
	struct Psg psg;
	uint8_t ram[0x400], shared[0x400], video[VIDEO];
	uint8_t lines;
	uint8_t asked;                       // the interrupt's line is on
	uint8_t blanks;                      // since the watchdog was last reset
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* helperRom;
	uint32_t hues[HUES];
} hw;
static struct ArcZ80Bus bus, subBus;
static struct ArcStream notes;
static const struct PsgWiring wiring = { .steps = PSG_STEPS };

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void helperTo(uint64_t ticks) {
	alpha8201Run(&board.helper, hw.helperRom, arcCycles(&board.helperClock, ticks));
}

static void psgToNow(void) {
	psgTo(&board.psg, &wiring, arcCycles(&board.psgClock, nowTicks()), &notes);
}

static void line(uint8_t which, bool on) {
	if (on == ((board.lines & which) != 0)) {
		return;
	}
	board.lines ^= which;
	if (which == INTERRUPT && !on) {
		board.asked = 0;
	} else if (which == HELPER_GO) {
		helperTo(nowTicks());
		alpha8201Go(&board.helper, on);
	} else if (which == HELPER_BUS) {        // (off: the chip has the RAM)
		helperTo(nowTicks());
		alpha8201Bus(&board.helper, !on);
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at >= 0x7000 && at < 0x7400) {
		helperTo(nowTicks());
		return board.helper.shared[at & 0x3FF];
	}
	return at == 0x4800 ? (uint8_t) *hw.port[DSW] : at == 0x5000 ? (uint8_t) *hw.port[P1] : at == 0x5800 ? (uint8_t) *hw.port[P2] : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0x7000 && at < 0x7400) {
		helperTo(nowTicks());
		board.helper.shared[at & 0x3FF] = data;
	} else if (at >= 0x4800 && at < 0x4810) {  // (the address has the line and its new level)
		line((uint8_t) (1u << (at & 7)), at >> 3 & 1);
	} else if (at == 0x5800) {
		board.blanks = 0;
	} else if (at == 0x6000) {
		psgToNow();
		psgAddress(&board.psg, data);
	} else if (at == 0x6800) {
		psgToNow();
		psgWrite(&board.psg, &wiring, data);
	}
}

static uint8_t subIn(uint16_t port) {
	return (port & 0xFF) == 0 ? board.lines & SHARED : 0;
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void show(void) {
	uint32_t* const to = arcPicture;
	for (unsigned i = 0; i < VIDEO / 2; i++) {
		unsigned const across = i >> 8, down = i & 0xFF, hues = board.video[i], dots = board.video[VIDEO / 2 + i];
		for (unsigned x = 0; x < 4; x++) {
			to[(255 - down) * SIDE + 255 - (across * 4 + x)] = hw.hues[(dots >> x & 1) | (dots >> (x + 4) & 1) << 1 | (hues >> x & 1) << 2 | (hues >> (x + 4) & 1) << 3];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockRate(&board.subClock, (uint64_t) CPU_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockRate(&board.helperClock, HELPER_HERTZ, BASE_HERTZ);
	arcClockRate(&board.psgClock, PSG_HERTZ / 2, (uint64_t) BASE_HERTZ * PSG_CLOCKS / 2);
}

static void stateLoaded(void) {
	clocksSet();
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sub);
	alpha8201Loaded(&board.helper);
	psgLoaded(&board.psg);
	arcStreamLoaded(&notes);
	board.asked &= 1, board.late &= 1, board.blanks %= PATIENCE;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void huesMake(const uint8_t* prom) {
	static const struct ArcWire wires[3] = { { 3, { 1000, 470, 220 }, 1000, 0 }, { 3, { 1000, 470, 220 }, 1000, 0 }, { 2, { 470, 220 }, 1000, 0 } };
	static uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < HUES; i++) {
		hw.hues[i] = (uint32_t) levels[0][prom[i] & 7] << 16 | (uint32_t) levels[1][prom[i] >> 3 & 7] << 8 | levels[2][prom[i] >> 6];
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sub = arcMemory("sub"), *const helper = arcMemory("alpha_8201:mcu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x4000 || !sub || sub->size < 0x6000 || !helper || helper->size < ALPHA8201_ROM || !proms || proms->size < HUES) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.helperRom = helper->data;
	huesMake(proms->data);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = mainRead, bus.writeOther = mainWrite, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x3FFF, program->data, NULL);
	arcZ80Map(&bus, 0x4000, 0x43FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x7800, 0x7BFF, board.shared, board.shared);
	arcZ80Map(&bus, 0x8000, 0xFFFF, board.video, board.video);
	memset(&subBus, 0, sizeof(subBus));
	subBus.readOther = nothing, subBus.writeOther = nowhere, subBus.in = subIn, subBus.out = nowhere;
	arcZ80Map(&subBus, 0x0000, 0x5FFF, sub->data, NULL);
	arcZ80Map(&subBus, 0x6000, 0x63FF, board.shared, board.shared);

	arcOutput.width = SIDE, arcOutput.height = SIDE;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.shared, sizeof(board.shared), 0x7800 };
	arcWatched[2] = (struct ArcWork) { board.video, VIDEO, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sub);
	alpha8201Power(&board.helper);
	alpha8201Bus(&board.helper, true);
	psgPower(&board.psg);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 0.30 / 2);
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

// What the watchdog does. The memories keep what they hold.
static void restart(void) {
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.sub);
	board.lines = board.asked = board.blanks = board.cpu.nmi = board.sub.nmi = 0;
	helperTo(0);
	alpha8201Go(&board.helper, false);
	alpha8201Bus(&board.helper, true);
}

static void blank(void) {
	if (++board.blanks >= PATIENCE) {
		restart();
	} else if (board.lines & INTERRUPT && !board.asked) {
		board.asked = board.cpu.nmi = board.sub.nmi = 1;
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		blank();
	}
	board.late = 0;
	for (uint32_t at = SLICE; at <= TICKS_FRAME; at += SLICE) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, at));
		arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, at));
	}
	helperTo(TICKS_FRAME);
	show();
	psgTo(&board.psg, &wiring, arcCycles(&board.psgClock, TICKS_FRAME), &notes);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	psgFrame(&board.psg, arcClockFrame(&board.psgClock, TICKS_FRAME));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
	board.helper.clock -= arcClockFrame(&board.helperClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard shougiBoard = { "Alpha Denshi's board of 1982 for a board game", load, unload, power, frame, mode };
