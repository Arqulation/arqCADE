/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midxunit.cpp and midtunit_v.cpp (BSD-3-Clause). */

// The X unit of 1994: a TMS34020 with the picture of the T unit, the ADSP-2105's sound board behind a UART, a converter for three guns, and a PIC16C57
// that proves the board by its serial number.

#include "../adc0844.h"
#include "../pic16c5x.h"
#include "midtvideo.h"
#include "midwaydcs.h"

#include <stdio.h>
#include <string.h>

enum { VIDEO = 0x80000, RAM = 0x100000, KEPT = 0x2000, WATCHED = 0x80000, PIC_CYCLE = 7680, LEVELS = 8, HASTE = 4444 };
enum { UART_MODE = 1, UART_DATA = 3, UART_STATE = 5, LOOPED = 0x66 };  // its registers; in this mode it hears itself

static struct {
	uint8_t kept[KEPT];
	struct Pic16c5x pic;
	int64_t picEarly;                                  // units by which its first cycle comes before the frame
	struct Later later;                                // what the game tells the PIC
	struct Adc0844 adc;
	uint8_t uart[8];
	uint8_t told, status;                              // on the PIC's pins
	uint8_t command, clocked;                          // on the ones that the game drives
	uint8_t spare[4];
} board;
static struct {
	const uint16_t* program;
	const uint32_t* ports[4];
	const uint32_t* levels[LEVELS];
	struct Pic16c5xBus pic;
	int64_t picAt;
} hw;
enum { COMMAND, CLOCK };                               // what comes later

// --- The PIC ---

static uint8_t picIn(unsigned port) {
	return port == 0 ? board.command : port == 2 ? !board.clocked : 0xFF;
}

static void picOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 1) {
		board.told = data;
	} else if (port == 2) {
		board.status = data >> 1 & 1;
	}
}

static void picRun(int64_t until) {
	pic16c5xRun(&board.pic, &hw.pic, until);
	hw.picAt = board.pic.clock;
}

static unsigned cpus(struct TurnsCpu* cpus) {
	cpus[0] = (struct TurnsCpu) { picRun, &hw.picAt, PIC_CYCLE, &board.pic.held, (int32_t) board.picEarly };
	return 1;
}

static void picTold(unsigned what, uint8_t data) {
	*(what == COMMAND ? &board.command : &board.clocked) = data;
}

static void tell(unsigned what, uint8_t data) {        // (in MAME it knows at once, whatever its own time is)
	if (arcMameLike) {
		picTold(what, data);
	} else {
		laterAdd(&board.later, midNow(), what, data);
		midStop();
	}
}

static uint8_t heard(uint8_t data) {                   // from the PIC, which has to come to this time
	if (!arcMameLike) {
		midStop();
	}
	return data;
}

// --- The sound's UART ---

static void answers(bool there) {
	if (board.uart[UART_MODE] != LOOPED) {
		arc34010Irq(&mid.main, ARC_34010_INT2, there);
	}
}

static uint8_t soundRead(void) {
	if (arcMameLike && dcsControl() & DCS_OUTPUT_EMPTY) {
		mid.main.clock += HASTE;
	}
	midStop();
	return (uint8_t) dcsRead();
}

static uint8_t uartRead(unsigned n) {
	bool const loops = board.uart[UART_MODE] == LOOPED;
	unsigned const latches = dcsControl();
	unsigned const isEmpty = latches & DCS_INPUT_EMPTY ? 1 : 0, isFull = latches & DCS_OUTPUT_EMPTY ? 0 : 1;
	switch (n) {
	case 0: return 0x13;
	case UART_MODE:
		midStop();
		return loops ? 5 : (uint8_t) (isEmpty << 2 | isFull);
	case UART_DATA: return loops ? board.uart[n] : soundRead();
	case UART_STATE:
		midStop();
		return loops ? 5 : (uint8_t) (isEmpty | isFull << 2);
	default: return board.uart[n];
	}
}

static void uartWrite(unsigned n, uint8_t data) {
	if (n == UART_STATE) {
		soundRead();
	} else if (n == UART_DATA && board.uart[UART_MODE] != LOOPED) {
		dcsWrite(data, midNow());
		midStop();
	} else {
		board.uart[n] = data;
	}
}

