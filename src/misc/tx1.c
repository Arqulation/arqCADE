/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/tx1.cpp, tx1_a.cpp and tx1_v.cpp (BSD-3-Clause). */

// Tatsumi's racing boards of 1983 to 1986: an 8086 for the game, one that works out the road with a multiplier beside it, and a Z80 that reads the
// cabinet and plays the sound; tx1 and buggyboy have three screens, buggyboyjr one. The engines are square waves of a timer through divided steps.

#include "tx1.h"
#include "tx1parts.h"
#include "../classic/resnet.h"
#include "../cpu8086.h"
#include "../ppi.h"
#include "../psg.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 30000000, DOT = 5, DOTS = 384, TX_LINES = 264, LATER_LINES = 289, ASKS_LINE = 239, ASKS_DOT = 168, CPU_TICKS = 6,
	RAM = 0x6000, TEXT = 0x2000, ROAD = 0x1000, OBJECTS = 0x400, SOUND_RAM = 0x800, ENGINE_HERTZ = 48000, TX_RATE = 375000, LATER_RATE = 937500,
	RESUMES = 1, HALTS = 2, SOUND_ON = 4, SOUND_OFF = 8, STAGES = 4,
};

static struct {
	struct Arc8086 cpu[2];                                 // the game's, and the road's
	struct ArcZ80 sound;
	struct ArcClock clock[2], soundClock, engineClock;
	struct Psg psg[2];
	struct Tx1Video video;
	struct Tx1Math math;
	struct ArcPpi ppi;
	int64_t ticker, engineAt;                              // when the Z80 is interrupted next; the engine's samples of this frame
	uint32_t step[3];
	int32_t engine[3];
	uint32_t noise;                                        // four registers of a chain, a byte each
	uint16_t ram[RAM / 2], mathRam[TX1_RAM / 2], text[TEXT / 2], road[ROAD / 2], objects[OBJECTS / 2];
	uint16_t count[4];                                     // the timer's
	uint16_t noiseCount;
	uint8_t soundRam[SOUND_RAM];
	uint8_t stage[3][STAGES];
	uint8_t levels[2], outs[2], quiet[2];                  // quiet: a chip is heard at half its level
	uint8_t upper;                                         // a bit for each of the timer's counters that gets its upper half next
	uint8_t pedals, wheel, asked;
	uint8_t foot[2];                                       // where the pedals have got to
	uint8_t spare[4];
} board;
static struct {
	bool later, junior;
	uint32_t frame, soundTicks, tickerTicks, stepTicks;
	unsigned sounds;
	const uint8_t* z80Rom;
	struct Tx1Roms roms;
	struct Tx1Look look;
	const uint32_t *dips, *wheel, *pedal[2], *port[3];
	uint32_t colors[256];
	double gains[16];
	int32_t weights[3][16], voltages[16];
	uint8_t pens[TX1_WIDTH * TX1_SCREENS * TX1_HEIGHT];
} hw;
static struct Arc8086Bus bus[2];
static struct ArcZ80Bus soundBus;
static struct ArcStream notes[2], engines;

enum { GAME, MATH };
static enum { BY_GAME, BY_MATH, BY_SOUND } running;

static int64_t now(void) {
	return running == BY_SOUND ? (int64_t) arcTicks(&board.soundClock, arcZ80Now()) : (int64_t) arcTicks(&board.clock[running], board.cpu[running].clock);
}

// --- The sound ---

static int32_t louder(void* of, const int32_t level[3]) {
	return (level[0] + level[1] + level[2]) * (*(const uint8_t*) of ? 1 : 2);
}

static void stagesNext(uint8_t s[STAGES]) {
	uint8_t const was[STAGES] = { s[0], s[1], s[2], s[3] };
	s[0] = !was[0], s[1] ^= was[0];
	s[2] = !(was[2] && !was[3]), s[3] = !was[2];
}

