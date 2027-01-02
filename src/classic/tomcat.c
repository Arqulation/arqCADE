/* Copyright (c) Mariusz Wojcieszek
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/tomcat.cpp (BSD-3-Clause). */

// A prototype of Atari's of 1985 with a vector screen: a 68010, and a TMS320C10 whose program is in RAM that both have, and for which the 68010 stands
// still until it takes up its sums. The sound board's program is lost, so it is silent. Time is in ticks of 12.096 MHz.

#include "tomcat.h"
#include "avgdvg.h"
#include "../adc0808.h"
#include "../m48t35.h"
#include "../tms32010.h"

#include <stdio.h>
#include <string.h>

enum {
	FRAME = AVG_HERTZ / 40, IRQ = AVG_HERTZ / 300, SLICE = AVG_HERTZ / 4000, CYCLE = 2, DSP_HERTZ = 4000000, CONVERSION = ADC0808_CLOCKS * 16, SAMPLES = 1200,
	LIST = 0x4000, SHARED = 0x2000, DSP_WORDS = 0x1000, RAM = 0x1000, KEPT = 0x800,
};

static struct {
	struct Arc68k cpu;
	struct Tms32010 dsp;
	struct Avg avg;
	struct Adc0808 converter;
	struct M48t35 calendar;
	struct ArcClock clock, dspClock;
	int64_t irqAt;
	uint16_t list[LIST / 2], shared[SHARED / 2], ram[RAM / 2];
	uint8_t latch;
	uint8_t asks, idles;                                   // the 68010 wants sums done; the TMS320C10 has none
	uint8_t spare[5];
} board;
static uint8_t kept[2][KEPT];                              // the calendar's RAM, and the other one
static struct {
	const uint32_t *in, *stick[2];
	uint16_t rom[0x8000];
} hw;
static struct Arc68kBus bus;
static struct Tms32010Bus dspBus;

static int64_t now(void) {
	return (int64_t) arcTicks(&board.clock, arc68kNow());
}

static uint16_t listRead(unsigned at) {
	uint16_t const word = board.list[(at & (LIST - 1)) >> 1];
	return at & 1 ? word & 0xFF : word >> 8;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	switch (at >> 12) {
	case 0x402: return mask & 0x00FF ? adc0808Read(&board.converter) : 0;
	case 0x404:
		avgTo(&board.avg, now());
		return mask & 0xFF00 ? (uint16_t) ((*hw.in & 0xFE) | avgDone(&board.avg)) << 8 : 0;
	case 0x408: return board.idles ? 0 : 0x0200;
	case 0x40A:
		board.asks = 1, board.cpu.held = 1;
		arc68kStop();
		return 0;
	case 0xFFD: {
		unsigned const n = at >> 1 & (KEPT - 1);
		return (uint16_t) (m48t35Read(&board.calendar, kept[0], KEPT, (uint16_t) n) << 8 | kept[1][n]);
	}
	default: return 0xFFFF;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	switch (at >> 12) {
	case 0x402:
		if (mask & 0x00FF && data & 8) {
			adc0808Start(&board.converter, data & 7, now(), CONVERSION);
		}
		break;
	case 0x404:
		avgTo(&board.avg, now());
		avgGo(&board.avg, now());
		break;
	case 0x406:
		avgTo(&board.avg, now());
		avgReset(&board.avg);
		break;
	case 0x40A: arc68kIrq(&board.cpu, 0); break;
	case 0x40E: {
		unsigned const which = at >> 1 & 7;
		board.latch = (uint8_t) ((board.latch & ~(1 << which)) | (at >> 4 & 1) << which);
		if (which == 2) {
			bool const runs = board.latch & 4;
			board.asks = runs ? 0 : board.asks;
			if (runs && board.dsp.held) {
				tms32010Reset(&board.dsp);
			}
			board.dsp.held = !runs;
		}
		break;
	}
	case 0xFFD: {
		unsigned const n = at >> 1 & (KEPT - 1);
		if (mask & 0xFF00) {
			m48t35Write(&board.calendar, kept[0], KEPT, (uint16_t) n, (uint8_t) (data >> 8));
		}
		kept[1][n] = mask & 0x00FF ? (uint8_t) data : kept[1][n];
		break;
	}
	default: break;
	}
}

static uint16_t dspIn(unsigned port) {
	(void) port;
	return 0xFFFF;
}

static void dspOut(unsigned port, uint16_t data) {
	(void) port, (void) data;
}

static bool dspAsked(void) {                               // its program starts with two tests of this pin: it waits at the first, and begins at the second
	if (board.dsp.pc == 1 && !board.idles) {
		board.idles = 1, board.asks = 0;
	} else if (board.dsp.pc == 3) {
		if (board.asks) {
			board.idles = board.asks = 0, board.cpu.held = 0;
		}
		return false;
	}
	return !board.asks;
}

static void tableWrite(uint16_t at, uint16_t data) {
	board.shared[at & (DSP_WORDS - 1)] = data;
}

static void stateLoaded(void) {
	arcClockRate(&board.clock, (uint64_t) AVG_HERTZ / CYCLE * arcCpuPercent / 100, AVG_HERTZ);
	arcClockRate(&board.dspClock, DSP_HERTZ, AVG_HERTZ);
	arc68kLoaded(&board.cpu);
	tms32010Loaded(&board.dsp);
	avgLoaded(&board.avg);
	board.irqAt = board.irqAt < 1 || board.irqAt > IRQ ? IRQ : board.irqAt;
	board.asks &= 1, board.idles &= 1;
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const steps = arcMemory("avg:prom");
	if (!program || program->size < 0x10000 || !steps || steps->size < 0x100) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 0x8000; i++) {
		hw.rom[i] = (uint16_t) (program->data[2 * i] << 8 | program->data[2 * i + 1]);
	}
	hw.in = arcPort("IN0"), hw.stick[0] = arcPort("STICKY"), hw.stick[1] = arcPort("STICKX");
	arcOutput.frameRate = (double) AVG_HERTZ / FRAME;
	arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	struct AvgWiring wiring = { .kind = AVG_BRIGHT, .read = listRead, .steps = steps->data, .area = { 0, 280, 0, 250 } };
	avgLoad(&wiring);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.isTen = true;
	arc68kMap(&bus, 0x000000, 0x00FFFF, hw.rom, NULL);
	arc68kMap(&bus, 0x800000, 0x803FFF, board.list, board.list);
	arc68kMap(&bus, 0xFFA000, 0xFFBFFF, board.shared, board.shared);
	arc68kMap(&bus, 0xFFC000, 0xFFCFFF, board.ram, board.ram);
	dspBus = (struct Tms32010Bus) { .program = board.shared, .mask = DSP_WORDS - 1, .words = 144, .in = dspIn, .out = dspOut, .bio = dspAsked, .table = tableWrite };

	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xFFC000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.shared, SHARED, 0xFFA000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.list, LIST, 0x800000 };
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept[0], sizeof(kept) };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	return true;
}

