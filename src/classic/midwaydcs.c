/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/dcs.cpp (BSD-3-Clause). */

// The DAC's words are read when each is due, as the serial port does; the program sees its place in the ring only move on by halves, and hears of a
// whole one, as in MAME.

#include "midwaydcs.h"

#include "../board.h"
#include "../cpu2105.h"

#include <stdio.h>
#include <string.h>

#define NEVER INT64_MAX
enum { HERTZ = 10000000, PAGE_WORDS = 0x1000, PAGES = 0x800, IN_WORDS = 0x400, OUT_WORDS = 0x2000, FINE = 50 };  // cycles after a command
enum { SPORT_AUTO = 15, SPORT_DIVISOR = 17, SPORT_CONTROL = 18, TIMER_SCALE = 27, TIMER_COUNT = 28, TIMER_PERIOD = 29, SYSTEM = 31 };  // its registers from 3FE0 on
enum { COMMAND, HOLD, ANSWER };                        // what happens once all have come to that time

int64_t dcsFineUntil;

static struct {
	struct Arc2105 cpu;
	struct Later later;
	int64_t early;
	int64_t timerFrom;                                 // when its count was as it is written down
	int64_t half;                                      // when the next half of the ring is through
	int64_t halfCycles;
	int64_t played;                                    // when the last word went to the DAC
	int64_t fine;
	uint32_t inside[IN_WORDS], outside[OUT_WORDS];     // program memory; outside is data as well
	uint16_t own[0x800], small[0x200];                 // data only
	uint16_t registers[32];
	uint16_t bank;
	uint16_t input, output, latches;
	uint16_t wordCycles;                               // from one word for the DAC to the next
	uint16_t ring, ringStart, at;                      // its length, its beginning, and the word that is next
	int16_t step;
	uint16_t count, period, scale;                     // the timer's
	uint8_t index;                                     // which address register the serial port uses
	uint8_t plays, timerOn, held;
	uint8_t answers;                                   // the line that says so
	uint8_t spare;
} s;
static struct {
	struct DcsWiring w;
	int32_t cycle;
	const uint16_t* rom;
	unsigned banks;
} hw;
static struct Arc2105Bus bus;
static struct ArcStream stream;

static int64_t unitsNow(void) {
	int64_t const at = s.cpu.clock * hw.cycle - s.early;
	return at > 0 ? at : 0;
}

static void bankMap(void) {
	const uint16_t* const from = hw.rom + (size_t) (s.bank % hw.banks) * PAGE_WORDS;
	for (unsigned i = 0; i < PAGE_WORDS >> ARC_2105_PAGE; i++) {
		bus.read[(0x2000 >> ARC_2105_PAGE) + i] = from + ((size_t) i << ARC_2105_PAGE);
	}
}

// --- The DAC ---

static uint16_t ringRead(unsigned at) {
	unsigned const page = at >> ARC_2105_PAGE & (ARC_2105_PAGES - 1), n = at & ((1 << ARC_2105_PAGE) - 1);
	return bus.shared[page] ? (uint16_t) (bus.shared[page][n] >> 8) : bus.read[page] ? bus.read[page][n] : 0;
}

static void play(int64_t cycle) {                      // the words that are due by now
	while (s.played + s.wordCycles <= cycle) {
		s.played += s.wordCycles;
		int32_t level = 0;
		if (s.plays) {
			level = (int16_t) ringRead(s.at);
			unsigned const next = s.at + (unsigned) s.step;
			s.at = (uint16_t) (next >= s.ringStart + (unsigned) s.ring || next < s.ringStart ? s.ringStart : next);
		}
		arcStreamAdd(&stream, level, level);
	}
}

static void playStop(void) {
	play(s.cpu.clock);
	s.plays = 0, s.half = NEVER;
}