static void txEngine(void) {
	double const own = hw.gains[board.outs[1] & 15], rest = board.outs[1] & 0x20 ? 1.0 : 1.5, all = board.outs[1] & 0x10 ? 1.5 : 2.0;
	for (unsigned i = 0; i < 3; i++) {
		if (board.step[i] & 1u << 30) {
			uint8_t* const s = board.stage[i];
			stagesNext(s);
			board.engine[i] = hw.weights[i][s[0] | s[1] << 1 | s[2] << 2 | s[3] << 3];
			board.step[i] &= (1u << 30) - 1;
		}
	}
	int32_t const level = (int32_t) (((int32_t) ((board.engine[0] + board.engine[1]) * rest + 2 * board.engine[2] * own)) * all);
	arcStreamAdd(&engines, level, level);
	for (unsigned i = 0; i < 3; i++) {
		board.step[i] += board.count[i] ? TX_RATE / board.count[i] * ((1u << 30) / ENGINE_HERTZ) : 0;
	}
}

static int32_t screech(bool on, unsigned stage) {
	return !on ? 8192 : board.noiseCount >> stage & 1 ? 0 : board.noiseCount & 0x400 ? 8000 : 16000;
}

static void laterEngine(void) {
	double const own = (hw.junior ? board.outs[1] : board.levels[0]) & 8 ? 1.0 : 2.0;
	for (unsigned i = 0; i < LATER_RATE / 4 / ENGINE_HERTZ; i++) {
		unsigned a = board.noise & 0xFF, b = board.noise >> 8 & 0xFF, c = board.noise >> 16 & 0xFF, d = board.noise >> 24;
		unsigned const a3 = a >> 3 & 1, b4 = b >> 4 & 1, c3 = c >> 3 & 1, d3 = d >> 3 & 1;
		a = b4 | (a << 1 & 15), b = (d3 ^ b4) | (b << 1 & 31), c = a3 | (c << 1 & 15), d = c3 | (d << 1 & 31);
		board.noise = a | b << 8 | c << 16 | d << 24;
		board.noiseCount = (board.noiseCount + (c3 && !(c & 8))) & 0xFFF;
	}
	int32_t const mixed = screech(board.outs[1] & 16, 6) + screech(board.outs[1] & 32, 5);
	double const player = mixed + hw.voltages[board.step[0] >> 24 & 15] * own, others = hw.voltages[board.step[1] >> 24 & 15] * 5;
	arcStreamAdd(&engines, (int32_t) (player + others * hw.gains[board.levels[1] >> 4]), (int32_t) (player + others * hw.gains[board.levels[1] & 15]));
	for (unsigned i = 0; i < 2; i++) {
		board.step[i] += board.count[i] ? LATER_RATE / board.count[i] * ((1u << 24) / ENGINE_HERTZ) : 0;
	}
}

static void engineTo(int64_t ticks) {
	int64_t const until = arcCycles(&board.engineClock, (uint64_t) ticks);
	for (; board.engineAt < until; board.engineAt++) {
		if (hw.later) {
			laterEngine();
		} else {
			txEngine();
		}
	}
}

static void txOut(unsigned port, uint8_t data) {
	board.outs[port] = port ? data ^ 15 : (uint8_t) ~data;
}

static void firstOut(unsigned port, uint8_t data) {
	if (!port && !hw.junior) {
		board.levels[0] = (uint8_t) ~data;
	}
}

static void secondOut(unsigned port, uint8_t data) {
	if (port) {
		board.outs[1] = (uint8_t) ~data;
		board.quiet[0] = data >> 7, board.quiet[1] = data >> 6 & 1;  // (MAME makes up for two speakers that aren't there)
	} else {
		board.levels[1] = (uint8_t) ~data;
	}
}

static uint8_t juniorIn(unsigned port) {
	return (uint8_t) *hw.port[port];
}

static struct PsgWiring const txWiring = { .steps = 2, .out = txOut };
static struct PsgWiring wirings[2] = { { .yamaha = true, .steps = 5, .out = firstOut }, { .yamaha = true, .steps = 5, .out = secondOut } };

static const struct PsgWiring* wiringOf(unsigned n) {
	return hw.later ? &wirings[n] : &txWiring;
}

static void soundTo(int64_t ticks) {
	for (unsigned i = 0; i <= hw.later; i++) {
		psgToThrough(&board.psg[i], wiringOf(i), ticks / hw.stepTicks, &notes[i], louder, &board.quiet[i]);
	}
	engineTo(ticks);
}

