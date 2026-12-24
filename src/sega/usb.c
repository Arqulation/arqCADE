/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segausb.cpp (BSD-3-Clause). */

#include "usb.h"
#include "../pit8253.h"
#include "mcs48.h"

#include <math.h>
#include <string.h>

enum {
	CPU_HERTZ = 6000000 / 15, STEP_HERTZ = 2000000, STEPS = STEP_HERTZ / CPU_HERTZ,  // the 8035's machine cycles, and the sound's steps to each
	NOISE_STEPS = STEP_HERTZ / 100000,       // an MM5837's clock, which is only roughly so
	TURN_STEPS = 32,                         // what starts the third counters' pulses goes up and down once every 64 steps
	MIX_STEPS = STEP_HERTZ / USB_MIX_HERTZ, TIME_BITS = 8,
	GROUPS = 3, PROGRAM = 0x1000, WORK = 0x400, FRACTION = 16, FAR = 1 << 20,
};
enum { TIME_HELD = 0x80, READY = 0x40, BANK = 3 };  // the 8035's port 2
enum { HOLDS = 0x80 };                              // of what the main board writes

static struct {
	struct Mcs48 cpu;
	struct ArcClock clock;
	int64_t at, step;                        // machine cycles, and the sound's steps, from the frame's start
	struct Group {
		struct Pit8253 pit;
		double tones[2], gates[2];           // what the capacitors behind the tones hold, and the two filters'
		uint8_t level[3];                    // the converters
		uint8_t after;                       // the filters are behind the mix of all three rather than behind the noise
		uint8_t spare[4];
	} group[GROUPS];
	double pink[3], noise, out, sum;
	uint32_t shift;                          // the noise's register, of 17 bits
	uint32_t passed, from;                   // machine cycles up to this frame; when the 8035's timer began to count
	uint8_t noiseLeft, turnLeft, mixLeft;    // steps until each comes again
	uint8_t half, turned;                    // the tones' clock is every other step; the level that starts the pulses
	uint8_t in, given, port, held;           // from the main board, to it, the 8035's port 2, and whether it is held in reset
	uint8_t shut;                            // what comes after it lets nothing through
	uint8_t spare[6];
	uint8_t work[WORK], program[PROGRAM];
} usb;
static struct {
	const uint8_t* program;
	uint64_t base;
	double tone, noise, out, gate[2][2];     // how much of the way each filter goes in a step: the switched ones by the pulse
} hw;
static struct ArcStream stream;

// --- What sounds ---

static double part(double ohms, double farads) {
	return 1.0 - exp(-1.0 / (ohms * farads * STEP_HERTZ));
}

// So many steps in which no counter's output and no noise changes
static void filter(unsigned n) {
	double const bit = usb.shift >> 16 & 1;
	double pink0 = usb.pink[0], pink1 = usb.pink[1], pink2 = usb.pink[2], noise = usb.noise, out = usb.out, sum = usb.sum;
	struct Now { double tone[2], loud[3], held[2], gate[2], way[2]; bool after; } now[GROUPS];
	for (unsigned i = 0; i < GROUPS; i++) {
		const struct Group* const g = &usb.group[i];
		struct Now* const w = &now[i];
		unsigned const pulse = g->pit.counter[2].out;
		for (unsigned k = 0; k < 2; k++) {
			w->tone[k] = g->pit.counter[k].out, w->loud[k] = g->level[k] * (1.0 / 100.0);
			w->held[k] = g->tones[k], w->gate[k] = g->gates[k], w->way[k] = hw.gate[k][pulse];
		}
		w->loud[2] = g->level[2] * (1.0 / 33.0), w->after = g->after;
	}
	for (; n; n--) {
		pink0 = 0.99765 * pink0 + bit * 0.0990460;
		pink1 = 0.96300 * pink1 + bit * 0.2965164;
		pink2 = 0.57000 * pink2 + bit * 1.0526913;
		double const hiss = pink0 + pink1 + pink2 + bit * 0.1848 - noise;
		noise += hiss * hw.noise;
		double all = 0;
		for (unsigned i = 0; i < GROUPS; i++) {
			struct Now* const w = &now[i];
			double const first = w->tone[0] - w->held[0], second = w->tone[1] - w->held[1];
			w->held[0] += first * hw.tone, w->held[1] += second * hw.tone;
			double const tones = first * w->loud[0] + second * w->loud[1], hissed = hiss * 0.075;
			double const to = w->after ? hissed * w->loud[2] - tones : hissed;
			w->gate[0] += (to - w->gate[0]) * w->way[0];
			w->gate[1] += (w->gate[0] - w->gate[1]) * w->way[1];
			all += w->after ? w->gate[1] * 1.56 : tones - w->gate[1] * 1.56 * w->loud[2];
		}
		double const past = all - out;
		out += past * hw.out;
		sum += past;
	}
	for (unsigned i = 0; i < GROUPS; i++) {
		memcpy(usb.group[i].tones, now[i].held, sizeof(now[i].held));
		memcpy(usb.group[i].gates, now[i].gate, sizeof(now[i].gate));
	}
	usb.pink[0] = pink0, usb.pink[1] = pink1, usb.pink[2] = pink2, usb.noise = noise, usb.out = out, usb.sum = sum;
}

