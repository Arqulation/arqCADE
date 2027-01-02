/* Copyright (c) David Haywood, XingXing, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs_fear.cpp, igs/igs027a.cpp and igs/xamcu.cpp (BSD-3-Clause). */

// IGS's boards of 2003 to 2006 with an IGS027A (an ARM7 with 16 KB of ROM inside) that runs the whole game: 512 sprites on a background of one color, and a
// 80C51XA that takes orders for the sound and plays it on an ICS2115.

#include "igsfear.h"

#include "igs027key.h"
#include "../cpuarm.h"
#include "../cpuxa.h"
#include "../ics2115.h"
#include "../ticket.h"
#include "../v3021.h"

#include <stdio.h>
#include <string.h>

enum {
	ARM_HERTZ = 25000000, XA_HERTZ = 50000000 / 3, ICS_HERTZ = 33868800, SOUND_RATE = 48000,
	BASE_HERTZ = 50000000, FRAMES = 60, SLICES = 64,     // time is counted in the crystal's cycles
	WIDE = 640, HIGH = 480,
	INNER = 0x4000, SMALL = 0x400, KEPT = 0x10000, PROGRAM = 0x80000, VIDEO = 0x2000, COLORS = 0x4000, SPRITE = 0x10, BACKGROUND = 0x3FF,
	PROGRAM_AT = 0x08000000, VIDEO_AT = 0x38000000, COLORS_AT = 0x38004000,
	TIMERS = 2, TIMER_CYCLES = 4263, IRQ_XA = 3, KEYS = 5, PARTS = 0x100,
};
enum Port { IN0, IN1, DSW1, DSW2, BALL_X, BALL_Y, PORTS };

static struct {
	struct ArcArm arm;
	struct ArcXa xa;
	struct Ics2115 ics;
	struct V3021 calendar;
	struct ArcTicket ticket;
	struct ArcClock armClock, xaClock, icsClock;
	int64_t timer[TIMERS];                // the ARM's cycle at which each next asks, INT64_MAX for never
	uint32_t key[PARTS];                  // what the program's longwords are xored with
	uint32_t rest;                        // what the frames' lengths left over
	uint16_t order, answer[2];            // between the two processors
	uint8_t rate[TIMERS];
	uint8_t fiqOn, fiqLine;
	uint8_t irqOff, irqIdle;              // the ARM's interrupts: a bit for each that is off, and for each that doesn't wait
	uint8_t out;                          // the chip's own lines: which switches are read
	uint8_t keys;                         // and which rows of a panel
	uint8_t ports[4];                     // the XA's latches
	uint8_t toXa[2];                      // what its ports 0 and 2 read
	uint8_t xaAsks;
	uint8_t ballStep, ball[2];
	int8_t moved[2];
	uint8_t odd;
	uint8_t late;
	uint8_t spare[7];
	uint8_t small[SMALL];
	uint8_t video[VIDEO], colors[COLORS];
} board;
static uint8_t kept[KEPT];
static struct {
	const uint8_t* inner;
	uint8_t* program;
	uint32_t keyed[PARTS];                // with which the program there is xored now
	const uint8_t* dots;
	uint32_t dotsMask;
	struct Ics2115Rom samples;
	const uint32_t *port[PORTS], *row[KEYS];
	bool isHopper;                        // a panel for a table game, and a hopper in the ticket dispenser's place
} hw;
static struct ArcArmBus bus;
static struct ArcXaBus xaBus;
static struct ArcStream notes;

static uint64_t nowTicks(void) {
	return arcTicks(&board.armClock, arcArmNow());
}

static int64_t half(void) {  // as long as a ticket's or a coin's switch stays as it is
	return BASE_HERTZ / 1000 * (hw.isHopper ? 50 : 200);
}

// --- The IGS027A's interrupts ---

static void armIrq(unsigned which) {
	if (!(board.irqOff >> which & 1)) {
		board.irqIdle &= (uint8_t) ~(1u << which);
		board.arm.irq = 1;
	}
}

static void armFiq(bool on) {
	if (on && !board.fiqLine && board.fiqOn & 1) {
		board.arm.fiq = 1;
	}
	board.fiqLine = on;
}

// --- The XA with the sound ---

static double icsRate(void) {
	return (double) ICS_HERTZ / ics2115Each(&board.ics);
}