static void timerWrite(unsigned n, uint8_t data) {
	engineTo(now());
	if (n < 3) {
		board.count[n] = (uint16_t) (board.upper >> n & 1 ? (board.count[n] & 0xFF) | data << 8 : (board.count[n] & 0xFF00) | data);
		board.upper ^= (uint8_t) (1 << n);
	} else if ((data >> 1 & 7) == 3 && data >> 6 < 3) {
		n = data >> 6;
		board.count[n] = 0, board.upper &= (uint8_t) ~(1 << n);
	}
}

static uint8_t mirrored(unsigned v) {
	v = (v & 0xF0) >> 4 | (v & 0x0F) << 4, v = (v & 0xCC) >> 2 | (v & 0x33) << 2;
	return (uint8_t) ((v & 0xAA) >> 1 | (v & 0x55) << 1);
}

static uint8_t soundRead(uint16_t a) {
	if (!hw.later) {
		if (a >> 12 == 5 && (a & 0xFFF) < 4) {
			return arcPpiRead(&board.ppi, a & 3, (a & 3) == 0 ? board.pedals : (a & 3) == 1 ? board.wheel : (uint8_t) *hw.port[2]);
		}
		return a >> 12 == 11 ? board.soundRam[a & (SOUND_RAM - 1)] : 0;
	} else if (a == 0x6000 || a == 0x6001) {
		unsigned const v = a & 1 ? (board.foot[1] & 15) << 4 : (board.foot[0] & 15) << 4 | (*hw.wheel & 15);
		return hw.junior ? (uint8_t) v : mirrored(v);
	} else if (!hw.junior && (a & 0xFFFC) == 0x6800) {
		return arcPpiRead(&board.ppi, a & 3, (a & 3) == 0 ? (uint8_t) *hw.port[0] : (a & 3) == 2 ? (uint8_t) *hw.port[2] : 0xFF);
	}
	return 0;
}

static void soundWrite(uint16_t a, uint8_t data) {
	uint16_t const timer = !hw.later ? 0x6000 : hw.junior ? 0x5000 : 0x7000, asks = !hw.later ? 0x4000 : hw.junior ? 0x7000 : 0x7800;
	if ((a & 0xFFFC) == timer) {
		timerWrite(a & 3, data);
	} else if (a == asks) {
		board.sound.irq = 1;
	} else if (!hw.later && a >> 12 == 7) {
		board.pedals = (uint8_t) ((board.foot[1] & 15) << 4 | (board.foot[0] & 15)), board.wheel = *hw.wheel & 15;
	} else if (!hw.later && a >> 12 == 11) {
		board.soundRam[a & (SOUND_RAM - 1)] = data;
	} else if (!hw.junior && (a & 0xFFFC) == (hw.later ? 0x6800 : 0x5000)) {
		arcPpiWrite(&board.ppi, a & 3, data);
	}
}