static void stepsTo(int64_t until) {
	while (usb.step < until) {
		uint32_t n = until - usb.step < usb.noiseLeft ? (uint32_t) (until - usb.step) : usb.noiseLeft;
		n = n < usb.turnLeft ? n : usb.turnLeft;
		n = n < usb.mixLeft ? n : usb.mixLeft;
		for (unsigned i = 0; i < GROUPS; i++) {
			for (unsigned k = 0; k < PIT8253_COUNTERS; k++) {
				uint32_t next = pit8253Next(&usb.group[i].pit, k);
				next = next > FAR ? FAR : k < 2 ? 2 * next - usb.half : next;
				n = n < next ? n : next;
			}
		}
		filter(n);
		for (unsigned i = 0; i < GROUPS; i++) {
			for (unsigned k = 0; k < PIT8253_COUNTERS; k++) {
				pit8253Run(&usb.group[i].pit, k, k < 2 ? (usb.half + n) >> 1 : n);
			}
		}
		usb.step += n, usb.half = (usb.half + n) & 1;
		usb.noiseLeft -= (uint8_t) n, usb.turnLeft -= (uint8_t) n, usb.mixLeft -= (uint8_t) n;
		if (!usb.noiseLeft) {
			usb.shift = (usb.shift << 1 | ((usb.shift >> 13 ^ usb.shift >> 16) & 1)) & 0x1FFFF;
			usb.noiseLeft = NOISE_STEPS;
		}
		if (!usb.turnLeft) {
			usb.turned ^= 1, usb.turnLeft = TURN_STEPS;
			for (unsigned i = 0; i < GROUPS; i++) {
				pit8253Gate(&usb.group[i].pit, 2, usb.turned);
			}
		}
		if (!usb.mixLeft) {
			double const level = usb.shut ? 0 : usb.sum * (0.1 / MIX_STEPS * 32768 * FRACTION);
			int32_t const sample = level > -1e9 && level < 1e9 ? (int32_t) floor(level + 0.5) : 0;
			arcStreamAdd(&stream, sample, sample);
			usb.sum = 0, usb.mixLeft = MIX_STEPS;
		}
	}
}

// --- The 8035 ---

// What its timer has counted, which goes on by itself, 7,812.5 times a second
static uint32_t timed(void) {
	return ((usb.passed + (uint32_t) usb.at) * STEPS) >> TIME_BITS;
}

static void portWrite(int port, uint8_t data) {
	if (port == 1) {
		usb.given = (usb.given & 0x80) | data >> 7;
	} else if (port == 2) {
		if (usb.port & ~data & TIME_HELD) {
			usb.from = timed();
		}
		usb.port = data;
		usb.given = (uint8_t) ((data & READY ? 0x80 : 0) | (usb.given & 1));
		usb.in &= data & READY ? 0xFF : HOLDS;
	}
}

static unsigned test(void) {  // (a wire on the board says which of the count's bits it is)
	return usb.port & TIME_HELD ? 0 : (timed() - usb.from) >> 4 & 1;
}

static uint8_t workRead(uint8_t at) {
	return usb.work[(usb.port & BANK) << 8 | at];
}

static void workWrite(uint8_t at, uint8_t data) {
	unsigned const place = (usb.port & BANK) << 8 | at;
	usb.work[place] = data;
	if (place >= GROUPS * 8) {
		return;
	}
	stepsTo(usb.at * STEPS);
	struct Group* const g = &usb.group[place >> 3];
	if (!(place & 4)) {
		pit8253Write(&g->pit, place & 3, data);
	} else if ((place & 3) < 3) {
		g->level[place & 3] = data;
	} else {
		g->after = data & 1;
	}
}

#define MCS48_NAME(x) segaUsbCpu##x
#define MCS48_BUS void
#define MCS48_ROM(m, a) ((void) (m), hw.program[(a) & (PROGRAM - 1)])
#define MCS48_XRD(m, a) ((void) (m), workRead(a))
#define MCS48_XWR(m, a, v) ((void) (m), workWrite(a, v))
#define MCS48_IN(m, p) ((void) (m), (uint8_t) ((p) == 1 ? usb.in | 0x80 : 0xFF))
#define MCS48_OUT(m, p, v) ((void) (m), portWrite(p, v))
#define MCS48_T0(m) 0
#define MCS48_T1(m) test()
#define MCS48_INT(m) 1
#define MCS48_EXPANDER(m, op, p, v) ((void) (op), (void) (p), (void) (v), (uint8_t) 0x0F)
#define MCS48_RAM_MASK 0x3F
#include "mcs48.inc"

