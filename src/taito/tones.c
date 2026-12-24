/* Copyright (c) Nicola Salmoria, Tomasz Slanina, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/flstory.cpp, taito/nycaptor.cpp and sound/ta7630.cpp (BSD-3-Clause). */

#include "tones.h"

#include <string.h>

enum { HERTZ = 4000000, SAMPLE = HERTZ / TONES_RATE, STEPS = MSM5232_SAMPLE / PSG_CLOCKS, DC = 14, LOUDEST = 15 };  // (the chips' clock is half the Z80's)
_Static_assert(SAMPLE == 2 * MSM5232_SAMPLE && STEPS * PSG_CLOCKS == MSM5232_SAMPLE, "all of it is on one grid");

// A TA7630's sixteen volumes, of 65536: a step down is 1.5 dB at first, and each an eighth of a dB more than the one before
static const int32_t volumes[16] = {
	1085, 1577, 2259, 3191, 4444, 6099, 8250, 11002, 14462, 18738, 23932, 30129, 37388, 45733, 55142, 65536,
};

static struct Tones* t;
static const struct TonesWiring* wiring;
static struct ArcZ80Bus bus;
static struct PsgWiring chip[2];
static struct ArcStream music, noises[2], voice;
static uint64_t baseTicks;  // a second's, on the board

// --- The chips ---

static void dacTo(int64_t cycle) {
	t->dacSum += (int64_t) (t->dac - 128) * 256 * (cycle - t->dacAt), t->dacAt = cycle;
}

// The samples that are whole by then, of everything
static void chipsTo(int64_t cycle) {
	int64_t const count = (cycle - t->at) / SAMPLE;
	if (count <= 0) {
		return;
	}
	unsigned const n = count < ARC_STREAM_MAX ? (unsigned) count : ARC_STREAM_MAX;
	int32_t const loud[2] = { t->on ? volumes[t->loud[0]] : 0, t->on ? volumes[t->loud[1]] : 0 };
	msm5232Run(&t->oki, n, loud, &music);
	for (unsigned p = 0; p < wiring->psgs; p++) {
		unsigned const from = noises[p].count;
		psgTo(&t->psg[p], &chip[p], t->psg[p].at + (int64_t) n * STEPS, &noises[p]);
		psgFrame(&t->psg[p], t->psg[p].at);
		int64_t const volume = t->on ? volumes[t->psgLoud[p]] : 0;
		for (unsigned i = from; i < noises[p].count && volume != volumes[LOUDEST]; i++) {
			noises[p].left[i] = noises[p].right[i] = (int32_t) (noises[p].left[i] * volume >> 16);
		}
	}
	for (unsigned i = 0; i < n; i++) {
		t->at += SAMPLE;
		if (t->dacAt < t->at) {
			dacTo(t->at);
		}
		int32_t const sound = t->on ? (int32_t) (t->dacSum / SAMPLE - (t->dacRest >> DC)) : 0;
		t->dacRest += sound, t->dacSum = 0;
		arcStreamAdd(&voice, sound, sound);
	}
}

static void portWrite(unsigned p, unsigned port, uint8_t data) {
	if (!port && wiring->portLoud) {  // (the other sets the treble and the bass, which aren't here)
		t->psgLoud[p] = data >> 4;
	}
}

static void firstOut(unsigned port, uint8_t data) {
	portWrite(0, port, data);
}

static void secondOut(unsigned port, uint8_t data) {
	portWrite(1, port, data);
}

// --- The Z80 ---

static void nmiSet(void) {  // for a byte that waits, once it has said that it wants to be told
	bool const now = t->nmiOn && t->toFull;
	t->cpu.nmi |= now && !t->nmiWas;
	t->nmiWas = now;
}

static unsigned placeOf(uint16_t at) {
	unsigned i = 0;
	while (wiring->places[i].kind && (at < wiring->places[i].first || at >= wiring->places[i].first + wiring->places[i].length)) {
		i++;
	}
	return i;
}

static uint8_t busRead(uint16_t at) {
	unsigned const i = placeOf(at);
	switch (wiring->places[i].kind) {
	case TONES_LATCH:
		t->toFull = 0;
		nmiSet();
		return t->toIt;
	case TONES_NMI_ON:
		return wiring->places[i].n ? (uint8_t) ((t->toFull ? 0 : 1) | (t->fromFull ? 2 : 0)) : 0;
	default:
		return 0;
	}
}

static void busWrite(uint16_t at, uint8_t data) {
	unsigned const i = placeOf(at), n = wiring->places[i].n;
	chipsTo(arcZ80Now());
	switch (wiring->places[i].kind) {
	case TONES_PSG:
		if (at & 1) {
			psgWrite(&t->psg[n], &chip[n], data);
		} else {
			psgAddress(&t->psg[n], data);
		}
		break;
	case TONES_OKI:
		msm5232Write(&t->oki, at - wiring->places[i].first, data);
		break;
	case TONES_LATCH:
		t->fromIt = data, t->fromFull = 1;
		break;
	case TONES_NMI_ON: case TONES_NMI_OFF:
		t->nmiOn = wiring->places[i].kind == TONES_NMI_ON;
		nmiSet();
		break;
	case TONES_DAC:
		dacTo(arcZ80Now());
		t->dac = data;
		break;
	case TONES_FIRST:
		t->loud[0] = data >> 4;
		break;
	case TONES_SECOND:
		t->loud[1] = data >> 4;
		break;
	case TONES_BOTH:
		t->loud[0] = data & 15, t->loud[1] = data >> 4;
		break;
	case TONES_ALL:
		t->loud[0] = t->loud[1] = data >> 4;
		break;
	case TONES_ON:
		t->on = data & 1;
		break;
	default:
		break;
	}
}