static uint8_t soundIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	return hw.later && (at == 0x40 || at == 0x80) ? psgRead(&board.psg[at >> 7], wiringOf(at >> 7)) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFE, n = at == 0x80;
	if (at != 0x40 && !(n && hw.later)) {
		return;
	}
	if (port & 1) {
		psgAddress(&board.psg[n], data);
	} else {
		soundTo(now());
		psgWrite(&board.psg[n], wiringOf(n), data);
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The 8086s ---

static void ask(unsigned what) {                           // what another processor is told: it gets there first
	board.asked |= what;
	arc8086Stop();
}

static uint16_t gameRead(uint32_t a) {
	if (a >> 16 == 1) {
		uint16_t const at = a >> 1 & 0x7FFF;
		const uint8_t* const page = soundBus.read[at >> 8];
		return page ? page[at & 0xFF] : soundRead(at);
	}
	return a == 0xB000 ? *hw.dips & 0xFFFE : a >> 12 == (hw.later ? 4 : 6) ? 0xFFFF : 0;
}

static void gameWrite(uint32_t a, uint16_t data, uint16_t mask) {
	(void) mask;
	if (a >> 16 == 1) {
		uint16_t const at = a >> 1 & 0x7FFF;
		uint8_t* const page = soundBus.write[at >> 8];
		if (page) {
			page[at & 0xFF] = (uint8_t) data;
		} else {
			soundWrite(at, (uint8_t) data);
		}
		return;
	}
	switch (a) {
	case 0xB000: ask(data & 1 ? SOUND_ON : SOUND_OFF); break;
	case 0xC000: board.video.colors = hw.later ? data : data & 0x0707; break;
	case 0xD000: board.video.stripesStep = board.video.stripes = 0; break;
	case 0xD002: board.video.stripesStep = (uint8_t) data; break;
	case 0xE000:
		if (hw.later) {
			board.video.sky = (uint8_t) data;
		} else {
			board.video.locked = data & 1;
		}
		break;
	case 0xF002:
		if (!hw.later) {
			break;
		}
		// fallthrough
	case 0xF000: ask(RESUMES); break;
	}
}

static uint8_t gameTaken(void) {
	board.cpu[GAME].irq = 0;
	return hw.junior ? 0 : 0xFF;                           // (buggyboyjr has nothing on the bus then, as MAME has it)
}

static uint16_t mathRead(uint32_t a) {
	return a >> 12 == 3 ? tx1MathRead(&board.math, &hw.roms, a & 0xFFF) : (a >= 0x800 && a < 0x1000) || (a >= 0x5000 && a < 0x8000)
		? tx1MathSees(&board.math, &hw.roms, a) : 0;
}

static void mathWrite(uint32_t a, uint16_t data, uint16_t mask) {
	if (a >> 12 == 3) {
		tx1MathWrite(&board.math, &hw.roms, a & 0xFFF, data);
	} else if (a >= 0x800 && a < 0x1000) {
		uint16_t* const to = &board.mathRam[(a & (TX1_RAM - 1)) >> 1];
		*to = (*to & (uint16_t) ~mask) | (data & mask);
	} else if (a >= 0x2400 && a < (hw.later ? 0x2500u : 0x2800u)) {
		tx1RoadWrite(&board.video, hw.later, a & 0x3FF, data);
		if (hw.later && (a & 0xE0) == 0xE0) {
			ask(HALTS);
		}
	} else if (!hw.later && a >= 0x2800 && a < 0x2C00) {
		ask(HALTS);
	} else if (!hw.later && a >= 0x2C00 && a < 0x3000) {
		board.video.flags = (uint8_t) data;
	}
}

// --- Running: each in turn up to what the others wait for ---

static void runTo(int64_t ticks, int64_t* at) {
	while (*at < ticks) {
		int64_t until = board.ticker < ticks ? board.ticker : ticks;
		for (unsigned i = 0; i < 2; i++) {
			uint8_t const before = board.asked;
			running = i == GAME ? BY_GAME : BY_MATH;
			arc8086Run(&board.cpu[i], &bus[i], arcCycleFrom(&board.clock[i], until));
			if (board.asked != before) {
				int64_t const then = (int64_t) arcTicks(&board.clock[i], board.cpu[i].clock);
				until = then < until ? then : until;
			}
		}
		running = BY_SOUND;
		arcZ80Run(&board.sound, &soundBus, arcCycleFrom(&board.soundClock, until));
		if (board.asked & (RESUMES | HALTS)) {
			board.cpu[MATH].waits = (board.asked & HALTS) != 0;
		}
		if (board.asked & (SOUND_ON | SOUND_OFF)) {
			board.sound.held = (board.asked & SOUND_OFF) != 0;
		}
		board.asked = 0;
		*at = until > *at ? until : *at;
		if (*at >= board.ticker) {
			board.sound.irq = 1, board.ticker += hw.tickerTicks;
		}
	}
}

static void clocksSet(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcClockRate(&board.clock[i], i == GAME ? arcCpuPercent : 100, CPU_TICKS * 100);
	}
	arcClockRate(&board.soundClock, 1, hw.soundTicks);
	arcClockRate(&board.engineClock, ENGINE_HERTZ, TICKS);
}

// The boards count how far a pedal has moved, in four bits: one that is down at once would have gone back a step for them. (MAME's moves by
// itself only if it is a key.)
static void feetMove(void) {
	enum { STEP = 2 };
	for (unsigned i = 0; i < 2; i++) {
		int const to = (int) (*hw.pedal[i] & 31), at = board.foot[i];
		board.foot[i] = (uint8_t) (arcMameLike || (to - at <= STEP && at - to <= STEP) ? to : to > at ? at + STEP : at - STEP);
	}
}