static void cpuTo(int64_t until) {
	while (usb.at < until && !usb.held) {
		usb.at += segaUsbCpuStep(NULL, &usb.cpu);
	}
	usb.at = usb.at > until ? usb.at : until;
}

// --- For the board ---

uint8_t segaUsbRead(uint64_t ticks) {
	cpuTo(arcCycles(&usb.clock, ticks));
	return (uint8_t) ((usb.given & 0x81) | (usb.in & 0x7E));
}

void segaUsbWrite(uint64_t ticks, uint8_t data) {
	cpuTo(arcCycles(&usb.clock, ticks));
	bool const held = data & HOLDS;
	if (held && !usb.held) {
		segaUsbCpuReset(&usb.cpu);
		portWrite(1, 0xFF);
		portWrite(2, 0xFF);
	}
	usb.held = held;
	usb.in = usb.port & READY ? data : data & HOLDS;
}

uint8_t segaUsbProgramRead(uint16_t at) {
	return usb.program[at & (PROGRAM - 1)];
}

void segaUsbProgramWrite(uint16_t at, uint8_t data) {
	if (usb.held) {
		usb.program[at & (PROGRAM - 1)] = data;
	}
}

void segaUsbHeard(uint64_t ticks, bool heard) {
	cpuTo(arcCycles(&usb.clock, ticks));
	stepsTo(usb.at * STEPS);
	usb.shut = !heard;
}

static double sound(double level) {
	return level > -1e6 && level < 1e6 ? level : 0;
}

static void stateLoaded(void) {
	segaUsbCpuLoaded(&usb.cpu);
	usb.clock.hertz = CPU_HERTZ, usb.clock.base = hw.base, usb.clock.rest %= hw.base;
	usb.at = usb.at < 0 || usb.at > 100 ? 0 : usb.at, usb.step = 0;
	for (unsigned i = 0; i < GROUPS; i++) {
		struct Group* const g = &usb.group[i];
		pit8253Loaded(&g->pit);
		for (unsigned k = 0; k < 2; k++) {
			g->tones[k] = sound(g->tones[k]), g->gates[k] = sound(g->gates[k]);
		}
		g->after &= 1;
	}
	for (unsigned k = 0; k < 3; k++) {
		usb.pink[k] = sound(usb.pink[k]);
	}
	usb.noise = sound(usb.noise), usb.out = sound(usb.out), usb.sum = sound(usb.sum), usb.shift &= 0x1FFFF;
	usb.noiseLeft = usb.noiseLeft && usb.noiseLeft <= NOISE_STEPS ? usb.noiseLeft : NOISE_STEPS;
	usb.turnLeft = usb.turnLeft && usb.turnLeft <= TURN_STEPS ? usb.turnLeft : TURN_STEPS;
	usb.mixLeft = usb.mixLeft && usb.mixLeft <= MIX_STEPS ? usb.mixLeft : MIX_STEPS;
	usb.half &= 1, usb.turned &= 1, usb.held &= 1, usb.shut &= 1;
	arcStreamLoaded(&stream);
}

struct ArcStream* segaUsbLoad(uint64_t base) {
	const struct ArcMemory* const program = arcMemory("usbcpu");
	hw.program = program && program->size >= PROGRAM ? program->data : usb.program;
	hw.tone = part(10e3, 1e-6), hw.noise = part(33e3, 0.1e-6), hw.out = part(100e3, 4.7e-6);
	for (unsigned k = 0; k < 2; k++) {
		hw.gate[k][0] = part((k + 1) * 100e3, 0.01e-6), hw.gate[k][1] = part((k + 1) * 1e3, 0.01e-6);
	}
	hw.base = base;
	arcStatePart(&usb, sizeof(usb), stateLoaded);
	arcStreamPart(&stream);
	return &stream;
}

void segaUsbPower(double mixRate, double gain) {
	memset(&usb, 0, sizeof(usb));
	arcClockSet(&usb.clock, CPU_HERTZ, hw.base);
	segaUsbCpuReset(&usb.cpu);
	for (unsigned i = 0; i < GROUPS; i++) {
		pit8253Power(&usb.group[i].pit);
		pit8253Gate(&usb.group[i].pit, 2, false);
	}
	usb.shift = 0x15555;
	usb.noiseLeft = NOISE_STEPS, usb.turnLeft = TURN_STEPS, usb.mixLeft = MIX_STEPS;
	usb.held = 1;
	portWrite(1, 0xFF);
	portWrite(2, 0xFF);
	arcStreamSet(&stream, USB_MIX_HERTZ, mixRate, gain / FRACTION);
}

void segaUsbFrame(uint64_t ticks) {
	cpuTo(arcCycles(&usb.clock, ticks));
	int64_t const cycles = arcClockFrame(&usb.clock, ticks);
	stepsTo(cycles * STEPS);
	usb.at -= cycles, usb.step -= cycles * STEPS, usb.passed += (uint32_t) cycles;
}
