/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "capvoice.h"

#include <string.h>

enum { RESET = 0x80, FAST = 0x40 };  // the MSM5205's pins
enum { SAMPLES = 48000 };

static struct CapVoice* v;
static struct ArcZ80Bus bus;
static struct ArcStream spoken;
static uint64_t base;
static uint32_t hertz;
static double loud;

static int64_t half(void) {          // 48 of its clocks, or 24
	return (int64_t) (base / (v->pins & FAST ? 16000 : 8000));
}

static int64_t capture(void) {       // 6 of them
	return (int64_t) (base / 64000);
}

static unsigned steps(void) {        // ticks to a sample
	return (unsigned) (base / SAMPLES);
}

static void next(void) {
	v->cpu.event = arcCycleFrom(&v->clock, v->due < v->edge ? v->due : v->edge);
}

static void event(int64_t now) {
	if (v->due != INT64_MAX && now >= arcCycleFrom(&v->clock, v->due)) {
		int level = 0;
		arcDacTo(&v->dac, steps(), v->due, &spoken);
		if (v->pins & RESET) {
			msm5205Reset(&v->msm);
		} else {
			level = msm5205Next(&v->msm, v->pins & 15);
		}
		arcDacLevels(&v->dac, (int16_t) (level * 8), (int16_t) (level * 8));
		v->due = INT64_MAX;
	}
	if (now >= arcCycleFrom(&v->clock, v->edge)) {
		int64_t const at = v->edge;
		v->vck ^= 1;
		v->edge += half();
		v->cpu.irq = v->vck;
		if (!v->vck) {
			v->due = at + capture();
		}
	}
	next();
}

static uint8_t in(uint16_t port) {
	return port & 0xFF ? 0 : v->latch;
}

static void out(uint16_t port, uint8_t data) {
	if ((port & 0xFF) == 1) {
		bool const turned = (v->pins ^ data) & FAST;
		v->pins = data;
		if (turned) {                // (its divider starts anew)
			v->edge = (int64_t) arcTicks(&v->clock, arcZ80Now()) + half();
		}
		next();
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void taken(void) {
	v->cpu.irq = 0;
}

void capVoiceWire(struct CapVoice* state, const uint8_t* program, uint32_t hertz_, uint64_t base_, double gain) {
	v = state, hertz = hertz_, base = base_, loud = gain;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.event = event, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, 0xFFFF, program, NULL);
	arcStreamPart(&spoken);
}

void capVoicePower(void) {
	memset(v, 0, sizeof(*v));
	arcClockSet(&v->clock, hertz, base);
	arcZ80Power(&v->cpu);
	v->cpu.vector = 0xFF;
	arcDacPower(&v->dac);
	msm5205Reset(&v->msm);
	arcStreamSet(&spoken, (double) base / steps(), arcOutput.soundRate, loud);
	v->edge = half(), v->due = INT64_MAX;
	next();
}

void capVoiceTo(uint64_t ticks) {
	arcZ80Run(&v->cpu, &bus, arcCycles(&v->clock, ticks));
}

void capVoiceWrite(uint8_t data) {
	v->latch = data;
}

void capVoiceFrame(uint64_t ticks, int32_t* sums, unsigned n) {
	capVoiceTo(ticks);
	arcDacTo(&v->dac, steps(), (int64_t) ticks, &spoken);
	arcStreamMix(&spoken, sums, n);
	arcDacFrame(&v->dac, (int64_t) ticks);
	v->edge -= (int64_t) ticks, v->due -= v->due == INT64_MAX ? 0 : (int64_t) ticks;
	arcZ80Frame(&v->cpu, arcClockFrame(&v->clock, ticks));
}

void capVoiceLoaded(void) {
	uint64_t const rest = v->clock.rest;
	int64_t const least = -(int64_t) (ARC_Z80_LATE * base / hertz);
	arcClockSet(&v->clock, hertz, base);
	v->clock.rest = rest % base;
	arcZ80Loaded(&v->cpu);
	arcDacLoaded(&v->dac, steps());
	msm5205Loaded(&v->msm);
	arcStreamLoaded(&spoken);
	v->vck &= 1;
	v->edge = v->edge < least || v->edge > half() ? half() : v->edge;
	v->due = v->due < least || v->due > capture() ? INT64_MAX : v->due;
	next();
}