static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	feetMove();
	int64_t at = 0;
	clocksSet();
	int64_t const asks = (int64_t) (((hw.later ? LATER_LINES : TX_LINES) - 1) * DOTS + ASKS_DOT) * DOT;
	runTo(asks, &at);
	board.cpu[GAME].irq = 1;
	runTo(hw.frame, &at);
	tx1Draw(&board.video, &hw.look, arcPictureSkipped ? NULL : hw.pens);
	board.video.stripes = (uint8_t) (board.video.stripes + board.video.stripesStep);
	for (unsigned i = 0; i < (unsigned) (arcOutput.width * arcOutput.height) && !arcPictureSkipped; i++) {
		arcPicture[i] = hw.colors[hw.pens[i]];
	}

	memset(sums, 0, sizeof(sums[0]) * 2 * hw.sounds);
	soundTo(hw.frame);
	for (unsigned i = 0; i <= hw.later; i++) {             // the first is heard on the left, the second on the right; tx1's one on both
		for (unsigned n = 0; n < notes[i].count && hw.later; n++) {
			notes[i].left[n] = i ? 0 : notes[i].left[n], notes[i].right[n] = i ? notes[i].right[n] : 0;
		}
		arcStreamMix(&notes[i], sums, hw.sounds);
		psgFrame(&board.psg[i], hw.frame / hw.stepTicks);
	}
	arcStreamMix(&engines, sums, hw.sounds);
	arcSoundFinish(sums, hw.sounds);
	board.engineAt -= arcClockFrame(&board.engineClock, hw.frame);
	board.ticker -= hw.frame;
	for (unsigned i = 0; i < 2; i++) {
		arc8086Frame(&board.cpu[i], arcClockFrame(&board.clock[i], hw.frame));
	}
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, hw.frame));
}

static void power(void) {
	uint16_t kept[RAM / 2];
	memcpy(kept, board.ram, sizeof(kept));
	memset(&board, 0, sizeof(board));
	memcpy((uint8_t*) board.ram + (arcKept.data - (uint8_t*) board.ram), (uint8_t*) kept + (arcKept.data - (uint8_t*) board.ram), arcKept.size);
	arcClockSet(&board.clock[GAME], arcCpuPercent, CPU_TICKS * 100);
	arcClockSet(&board.clock[MATH], 100, CPU_TICKS * 100);
	arcClockSet(&board.soundClock, 1, hw.soundTicks);
	arcClockSet(&board.engineClock, ENGINE_HERTZ, TICKS);
	arc8086Power(&board.cpu[GAME]);
	arc8086Power(&board.cpu[MATH]);
	arcZ80Power(&board.sound);
	board.sound.vector = 0xFF;
	arcPpiReset(&board.ppi);
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&notes[i], (double) TICKS / hw.stepTicks / wiringOf(i)->steps, arcOutput.soundRate, hw.later ? 0.075 : 0.05);
	}
	arcStreamSet(&engines, ENGINE_HERTZ, arcOutput.soundRate, 0.2);
	board.noise = 1 << 8;
	board.ticker = hw.tickerTicks;
	board.quiet[0] = board.quiet[1] = 1;
	board.video.drawn = hw.junior;
}

static void stateLoaded(void) {
	clocksSet();
	for (unsigned i = 0; i < 2; i++) {
		arc8086Loaded(&board.cpu[i]);
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&notes[i]);
	}
	arcZ80Loaded(&board.sound);
	arcStreamLoaded(&engines);
	board.ticker = board.ticker < 0 || board.ticker > hw.tickerTicks ? 0 : board.ticker;
	board.engineAt = board.engineAt < 0 || board.engineAt > 1 ? 0 : board.engineAt;
	board.math.at &= 0x1FF, board.math.state &= 15, board.math.lower &= 1, board.math.first &= 1;
	board.asked = 0;
}

// --- Loading ---