static int64_t icsNow(int64_t xaCycle) {
	return arcCycles(&board.icsClock, arcTicks(&board.xaClock, xaCycle));
}

static void icsTo(int64_t cycle) {
	bool const asked = ics2115Irq(&board.ics);
	ics2115To(&board.ics, &hw.samples, cycle, &notes);
	if (!asked && ics2115Irq(&board.ics)) {
		arcXaAsk(&board.xa, 2);
	}
}

static uint8_t xaIn(unsigned port) {
	return port & 1 ? board.ports[port] : board.toXa[port / 2];
}

// Port 3 has the strobes of a bus on ports 0 and 2, with its address on port 1: bit 4 low is for the ICS2115, bit 5 for the ARM's latches.
static void xaOut(unsigned port, uint8_t data) {
	enum { SOUND = 0x10, LATCHES = 0x20, WRITE = 0x40, READ = 0x80, ASKS = 0x08 };
	uint8_t const falls = board.ports[port] & (uint8_t) ~data, at = board.ports[1] & 7;
	board.ports[port] = data;
	if (port == 1) {
		if (data & ASKS && !board.xaAsks) {
			armIrq(IRQ_XA);
		}
		board.xaAsks = (data & ASKS) != 0;
	}
	if (port != 3 || !(falls & (READ | WRITE))) {
		return;
	}
	if (!(data & SOUND)) {
		unsigned const each = ics2115Each(&board.ics);
		int64_t const now = icsNow(arcXaNow());
		icsTo(now);
		bool const asked = ics2115Irq(&board.ics);
		if (falls & READ) {
			board.toXa[0] = ics2115Read(&board.ics, at);
		}
		if (falls & WRITE) {
			ics2115Write(&board.ics, at, board.ports[0], now);
		}
		if (!asked && ics2115Irq(&board.ics)) {
			arcXaAsk(&board.xa, 2);
		}
		if (ics2115Each(&board.ics) != each) {
			arcStreamRate(&notes, icsRate(), SOUND_RATE);
		}
		arcXaStop();                      // (when it next asks may have changed)
	} else if (!(data & LATCHES)) {
		if (falls & READ) {
			board.toXa[0] = (uint8_t) board.order, board.toXa[1] = (uint8_t) (board.order >> 8);
		}
		if (falls & WRITE && (at == 1 || at == 2)) {
			board.answer[at - 1] = (uint16_t) (board.ports[2] << 8 | board.ports[0]);
		}
	}
}

static void xaTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.xaClock, ticks);
	while (board.xa.clock < until) {
		int64_t const next = ics2115Next(&board.ics);
		int64_t event = next == INT64_MAX ? INT64_MAX : arcCycles(&board.xaClock, arcTicks(&board.icsClock, next)) + 1;
		event = event <= board.xa.clock ? board.xa.clock + 1 : event;
		arcXaRun(&board.xa, &xaBus, event < until ? event : until);
		icsTo(icsNow(board.xa.clock));
	}
}

static void order(uint16_t data) {
	xaTo(nowTicks());
	board.order = data;
	arcXaAsk(&board.xa, 0);
}

// A trackball is on the XA's serial port, which it reads for this order. The answer is given here instead.
static uint32_t answerLow(void) {
	enum { BALL = 0xA301 };
	xaTo(nowTicks());
	if (board.order == BALL) {
		switch (board.ballStep++) {
		case 0:
			for (unsigned i = 0; i < 2; i++) {
				uint8_t const now = (uint8_t) *hw.port[BALL_X + i];
				board.moved[i] = (int8_t) (now - board.ball[i]);
				board.ball[i] = now;
			}
			return 0x80;
		case 1: return 0x80;
		case 2: return (uint32_t) ((board.moved[0] - board.moved[1]) / 2);
		case 3: return (uint32_t) ((board.moved[0] + board.moved[1]) / 2);
		default: board.ballStep = 0; break;
		}
	}
	return board.answer[1];
}

// --- The ARM's bus, where it isn't memory ---