static void sent(unsigned port, uint16_t data) {       // the first word starts the ring
	(void) data;
	if (port != 1) {
		return;
	}
	if (!(s.registers[SYSTEM] & 0x800) || !(s.registers[SPORT_AUTO] & 2)) {
		playStop();
		return;
	}
	play(s.cpu.clock);
	unsigned const n = s.registers[SPORT_AUTO] >> 9 & 7, by = (s.registers[SPORT_AUTO] >> 7 & 3) | (n & 4);
	s.index = (uint8_t) n;
	s.step = s.cpu.m[by], s.ring = s.cpu.l[n];
	arc2105Index(&s.cpu, n, s.cpu.i[n] & ~15u);
	s.ringStart = s.at = s.cpu.i[n];
	unsigned const word = s.registers[SPORT_CONTROL] & 0x4000 ? 32u * (s.registers[SPORT_DIVISOR] + 1u) : HERTZ / 31250;
	if (word != s.wordCycles) {
		s.wordCycles = (uint16_t) (word > 0xFFFF ? 0xFFFF : word);
		arcStreamRate(&stream, (double) HERTZ / s.wordCycles, arcOutput.soundRate);
	}
	s.plays = s.step > 0 && s.ring > 0;
	s.halfCycles = s.plays ? (int64_t) s.wordCycles * s.ring / (2 * s.step) : 0;
	s.half = s.plays && s.halfCycles ? s.cpu.clock + s.halfCycles : NEVER;
	arc2105Stop();
}

static void halfDone(void) {
	play(s.half);
	unsigned at = s.cpu.i[s.index] + (unsigned) (s.ring / (2 * s.step) * s.step);
	s.ringStart = s.cpu.base[s.index];
	if (at >= s.ringStart + (unsigned) s.ring) {
		at = s.ringStart;
		arc2105Irq(&s.cpu, ARC_2105_IRQ1, true), arc2105Irq(&s.cpu, ARC_2105_IRQ1, false);
	}
	arc2105Index(&s.cpu, s.index, at);
	s.at = (uint16_t) at;
	s.half += s.halfCycles;
}

// --- The timer ---

static bool timerIsIdle(void) {                        // (MAME leaves out interrupts that a program only takes and forgets)
	return arcMameLike && s.inside[0x18] == 0x0C0030 && s.inside[0x19] == 0x804828 && s.inside[0x1A] == 0x904828 && s.inside[0x1B] == 0x0C0020
		&& s.inside[0x1C] == 0x0A001F;
}

static int64_t timerNext(void) {
	return s.timerOn && (int64_t) s.scale * (s.period + 1) > 11 && !timerIsIdle() ? s.timerFrom + (int64_t) s.scale * (s.count + 1) : NEVER;
}

static void timerTo(int64_t cycle) {                   // counts down, and begins again with the period
	if (!s.timerOn) {
		return;
	}
	int64_t const counts = (cycle - s.timerFrom) / s.scale;
	if (counts < s.count + 1) {
		s.count = (uint16_t) (s.count - counts), s.timerFrom += counts * s.scale;
	} else {
		int64_t const over = (counts - s.count - 1) % (s.period + 1);
		s.count = (uint16_t) (s.period - over), s.timerFrom += counts * s.scale;
	}
}

static void timerSwitch(bool on) {
	timerTo(s.cpu.clock);
	s.timerOn = on, s.timerFrom = s.cpu.clock;
	arc2105Stop();
}

// --- Its memory ---

static void boot(void) {
	uint8_t bytes[PAGE_WORDS];
	for (unsigned i = 0; i < PAGE_WORDS; i++) {
		bytes[i] = (uint8_t) hw.rom[(size_t) (s.bank % hw.banks) * PAGE_WORDS + i];
	}
	uint32_t program[0x800];
	arc2105Boot(program, bytes);
	unsigned const words = (bytes[3] + 1u) * 8;
	memcpy(s.inside, program, sizeof(s.inside[0]) * (words < IN_WORDS ? words : IN_WORDS));
}

static uint16_t registerRead(unsigned n) {
	if (n == TIMER_COUNT) {
		timerTo(s.cpu.clock);
		return s.count;
	}
	return s.registers[n];
}

static void registerWrite(unsigned n, uint16_t data) {
	s.registers[n] = data;
	switch (n) {
	case SYSTEM:
		if (data & 0x200) {
			arc2105Reset(&s.cpu);
			s.timerOn = 0;
			boot();
			s.registers[SYSTEM] = 0;
		}
		s.cpu.isSerial = data >> 10 & 1;
		if (!(data & 0x800)) {
			playStop();
		}
		break;
	case SPORT_AUTO:
		if (!(data & 2)) {
			playStop();
		}
		break;
	case TIMER_SCALE:
		timerTo(s.cpu.clock);
		s.scale = (uint16_t) ((data & 0xFF) + 1), s.timerFrom = s.cpu.clock;
		arc2105Stop();
		break;
	case TIMER_COUNT:
		s.count = data, s.timerFrom = s.cpu.clock;
		arc2105Stop();
		break;
	case TIMER_PERIOD:
		timerTo(s.cpu.clock);
		s.period = data, s.timerFrom = s.cpu.clock;
		arc2105Stop();
		break;
	default: break;
	}
}