static void colorsLoad(void) {
	static struct Net const net = { NET_TTL, NET_PLAIN, 5000, { { NET_NONE, 4, 0, 0, { 2200, 1000, 470, 220 } }, { NET_NONE, 4, 0, 0, { 2200, 1000, 470, 220 } },
		{ NET_NONE, 4, 0, 0, { 2200, 1000, 470, 220 } } } };
	const uint8_t* const p = hw.look.proms;
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = 0;
		for (unsigned c = 0; c < 3; c++) {
			unsigned const v = p[i + c * 0x100 + (hw.later ? 0 : 0x300)];
			unsigned const level = !hw.later ? netLevel(&net, c, v & 15)
				: 6u * (p[i + 0x300] >> (2 - c) & 1) + 0x0D * (v & 1) + 0x1E * (v >> 1 & 1) + 0x41 * (v >> 2 & 1) + 0x8A * (v >> 3 & 1);
			hw.colors[i] = hw.colors[i] << 8 | (level > 255 ? 255 : level);
		}
	}
}

static int32_t weighed(const double* ohms, unsigned count, double most, unsigned bits) {  // the voltage between resistors that are at 0 or at the supply
	double all = 0, high = 0;
	for (unsigned i = 0; i < count; i++) {
		all += 1 / ohms[i], high += bits >> i & 1 ? 1 / ohms[i] : 0;
	}
	return (int32_t) (high / all * most + 0.5);
}