static void unload(void) {
	arcVectorFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, (uint64_t) AVG_HERTZ / CYCLE * arcCpuPercent / 100, AVG_HERTZ);
	arcClockSet(&board.dspClock, DSP_HERTZ, AVG_HERTZ);
	board.shared[0] = board.shared[2] = 0xF600;            // (without this it runs wild before it has a program)
	m48t35Set(&board.calendar, arcTime());
	arc68kPower(&board.cpu, &bus);
	tms32010Power(&board.dsp);
	avgPower(&board.avg);
	avgReset(&board.avg);
	board.irqAt = IRQ, board.converter.result = 0xFF;
}

static void frame(void) {
	arcClockRate(&board.clock, (uint64_t) AVG_HERTZ / CYCLE * arcCpuPercent / 100, AVG_HERTZ);
	for (int64_t at = 0; at < FRAME;) {
		int64_t const next = avgNext(&board.avg);
		int64_t to = at - at % SLICE + SLICE;
		to = next > at && next < to ? next : to;
		to = board.converter.busy && board.converter.done > at && board.converter.done < to ? board.converter.done : to;
		to = board.irqAt > at && board.irqAt < to ? board.irqAt : to;
		if (board.cpu.held) {
			board.cpu.clock = arcCycles(&board.clock, (uint64_t) to);
		} else {
			arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) to));
		}
		tms32010Run(&board.dsp, &dspBus, arcCycles(&board.dspClock, (uint64_t) to));
		at = to;
		avgTo(&board.avg, at);
		if (board.converter.busy && board.converter.done <= at) {
			adc0808Done(&board.converter, board.converter.input < 2 ? (uint8_t) *hw.stick[board.converter.input] : 0xFF);
		}
		if (board.irqAt <= at) {
			board.irqAt += IRQ;
			arc68kIrq(&board.cpu, 1);
		}
	}
	arcVectorShow();

	static int32_t sums[2 * SAMPLES];
	arcSoundFinish(sums, SAMPLES);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, FRAME));
	board.dsp.clock -= arcClockFrame(&board.dspClock, FRAME);
	avgFrame(&board.avg, FRAME);
	m48t35Run(&board.calendar, FRAME, AVG_HERTZ);
	board.irqAt -= FRAME;
	board.converter.done -= board.converter.busy ? FRAME : 0;
}

static void mode(void) {
}

const struct ArcBoard tomcatBoard = { "Atari's vector board with a TMS320C10", load, unload, power, frame, mode };