// --- Memory: in words, two to each of the processor's; most devices are on the first half only ---

static uint16_t memoryRead(uint32_t at) {
	unsigned const half = at >> 4 & 1;
	switch (at >> 24) {
	case 0x00: return at < 0x00400000 ? midTHalfRead(at, false) : at >= 0x00800000 && at < 0x00C00000 ? midTHalfRead(at, true) : 0;
	case 0x60:
		if (at < 0x60400020 && at >= 0x60400000) {
			return half ? 0 : (uint16_t) (heard(board.status) << 1 | board.adc.asks);
		} else if (at >= 0x60C00000 && at < 0x60C00080) {
			return (uint16_t) (*hw.ports[at >> 5 & 3] >> 16 * half);
		}
		return at >= 0x60C000E0 && at < 0x60C00100 && !half ? heard(board.told) : 0;
	case 0x80:
		if (half) {
			return 0;
		} else if (at >= 0x80800000 && at < 0x80800020) {
			return adc0844Read(&board.adc);
		}
		return at >= 0x80C00000 && at < 0x80C00100 ? uartRead(at >> 5 & 7) : 0;
	case 0xA0:
		if (at >= 0xA0440000 && at < 0xA0480000) {
			return half ? 0 : board.kept[(at - 0xA0440000) >> 5];
		}
		return at >= 0xA0800000 && at < 0xA0900000 ? mid.colors[at >> 5 & (MID_COLORS - 1)] : 0;
	case 0xC0: return (at & 0xFFBFFFFF) >= 0xC0800000 && (at & 0xFFBFFFFF) < 0xC0800100 ? midTBlitRead(at >> 4 & 15) : 0;
	default: return at >= 0xF8000000 && at < 0xFF000000 ? midTRomRead((at - 0xF8000000) >> 3) : 0;
	}
}

static void memoryWrite(uint32_t at, uint16_t data) {
	unsigned const half = at >> 4 & 1;
	switch (at >> 24) {
	case 0x00:
		if (at < 0x00400000 || (at >= 0x00800000 && at < 0x00C00000)) {
			midTHalfWrite(at, data, at >= 0x00800000);
		}
		break;
	case 0x40:
		if (at >= 0x40C00000) {
			dcsHold(data & 2, midNow());
			midStop();
		}
		break;
	case 0x60:
		if (half) {
			break;
		} else if (at >= 0x60400000 && at < 0x60400020) {
			tell(CLOCK, data >> 1 & 1);
		} else if (at >= 0x60C000E0 && at < 0x60C00100) {
			tell(COMMAND, data & 15);
		}
		break;
	case 0x80:
		if (half) {
			break;
		} else if (at >= 0x80800000 && at < 0x80800020) {
			adc0844Start(&board.adc, (uint8_t) data, midNow(), ADC0844_MICROSECONDS * (MID_SECOND / 1000000));
			midStop();
		} else if (at >= 0x80C00000 && at < 0x80C00100) {
			uartWrite(at >> 5 & 7, (uint8_t) data);
		}
		break;
	case 0xA0:
		if (half) {
			break;
		} else if (at >= 0xA0440000 && at < 0xA0480000) {
			board.kept[(at - 0xA0440000) >> 5] = (uint8_t) data;
		} else if (at >= 0xA0800000 && at < 0xA0900000) {
			mid.colors[at >> 5 & (MID_COLORS - 1)] = data;
		}
		break;
	case 0xC0:
		if ((at & 0xFFBFFFFF) >= 0xC0800000 && (at & 0xFFBFFFFF) < 0xC0800100) {
			midTBlitWrite(at >> 4 & 15, data);
		}
		break;
	default: break;
	}
}

static void lineDraw(const struct Arc34010Line* line, uint16_t* colors) {
	uint32_t const at = ((uint32_t) line->row << 16 | (uint32_t) line->column) >> 3;
	const uint16_t* const from = midVideo + (at & 0x3FE00);
	unsigned x = at & (MID_ROW - 1);
	for (int left = line->right - line->left; left > 0; x = 0) {  // (past the row's end it starts again)
		int const count = left < (int) (MID_ROW - x) ? left : (int) (MID_ROW - x);
		for (int i = 0; i < count; i++) {
			colors[i] = from[x + (unsigned) i] & 0x7FFF;
		}
		colors += count, left -= count;
	}
}