static void levelsLoad(void) {
	static double const engine[3][4] = { { 390e3, 180e3, 180e3, 180e3 }, { 180e3, 390e3, 56e3 }, { 390e3, 390e3, 180e3 } }, later[4] = { 330e3, 220e3, 330e3, 220e3 };
	static uint8_t const steps[16] = { 0x0, 0x1, 0xE, 0xF, 0x8, 0x9, 0x6, 0x7, 0xC, 0xD, 0xE, 0xF, 0x4, 0x5, 0x6, 0x7 };
	static double const shunts[4] = { 180e3 + 250, 56e3 + 250, 22e3 + 250, 250 }, series[4] = { 5600, 10000, 22000, 47000 };
	for (unsigned i = 0; i < 16; i++) {
		hw.weights[0][i] = weighed(engine[0], 4, 10000, i);
		unsigned const three = (i & 3) | (i >> 1 & 4);     // (the third stage's isn't wired to the others' mixers)
		hw.weights[1][i] = weighed(engine[1], 3, 10000, three), hw.weights[2][i] = weighed(engine[2], 3, 10000, three);
		hw.voltages[i] = weighed(later, 4, 16384, steps[i]);
		double const through = 100e3 + 250;
		double sum = hw.later ? 0 : 1 / through;
		for (unsigned n = 0; n < 4; n++) {
			bool const on = i >> n & 1;
			sum += !hw.later ? on ? 1 / shunts[n] : 0 : on ? 1 / (1 / series[n] + 1 / 250.0) : series[n];
		}
		hw.gains[i] = hw.later ? -1 / (1 / sum + 1 / 100e3) / 100e3 : -1 / sum / 180e3;
	}
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const game = arcMemory("main_cpu"), *const math = arcMemory("math_cpu"), *const sound = arcMemory("soundbrd:audio_cpu");
	const struct ArcMemory *const table = arcMemory("au_data"), *const letters = arcMemory("char_tiles"), *const shapes = arcMemory("obj_tiles");
	const struct ArcMemory *const road = arcMemory("road"), *const map = arcMemory("obj_map"), *const luts = arcMemory("obj_luts"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.junior = !strcmp(arcGame.set->machine, "buggybjr"), hw.later = hw.junior || !strcmp(arcGame.set->machine, "buggyboy");
	if (!game || game->size < 0x100000 || !math || math->size < 0x8000 || !sound || sound->size < 0x4000 || !table || table->size < 0x8400
		|| !letters || letters->size < 0x8000 || !shapes || shapes->size < (hw.later ? 0x40000u : 0x10000u) || !road || road->size < (hw.later ? 0x4680u : 0x6000u)
		|| !map || map->size < (hw.later ? 0x10000u : 0x8000u) || !luts || luts->size < 0x6000 || !proms || proms->size < 0x1900) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.look = (struct Tx1Look) { board.text, board.road, board.objects, letters->data, shapes->data, road->data, map->data, luts->data, proms->data,
		hw.junior ? 1 : TX1_SCREENS, hw.later, hw.junior };
	hw.roms = (struct Tx1Roms) { (const uint16_t*) (const void*) table->data, (const uint16_t*) (const void*) (table->data + 0x8000), math->data, board.mathRam, hw.later };
	hw.frame = (uint32_t) DOTS * (hw.later ? LATER_LINES : TX_LINES) * DOT;
	hw.soundTicks = hw.later ? 8 : 10, hw.tickerTicks = hw.later ? 65536 : 81920, hw.stepTicks = hw.later ? 128 : 320;
	hw.sounds = hw.frame / hw.stepTicks / wiringOf(0)->steps;
	wirings[0].in = hw.junior ? juniorIn : NULL;
	hw.dips = arcPort("DSW"), hw.wheel = arcPort("AN_STEERING"), hw.pedal[0] = arcPort("AN_ACCELERATOR"), hw.pedal[1] = arcPort("AN_BRAKE");
	hw.port[0] = arcPort(hw.junior ? "YM2149_IC19_A" : "PPI_PORTA"), hw.port[1] = arcPort("YM2149_IC19_B"), hw.port[2] = arcPort("PPI_PORTC");
	colorsLoad();
	levelsLoad();
	tx1VideoLoad(&hw.look);

	uint8_t* const ram = (uint8_t*) board.ram;
	memset(bus, 0, sizeof(bus));
	struct Arc8086Bus* const g = &bus[GAME];
	if (hw.later) {
		arc8086Map(g, 0x00000, 0x03FFF, ram, ram);
		arc8086Map(g, 0x20000, 0x2FFFF, game->data + 0x20000, NULL);
		arc8086Map(g, 0xF0000, 0xFFFFF, game->data + 0xF0000, NULL);
	} else {
		for (uint32_t at = 0; at < 0x6000; at += 0x1000) {
			arc8086Map(g, at, at + 0xFFF, ram + (at & 0x6000), ram + (at & 0x6000));
		}
		for (uint32_t at = 0x20000; at < 0x100000; at = (at + 0x10000) | 0x20000) {
			arc8086Map(g, at, at + 0xFFFF, game->data + 0x20000, NULL);
		}
	}
	arc8086Map(g, 0x08000, hw.junior ? 0x08FFF : 0x09FFF, board.text, board.text);
	arc8086Map(g, 0x0A000, 0x0AFFF, board.road, board.road);
	g->readOther = gameRead, g->writeOther = gameWrite, g->acknowledge = gameTaken;
	struct Arc8086Bus* const m = &bus[MATH];
	arc8086Map(m, 0x00000, 0x007FF, board.mathRam, board.mathRam);
	arc8086Map(m, 0x01000, 0x01FFF, board.road, board.road);
	arc8086Map(m, 0x02000, 0x023FF, board.objects, board.objects);
	arc8086Map(m, 0x04000, 0x04FFF, math->data + 0x4000, NULL);
	for (uint32_t at = 0x0C000; at < 0x100000; at += 0x8000) {
		arc8086Map(m, at, at + 0x3FFF, math->data + 0x4000, NULL);
	}
	m->readOther = mathRead, m->writeOther = mathWrite;
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&soundBus, 0x0000, hw.later ? 0x3FFF : 0x1FFF, sound->data, NULL);
	for (unsigned i = 0; i < 2; i++) {
		uint16_t const at = hw.later ? i ? 0xC000 : 0x4000 : i ? 0x3800 : 0x3000;
		arcZ80Map(&soundBus, at, at + SOUND_RAM - 1, board.soundRam, board.soundRam);
	}
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundTaken;

	arcOutput.width = TX1_WIDTH * hw.look.screens, arcOutput.height = TX1_HEIGHT;
	arcOutput.frameRate = (double) TICKS / hw.frame, arcOutput.soundRate = arcOutput.frameRate * hw.sounds;
	arcOutput.aspect = 4.0 / 3.0 * hw.look.screens;
	arcKept = hw.later ? (struct ArcKept) { ram, 0x4000 } : (struct ArcKept) { ram + 0x4000, 0x1000 };
	arcWork = arcWatched[0] = (struct ArcWork) { ram, RAM, 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.text, TEXT, 0x8000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.road, ROAD, 0xA000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, 0x300, 0x2000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.mathRam, TX1_RAM, 0 };
	arcWatched[5] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&engines);
	return true;
}

static void unload(void) {
}

static void mode(void) {
}

const struct ArcBoard tx1Board = { "Tatsumi's racing boards with two 8086s", load, unload, power, frame, mode };