static uint32_t longAt(const uint8_t* p) {
	return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static void longTo(uint8_t* p, uint32_t data, uint32_t mask) {
	for (unsigned i = 0; i < 4; i++) {
		if (mask >> 8 * i & 0xFF) {
			p[i] = (uint8_t) (data >> 8 * i);
		}
	}
}

// The program is xored with a table that the ROM inside writes at its start.
static void programKeyed(void) {
	uint32_t change[PARTS], any = 0;
	for (unsigned i = 0; i < PARTS; i++) {
		change[i] = hw.keyed[i] ^ board.key[i];
		any |= change[i];
		hw.keyed[i] = board.key[i];
	}
	for (uint32_t i = 0; any && i < PROGRAM; i += 4) {
		longTo(hw.program + i, longAt(hw.program + i) ^ change[i >> 2 & (PARTS - 1)], 0xFFFFFFFF);
	}
	arcArmMap(&bus, PROGRAM_AT, hw.program, NULL, PROGRAM);
	arcArmMapped();
}

static uint32_t pins(void) {
	return 0x400 | ((board.out & 1 ? 0xFF : *hw.port[DSW1]) & (board.out & 2 ? 0xFF : *hw.port[DSW2]) & 0xFF);
}

static uint32_t input0(void) {
	uint32_t data = *hw.port[IN0];
	if (hw.row[0]) {
		data |= 0x3F;
		for (unsigned i = 0; i < KEYS; i++) {
			data &= board.keys >> i & 1 ? *hw.row[i] | ~0x3Fu : 0xFFFFFFFF;
		}
	}
	return data;
}

static uint32_t input1(void) {
	int64_t const now = (int64_t) nowTicks();
	uint32_t const bit = hw.isHopper ? 0x80 : 0x08;
	bool const passes = hw.isHopper ? arcHopperOut(&board.ticket, now, half()) : arcTicketOut(&board.ticket, now, half());
	return (*hw.port[IN1] & ~bit) | (passes ? bit : 0);
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	switch (address) {
	case 0x28000000: return mask & 0xFF ? v3021Read(&board.calendar) : 0;
	case 0x38008500: return answerLow();
	case 0x38008580:
		xaTo(nowTicks());
		return (uint32_t) board.answer[0] << 16;
	case 0x70000200: {
		uint8_t const was = board.irqIdle;
		if (mask & 0xFF) {
			board.irqIdle = 0xFF, board.arm.irq = 0;
		}
		return was;
	}
	default: break;
	}
	if (address >> 24 == PROGRAM_AT >> 24 && (address & 0xFFFFFF) < PROGRAM) {
		programKeyed();
		return longAt(hw.program + (address & 0xFFFFFF));
	}
	arcArmSteady();
	switch (address) {
	case 0x4000000C: return 0xFF800007 | pins() << 3;
	case 0x58000000: return input0();
	case 0x58100000: return input1();
	default: return address - COLORS_AT < COLORS ? longAt(board.colors + (address - COLORS_AT)) : address - 0x38008500 < 0x100 ? 0xFFFFFFFF : 0;
	}
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	if (address - COLORS_AT < COLORS) {
		longTo(board.colors + (address - COLORS_AT), data, mask);
		return;
	}
	if (address - 0x50000000 < 4 * PARTS) {
		if (mask & 0xFF) {
			board.key[(address & 0x3FF) / 4] = (data & 0xFF) * 0x01000100;
			arcArmMap(&bus, PROGRAM_AT, NULL, NULL, 0);  // until it is read again
			arcArmMapped();
		}
		return;
	}
	if (!(mask & 0xFFFF)) {
		return;
	}
	switch (address) {
	case 0x28000000:
		v3021Write(&board.calendar, data & 1);
		break;
	case 0x38008500:
		order((uint16_t) data);
		break;
	case 0x40000014:
		if (data & ~board.fiqOn & 1 && board.fiqLine) {
			board.arm.fiq = 1;
		} else if (!(data & 1)) {
			board.arm.fiq = 0;
		}
		board.fiqOn = (uint8_t) data;
		break;
	case 0x40000018:
		board.out = data & 0x1F;
		break;
	case 0x68000000:
		board.keys = data & 0x1F;
		break;
	case 0x68000008: {
		int64_t const now = (int64_t) nowTicks();
		if (hw.isHopper) {
			arcHopperMotor(&board.ticket, now, half(), data & 0x40);
		} else {
			arcTicketMotor(&board.ticket, now, half(), data & 0x80);
		}
		break;
	}
	case 0x70000100: case 0x70000104: {
		unsigned const which = address >> 2 & 1;
		board.rate[which] = (uint8_t) data;
		board.timer[which] = data & 0xFF ? arcArmNow() + TIMER_CYCLES * ((int64_t) (data & 0xFF) + 1) : INT64_MAX;
		arcArmStop();
		break;
	}
	case 0x70000200:
		board.irqOff = (uint8_t) data;
		break;
	default:
		break;
	}
}

static void armTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.armClock, ticks);
	while (board.arm.clock < until) {
		int64_t event = until;
		for (unsigned i = 0; i < TIMERS; i++) {
			if (board.timer[i] <= board.arm.clock) {
				board.timer[i] += TIMER_CYCLES * ((int64_t) board.rate[i] + 1);
				armIrq(i);
			}
			event = board.timer[i] < event ? board.timer[i] : event;
		}
		arcArmRun(&board.arm, &bus, event);
	}
}