static int64_t every(void) {
	return arcMameLike && wiring->everyMame ? wiring->everyMame : wiring->every;
}

static void event(int64_t now) {
	if (now >= t->ask) {
		tonesAsk();
		t->ask += every();
	}
	t->cpu.event = t->ask;
}

static void acknowledge(void) {
	t->cpu.irq = 0;
}

// --- The board's side ---

void tonesWire(struct Tones* state, const struct TonesWiring* how, const uint8_t* program, uint64_t base) {
	t = state, wiring = how;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = busRead, bus.writeOther = busWrite, bus.event = event, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, how->programEnd, program, NULL);
	arcZ80Map(&bus, how->ram, how->ram + TONES_RAM - 1, state->ram, state->ram);
	arcZ80Map(&bus, 0xE000, 0xEFFF, program + 0xE000, NULL);  // (its test program, where there is one)
	chip[0] = chip[1] = (struct PsgWiring) { .yamaha = how->yamaha, .steps = STEPS, .out = firstOut };
	chip[1].out = secondOut;
	arcStreamPart(&music);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	arcStreamPart(&voice);
	baseTicks = base;
}

void tonesPower(void) {
	memset(t, 0, sizeof(*t));
	arcClockSet(&t->clock, HERTZ, baseTicks);
	arcZ80Power(&t->cpu);
	msm5232Power(&t->oki);
	psgPower(&t->psg[0]);
	psgPower(&t->psg[1]);
	t->loud[0] = t->loud[1] = t->psgLoud[0] = t->psgLoud[1] = LOUDEST, t->on = 1, t->dac = 128;
	t->ask = t->cpu.event = wiring->blanks ? INT64_MAX : every();
	arcStreamSet(&music, TONES_RATE, TONES_RATE, wiring->okiLoud > 0 ? wiring->okiLoud : 1.0);
	arcStreamSet(&noises[0], TONES_RATE, TONES_RATE, wiring->psgLoud / 2);  // (a PSG channel's most is the whole here, and half on MAME)
	arcStreamSet(&noises[1], TONES_RATE, TONES_RATE, wiring->psgLoud / 2);
	arcStreamSet(&voice, TONES_RATE, TONES_RATE, wiring->dacLoud);
}

void tonesTo(uint64_t ticks) {
	arcZ80Run(&t->cpu, &bus, arcCycles(&t->clock, ticks));
}

void tonesWrite(uint8_t data) {
	t->toIt = data, t->toFull = 1;
	nmiSet();
}

uint8_t tonesRead(void) {
	t->fromFull = 0;
	return t->fromIt;
}

void tonesHold(bool held) {
	if (!held && t->cpu.held) {
		arcZ80Reset(&t->cpu);
	}
	t->cpu.held = held;
}

void tonesAsk(void) {
	t->cpu.irq |= !t->cpu.held;
}

unsigned tonesFrame(uint64_t ticks, int32_t* sums) {
	tonesTo(ticks);
	int64_t const passed = arcClockFrame(&t->clock, ticks);
	chipsTo(passed);
	unsigned const n = music.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&music, sums, n);
	for (unsigned p = 0; p < wiring->psgs; p++) {
		arcStreamMix(&noises[p], sums, n);
	}
	arcStreamMix(&voice, sums, n);
	arcZ80Frame(&t->cpu, passed);
	t->at -= passed, t->dacAt -= passed;
	t->ask -= wiring->blanks ? 0 : passed;
	return n;
}

void tonesLoaded(void) {
	arcZ80Loaded(&t->cpu);
	uint64_t const rest = t->clock.rest;
	arcClockSet(&t->clock, HERTZ, baseTicks);
	t->clock.rest = rest % baseTicks;
	msm5232Loaded(&t->oki);
	psgLoaded(&t->psg[0]);
	psgLoaded(&t->psg[1]);
	for (unsigned i = 0; i < 2; i++) {
		t->loud[i] &= 15, t->psgLoud[i] &= 15;
	}
	t->at = t->at > 0 || t->at <= -SAMPLE ? 0 : t->at;
	t->dacAt = t->dacAt > 0 || t->dacAt < t->at ? t->at : t->dacAt;
	t->on &= 1, t->nmiOn &= 1, t->nmiWas &= 1, t->toFull &= 1, t->fromFull &= 1;
	int64_t const most = every();
	t->ask = wiring->blanks ? INT64_MAX : t->ask < -ARC_Z80_LATE || t->ask > most ? most : t->ask;
	t->cpu.event = t->ask;
	arcStreamLoaded(&music);
	arcStreamLoaded(&noises[0]);
	arcStreamLoaded(&noises[1]);
	arcStreamLoaded(&voice);
}