// --- The board ---

static int64_t next(void) {
	int64_t const later = laterNext(&board.later);
	return later < board.adc.done ? later : board.adc.done;
}

static void happen(int64_t now) {
	struct LaterOne one;
	while (laterTake(&board.later, now, &one)) {
		picTold(one.what, one.data);
	}
	if (board.adc.done <= now) {
		uint8_t levels[LEVELS];
		for (unsigned i = 0; i < LEVELS; i++) {
			levels[i] = hw.levels[i] ? (uint8_t) *hw.levels[i] : 0xFF;
		}
		adc0844Done(&board.adc, levels, LEVELS);
	}
}

static void loaded(void) {
	board.status &= 1, board.command &= 15, board.clocked &= 1, board.adc.asks &= 1;
	board.adc.done = board.adc.done < 0 ? INT64_MAX : board.adc.done;
	board.picEarly = board.picEarly < 0 || board.picEarly >= PIC_CYCLE ? 0 : board.picEarly;
	laterLoaded(&board.later);
	pic16c5xLoaded(&board.pic);
	hw.picAt = board.pic.clock;
}

static void power(void) {
	memset((char*) &board + sizeof(board.kept), 0, sizeof(board) - sizeof(board.kept));
	midTVideoPower();
	pic16c5xPower(&board.pic, &hw.pic);
	adc0844Power(&board.adc);
	hw.picAt = 0;
}

static void reset(void) {
	board.command = board.clocked = board.told = board.status = 0;
}

static void frame(int64_t units) {
	int64_t const whole = units + board.picEarly;
	board.picEarly = whole % PIC_CYCLE;
	board.pic.clock -= whole / PIC_CYCLE;
	hw.picAt = board.pic.clock;
	board.adc.done -= board.adc.done == INT64_MAX ? 0 : units;
	laterFrame(&board.later, units);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[4] = { "IN0", "IN1", "IN2", "DSW" };
	static const char* const guns[] = { "AN0", "AN1", "AN2", "AN3", "AN4", "AN5" };
	static const struct DcsWiring dcs = { DCS_2K_UART, MID_SECOND, 1.0, answers };
	const struct ArcMemory* const pic = arcMemory("pic");
	const struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	if (pic->size < 0x1000 || program->size < 0x200000) {
		snprintf(problem, size, "Its programs aren't there.");
		return false;
	}
	hw.program = (const uint16_t*) (const void*) program->data;
	hw.pic = (struct Pic16c5xBus) { .program = (const uint16_t*) (const void*) pic->data, .mask = 0x7FF, .banked = true, .three = true, .in = picIn, .out = picOut };
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < sizeof(guns) / sizeof(guns[0]); i++) {
		hw.levels[i] = arcPort(guns[i]);
	}
	midBus.is34020 = true;
	arc34010Map(&midBus, 0x20000000, 0x20FFFFFF, midRam, midRam);
	arc34010Map(&midBus, 0xFF000000, 0xFFFFFFFF, hw.program, NULL);
	if (!midTVideoLoad(true, problem, size) || !dcsLoad(&dcs, problem, size)) {
		return false;
	}
	arcStatePart(&board, sizeof(board), NULL);
	arcKept.data = board.kept, arcKept.size = sizeof(board.kept);
	arcWatched[0].size = WATCHED;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) mid.colors, sizeof(mid.colors), 0 };
	return true;
}

static const struct MidSound dcs = { dcsPower, dcsReset, dcsCpus, dcsNext, dcsHappen, dcsMix, dcsFrame, &dcsFineUntil };
const struct MidMachine midXunit = { .name = "midxunit", .program = "maincpu", .cycle = 120, .dot = 150, .clockDots = 1, .dots = 506, .left = 101, .right = 501,
	.lines = 289, .top = 20, .bottom = 274, .video = VIDEO, .ram = RAM, .command = MID_T_COMMAND, .sound = &dcs, .read = memoryRead, .write = memoryWrite,
	.line = lineDraw, .load = load, .power = power, .reset = reset, .loaded = loaded, .cpus = cpus, .next = next, .happen = happen, .frame = frame };