// --- The picture ---

static uint32_t hue(unsigned which) {
	unsigned const c = board.colors[2 * which] | (unsigned) board.colors[2 * which + 1] << 8, r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
	return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

static void spriteDraw(const uint8_t* s, const uint32_t* hues) {
	uint32_t const place = longAt(s), size = longAt(s + 4), look = longAt(s + 8), from = look >> 16 | longAt(s + 12) << 16;
	int const x = (int16_t) place, y = (int16_t) (place >> 16), high = (int) (size & 0x3FF) + 1, wide = (int) ((size >> 16 & 0x3FF) + 1) * 4;
	unsigned const color = (look & 0x3F) << 7;
	bool const turned = !(look & 0x100);
	if (!from || from == 0xFFFFFFFF) {
		return;
	}
	for (int down = 0; down < high; down++) {
		if (y + down < 0 || y + down >= HIGH) {
			continue;
		}
		uint32_t* const to = arcPicture + (y + down) * WIDE;
		uint32_t const line = from * 4 + (uint32_t) (down * wide);
		for (int i = 0; i < wide; i++) {
			int const at = turned ? x + wide - 1 - i : x + i;
			uint8_t const dot = at >= 0 && at < WIDE ? hw.dots[(line + (uint32_t) i) & hw.dotsMask] : 0;
			if (dot) {
				to[at] = hues[dot | color];
			}
		}
	}
}

static void show(void) {
	static uint32_t hues[COLORS / 2];
	for (unsigned i = 0; i < COLORS / 2; i++) {
		hues[i] = hue(i);
	}
	for (unsigned i = 0; i < WIDE * HIGH; i++) {
		arcPicture[i] = hues[BACKGROUND];
	}
	for (unsigned i = 0; i < VIDEO; i += SPRITE) {
		spriteDraw(board.video + i, hues);
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.armClock, (uint64_t) ARM_HERTZ * arcCpuPercent / 100, BASE_HERTZ);
	arcClockRate(&board.xaClock, 50000000, (uint64_t) BASE_HERTZ * 3);
	arcClockRate(&board.icsClock, ICS_HERTZ, BASE_HERTZ);
}

static void busMap(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.fiqPulse = true;
	arcArmMap(&bus, 0x00000000, hw.inner, NULL, INNER);
	arcArmMap(&bus, 0x10000000, board.small, board.small, SMALL);
	arcArmMap(&bus, 0x18000000, kept, kept, KEPT);
	arcArmMap(&bus, VIDEO_AT, board.video, board.video, VIDEO);
}

static void stateLoaded(void) {
	clocksSet();
	busMap();
	arcArmLoaded(&board.arm, &bus);
	arcXaLoaded(&board.xa);
	ics2115Loaded(&board.ics);
	v3021Loaded(&board.calendar);
	if (hw.isHopper) {
		arcHopperLoaded(&board.ticket, half());
	} else {
		arcTicketLoaded(&board.ticket);
	}
	arcStreamLoaded(&notes);
	arcStreamRate(&notes, icsRate(), SOUND_RATE);
	for (unsigned i = 0; i < TIMERS; i++) {
		board.timer[i] = board.rate[i] ? board.timer[i] < 0 ? 0 : board.timer[i] : INT64_MAX;
	}
	board.rest %= FRAMES;
	board.fiqLine &= 1, board.xaAsks &= 1, board.odd &= 1, board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2", "AN0", "AN1" };
	struct ArcMemory* const program = arcMemory("user1");
	const struct ArcMemory *const inner = arcMemory("maincpu"), *const mcu = arcMemory("xa:mcu"), *const dots = arcMemory("gfx1"), *const samples = arcMemory("xa:ics");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size != PROGRAM || !inner || inner->size < INNER || !mcu || mcu->size < ARC_XA_ROM || !dots || (dots->size & (dots->size - 1)) || !samples) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	if (!igs027Decrypt(arcGame.wiredAs->name, program->data, PROGRAM, true)) {
		snprintf(problem, size, "arqCADE doesn't know what lies over this set's program");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.isHopper = !strcmp(arcGame.set->machine, "mjzb");
	for (unsigned i = 0; i < KEYS && hw.isHopper; i++) {
		char const tag[] = { 'K', 'E', 'Y', (char) ('0' + i), 0 };
		hw.row[i] = arcPort(tag);
	}
	hw.inner = inner->data, hw.program = program->data;
	hw.dots = dots->data, hw.dotsMask = dots->size - 1;
	hw.samples = (struct Ics2115Rom) { samples->data, samples->size };
	xaBus = (struct ArcXaBus) { mcu->data, xaIn, xaOut };
	busMap();

	arcOutput.width = WIDE, arcOutput.height = HIGH;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { kept, KEPT, 0x18000000 };
	arcWatched[1] = (struct ArcWork) { board.small, SMALL, 0x10000000 };
	arcWatched[2] = (struct ArcWork) { board.video, VIDEO, VIDEO_AT };
	arcWatched[3] = (struct ArcWork) { board.colors, COLORS, COLORS_AT };
	memset(kept, 0, sizeof(kept));
	arcKept = (struct ArcKept) { kept, sizeof(kept) };
	arcStatePart(kept, sizeof(kept), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	busMap();
	ics2115Power(&board.ics);
	arcStreamSet(&notes, icsRate(), SOUND_RATE, 0.5);
	v3021Power(&board.calendar, arcTime());
	arcArmPower(&board.arm, &bus);
	arcXaReset(&board.xa, &xaBus);
	board.timer[0] = board.timer[1] = INT64_MAX;
	board.fiqOn = 1, board.irqOff = board.irqIdle = 0xFF;
	board.late = arcMameLike;             // (MAME's screens start at a blank that nobody is told of)
}

static void soundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = SOUND_RATE / FRAMES;
	icsTo(arcCycles(&board.icsClock, BASE_HERTZ / FRAMES));
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	for (unsigned i = 0; i < n; i++) {    // (one speaker)
		sums[2 * i] = sums[2 * i + 1] = sums[2 * i] + sums[2 * i + 1];
	}
	arcSoundFinish(sums, n);
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const due = BASE_HERTZ + board.rest, ticks = due / FRAMES;
	board.rest = due % FRAMES;
	clocksSet();
	if (!board.late) {                    // (every other picture)
		armFiq(board.odd);
		armFiq(false);
		board.odd ^= 1;
	}
	board.late = 0;
	for (unsigned i = 1; i <= SLICES; i++) {
		uint64_t const at = (uint64_t) ticks * i / SLICES;
		armTo(at);
		xaTo(at);
	}
	if (!arcPictureSkipped) {
		show();
	}
	soundFrame();

	v3021Run(&board.calendar, ticks, BASE_HERTZ);
	if (hw.isHopper) {
		arcHopperFrame(&board.ticket, ticks);
	} else {
		arcTicketFrame(&board.ticket, ticks);
	}
	int64_t const passed = arcClockFrame(&board.armClock, ticks);
	for (unsigned i = 0; i < TIMERS; i++) {
		board.timer[i] -= board.timer[i] == INT64_MAX ? 0 : passed;
	}
	arcArmFrame(&board.arm, passed);
	arcXaFrame(&board.xa, arcClockFrame(&board.xaClock, ticks));
	ics2115Frame(&board.ics, arcClockFrame(&board.icsClock, ticks));
}

static void mode(void) {
}

const struct ArcBoard igsfearBoard = { "IGS's board of 2003 with an IGS027A and an 80C51XA", load, unload, power, frame, mode };