static bool isLatch(unsigned at) {
	return hw.w.kind == DCS_2K ? at >= 0x3400 && at < 0x3800 : hw.w.kind == DCS_2K_UART ? at == 0x3403 : at >= 0x3400 && at < 0x3404;
}

static uint16_t inputTake(void) {
	s.latches |= DCS_INPUT_EMPTY;
	arc2105Irq(&s.cpu, ARC_2105_IRQ2, false);
	return s.input;
}

static void outputGive(uint16_t data) {
	laterAdd(&s.later, unitsNow(), ANSWER | (unsigned) (data >> 8) << 8, (uint8_t) data);
	arc2105Stop();
}

static uint16_t dataRead(uint16_t at) {
	return at >= 0x3FE0 ? registerRead(at & 31) : isLatch(at) ? inputTake() : 0;
}

static void dataWrite(uint16_t at, uint16_t data) {
	if (at >= 0x3FE0) {
		registerWrite(at & 31, data);
	} else if (isLatch(at)) {
		outputGive(data);
	} else if (hw.w.kind == DCS_8K ? at == 0x3000 : at >= 0x3000 && at < 0x3400) {
		s.bank = data & (PAGES - 1);
		bankMap();
	}
}

static uint32_t programRead(uint16_t at) {             // (on the board with 8,192 words, the latch is there too)
	return hw.w.kind == DCS_8K && at >= 0x3000 && at < 0x3004 ? (uint32_t) inputTake() << 8 : 0;
}

static void programWrite(uint16_t at, uint32_t data) {
	if (hw.w.kind == DCS_8K && at >= 0x3000 && at < 0x3004) {
		outputGive((uint16_t) (data >> 8));
	}
}

// --- The game's side ---

static void answerLine(bool there) {
	if (hw.w.answers && s.answers != there) {
		s.answers = there;
		hw.w.answers(there);
	}
}

void dcsWrite(uint16_t data, int64_t at) {
	laterAdd(&s.later, at, COMMAND | (unsigned) (data >> 8) << 8, (uint8_t) data);
}

void dcsHold(bool held, int64_t at) {
	laterAdd(&s.later, at, HOLD, held);
}

uint16_t dcsRead(void) {
	answerLine(false);
	s.latches |= DCS_OUTPUT_EMPTY;
	return s.output;
}

uint16_t dcsControl(void) {
	return s.latches;
}

static void begin(void) {                              // at the moment at which it is held
	playStop();
	s.bank = 0;
	bankMap();
	memset(s.registers, 0, sizeof(s.registers));
	s.latches = DCS_INPUT_EMPTY | DCS_OUTPUT_EMPTY;
	answerLine(false);
	s.ring = 0, s.step = 0;
	s.timerOn = 0, s.scale = 1;
	arc2105Reset(&s.cpu);
	boot();
}

int64_t dcsNext(void) {
	int64_t const late = laterNext(&s.later), timer = timerNext();
	int64_t const own = timer < s.half ? timer : s.half;
	int64_t const at = own == NEVER ? NEVER : own * hw.cycle - s.early;
	return late < at ? late : at;
}

void dcsHappen(int64_t now) {
	int64_t const cycle = (now + s.early) / hw.cycle;
	struct LaterOne one;
	while (laterTake(&s.later, now, &one)) {
		uint16_t const data = (uint16_t) ((one.what & 0xFF00) | one.data);
		switch (one.what & 0xFF) {
		case HOLD:
			if (one.data) {
				begin();
			}
			s.held = one.data;
			break;
		case COMMAND:
			s.input = data, s.latches &= (uint16_t) ~DCS_INPUT_EMPTY;
			arc2105Irq(&s.cpu, ARC_2105_IRQ2, true);
			s.fine = one.at + (int64_t) FINE * hw.cycle;
			dcsFineUntil = s.fine;
			break;
		default:
			s.output = data, s.latches &= (uint16_t) ~DCS_OUTPUT_EMPTY;
			answerLine(true);
			break;
		}
	}
	while (s.half <= cycle) {
		halfDone();
	}
	while (timerNext() <= cycle) {
		timerTo(timerNext());
		arc2105Irq(&s.cpu, ARC_2105_TIMER, true), arc2105Irq(&s.cpu, ARC_2105_TIMER, false);
	}
}

// --- As a part of a board ---

static void run(int64_t until) {
	if (s.held) {
		s.cpu.clock = s.cpu.clock < until ? until : s.cpu.clock;
		return;
	}
	arc2105Run(&s.cpu, &bus, until);
}

unsigned dcsCpus(struct TurnsCpu* cpus) {
	*cpus = (struct TurnsCpu) { run, &s.cpu.clock, hw.cycle, &s.held, (int32_t) s.early };
	return 1;
}

static void loaded(void) {
	arc2105Loaded(&s.cpu);
	laterLoaded(&s.later);
	s.early = s.early < 0 || s.early >= hw.cycle ? 0 : s.early;
	s.held &= 1, s.answers &= 1, s.plays &= 1, s.timerOn &= 1, s.index &= 7, s.bank &= PAGES - 1;
	s.scale = s.scale < 1 || s.scale > 256 ? 1 : s.scale;
	s.wordCycles = s.wordCycles < 32 ? HERTZ / 31250 : s.wordCycles;
	if (s.plays && (s.step <= 0 || !s.ring || s.halfCycles <= 0)) {
		s.plays = 0;
	}
	s.half = s.plays ? s.half : NEVER;
	dcsFineUntil = s.fine;
	arcStreamRate(&stream, (double) HERTZ / s.wordCycles, arcOutput.soundRate);
	bankMap();
}

bool dcsLoad(const struct DcsWiring* w, char* problem, size_t size) {
	const struct ArcMemory* const rom = arcMemory("dcs");
	hw.w = *w;
	hw.cycle = (int32_t) (w->units / HERTZ);
	hw.rom = (const uint16_t*) (const void*) rom->data, hw.banks = (unsigned) (rom->size / (2 * PAGE_WORDS));
	if (!hw.banks) {
		snprintf(problem, size, "Its sound's ROMs aren't there.");
		return false;
	}
	memset(&bus, 0, sizeof(bus));
	bool const isLarge = w->kind == DCS_8K;
	unsigned const mask = isLarge ? OUT_WORDS - 1 : 0x7FF;
	for (unsigned at = 0; at < 0x4000; at += 1 << ARC_2105_PAGE) {
		unsigned const page = at >> ARC_2105_PAGE;
		if (at < 0x2000) {
			uint32_t* const outside = s.outside + (at & mask);
			bus.program[page] = at < IN_WORDS ? s.inside + at : at >= 0x800 ? outside : NULL;
			bus.shared[page] = !isLarge || at >= 0x800 ? outside : NULL;
			if (isLarge && at < 0x800) {
				bus.read[page] = bus.write[page] = s.own + at;
			}
		} else if (at >= 0x3800 && at < 0x3A00) {
			bus.read[page] = bus.write[page] = s.small + (at - 0x3800);
		}
	}
	bus.readOther = dataRead, bus.writeOther = dataWrite, bus.programRead = programRead, bus.programWrite = programWrite;
	bus.sent = sent, bus.timer = timerSwitch;
	arcStatePart(&s, sizeof(s), loaded);
	arcStreamPart(&stream);
	return true;
}

void dcsReset(void) {
	begin();
	s.held = 0;
}

void dcsPower(void) {
	memset(&s, 0, sizeof(s));
	arc2105Power(&s.cpu);
	s.half = NEVER, s.scale = 1, s.wordCycles = HERTZ / 31250;
	arcStreamSet(&stream, 31250, arcOutput.soundRate, hw.w.gain);
	dcsFineUntil = 0;
	bankMap();
}

void dcsMix(int64_t frame, int32_t* sums, unsigned n) {
	play((frame + s.early) / hw.cycle);
	arcStreamMix(&stream, sums, n);
}

void dcsFrame(int64_t frame) {
	int64_t const cycles = (frame + s.early) / hw.cycle;
	s.early = (frame + s.early) % hw.cycle;
	arc2105Frame(&s.cpu, cycles);
	s.played -= cycles, s.timerFrom -= cycles;
	s.half -= s.half == NEVER ? 0 : cycles;
	laterFrame(&s.later, frame);
	s.fine = s.fine > frame ? s.fine - frame : 0;
	dcsFineUntil = s.fine;
}
