/* Copyright (c) 2026 Magnominus
 * Copyright (c) 2025 Chris Siebert
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND MIT */

#include "rp2a03.h"

#include <string.h>

enum { REGISTERS = 0x4000, REGISTERS_END = 0x4018, STATUS = 0x15, PARTS = 4, SAMPLE_CYCLES = 4 };

static const uint8_t lengths[32] = {
	10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14, 12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30,
};
static const uint8_t duties[4] = { 0x80, 0xC0, 0xF0, 0x3F };  // the steps that are high, from the lowest bit on
static const uint16_t hisses[16] = { 4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068 };
static const uint16_t rates[16] = { 428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54 };

// The outputs' resistors make a voltage that is not the sum of the voices
static int16_t pulseLevels[31], otherLevels[16][16][128];

static void levelsMake(void) {
	if (pulseLevels[1]) {
		return;
	}
	for (int i = 1; i < 31; i++) {
		pulseLevels[i] = (int16_t) (95.88 / (8128.0 / i + 100.0) * 32768.0 + 0.5);
	}
	for (int t = 0; t < 16; t++) {
		for (int n = 0; n < 16; n++) {
			for (int d = 0; d < 128; d++) {
				double const sum = t / 8227.0 + n / 12241.0 + d / 22638.0;
				otherLevels[t][n][d] = (int16_t) (sum > 0 ? 159.79 / (1.0 / sum + 100.0) * 32768.0 + 0.5 : 0);
			}
		}
	}
}

// --- The voices ---

static void envelopeClock(struct Rp2a03Envelope* e) {
	if (e->starts) {
		e->starts = 0, e->decay = 15, e->divider = e->volume;
	} else if (e->divider) {
		e->divider--;
	} else {
		e->divider = e->volume;
		e->decay = e->decay ? (uint8_t) (e->decay - 1) : e->halt ? 15 : 0;
	}
}

static int sweepTo(const struct Rp2a03Pulse* p, bool second) {
	int const change = p->period >> p->sweepShift;
	return p->sweepDown ? p->period - change - !second : p->period + change;
}

static bool muted(const struct Rp2a03Pulse* p) {
	return p->period < 8 || (!p->sweepDown && sweepTo(p, true) > 0x7FF);
}

static void quarter(struct Rp2a03* p) {
	envelopeClock(&p->pulse[0].envelope);
	envelopeClock(&p->pulse[1].envelope);
	envelopeClock(&p->hiss);
	if (p->linearStarts) {
		p->linear = p->linearLoad;
	} else if (p->linear) {
		p->linear--;
	}
	p->linearStarts &= p->linearHolds;
}

static void lengthClock(uint8_t* length, bool halt) {
	*length = (uint8_t) (*length - (*length && !halt));
}

static void half(struct Rp2a03* p) {
	for (unsigned n = 0; n < 2; n++) {
		struct Rp2a03Pulse* const v = &p->pulse[n];
		lengthClock(&v->envelope.length, v->envelope.halt);
		if (!v->sweepCounter && v->sweeps && v->sweepShift && !muted(v)) {
			int const to = sweepTo(v, n == 1);
			v->period = (uint16_t) (to < 0 ? 0 : to);
		}
		if (!v->sweepCounter || v->sweepReload) {
			v->sweepCounter = v->sweepPeriod, v->sweepReload = 0;
		} else {
			v->sweepCounter--;
		}
	}
	lengthClock(&p->hiss.length, p->hiss.halt);
	lengthClock(&p->triangleLength, p->linearHolds);
}

// The frame counter: with four steps at 7457, 14913, 22371 and 29829 cycles, with five at 37281 in place of the last
static void framePart(struct Rp2a03* p) {
	static const uint16_t waits[2][PARTS] = { { 7456, 7458, 7458, 7458 }, { 7456, 7458, 14910, 7458 } };
	unsigned const part = p->part;
	quarter(p);
	if (part == 1 || part == 3) {
		half(p);
	}
	if (part == 3 && !p->five) {
		p->frameIrq |= !p->quiet;
	}
	p->part = (uint8_t) ((part + 1) & 3);
	p->frame += waits[p->five][part];
}

static void sampleStart(struct Rp2a03* p) {
	p->at = (uint16_t) (0xC000 + p->from * 64), p->left = (uint16_t) (p->length * 16 + 1);
}

static void sampleFetch(struct Rp2a03* p, const struct Rp2a03Bus* b) {
	if (!p->sampleFull && p->left) {
		const uint8_t* const page = b->read[p->at >> 8];
		p->sampleBuffer = page ? page[p->at & 0xFF] : b->readOther(p->at);
		p->sampleFull = 1, p->clock += SAMPLE_CYCLES;
		p->at = p->at == 0xFFFF ? 0x8000 : (uint16_t) (p->at + 1);
		if (!--p->left) {
			if (p->sampleLoops) {
				sampleStart(p);
			} else {
				p->sampleIrq |= p->sampleAsks;
			}
		}
	}
}

static void sampleBit(struct Rp2a03* p, const struct Rp2a03Bus* b) {
	if (!p->sampleSilent) {
		uint8_t const level = p->sampleLevel;
		p->sampleLevel = p->sampleBits & 1 ? (uint8_t) (level <= 125 ? level + 2 : level) : (uint8_t) (level >= 2 ? level - 2 : level);
	}
	p->sampleBits >>= 1;
	if (!p->sampleCount--) {
		p->sampleCount = 7;
		p->sampleSilent = !p->sampleFull;
		p->sampleBits = p->sampleBuffer, p->sampleFull = 0;
		sampleFetch(p, b);
	}
}

static uint8_t levelOf(const struct Rp2a03Envelope* e) {
	return !e->length ? 0 : e->constant ? e->volume : e->decay;
}

static int32_t pulseLevel(struct Rp2a03Pulse* v) {
	int32_t const period = 2 * (v->period + 1);
	v->timer -= RP2A03_CYCLES;
	while (v->timer <= 0) {
		v->timer += period, v->step = (v->step + 1) & 7;
	}
	return duties[v->duty] >> v->step & 1 && !muted(v) ? levelOf(&v->envelope) : 0;
}

static int32_t sound(struct Rp2a03* p, const struct Rp2a03Bus* b) {  // the next sample
	p->frame -= RP2A03_CYCLES;
	if (p->frame <= 0) {
		framePart(p);
	}
	int32_t const pulses = pulseLevel(&p->pulse[0]) + pulseLevel(&p->pulse[1]);
	int32_t triangle = 7;                          // (what is left of a triangle that is faster than anybody hears)
	if (p->trianglePeriod >= 2) {
		p->triangleTimer -= p->triangleLength && p->linear ? RP2A03_CYCLES : 0;
		while (p->triangleTimer <= 0) {
			p->triangleTimer += p->trianglePeriod + 1, p->triangleStep = (p->triangleStep + 1) & 31;
		}
		triangle = p->triangleStep < 16 ? 15 - p->triangleStep : p->triangleStep - 16;
	}
	p->hissTimer -= RP2A03_CYCLES;
	while (p->hissTimer <= 0) {
		unsigned const next = (p->shifter ^ p->shifter >> (p->hissShort ? 6 : 1)) & 1;
		p->hissTimer += hisses[p->hissRate], p->shifter = (uint16_t) (p->shifter >> 1 | next << 14);
	}
	p->sampleTimer -= RP2A03_CYCLES;
	while (p->sampleTimer <= 0) {
		p->sampleTimer += rates[p->sampleRate];
		sampleBit(p, b);
	}
	return pulseLevels[pulses] + otherLevels[triangle][p->shifter & 1 ? 0 : levelOf(&p->hiss)][p->sampleLevel];
}

static void soundTo(struct Rp2a03* p, const struct Rp2a03Bus* b, int64_t until) {
	while (p->heard + RP2A03_CYCLES <= until) {
		p->heard += RP2A03_CYCLES;
		int32_t const level = sound(p, b);
		if (b->stream) {
			arcStreamAdd(b->stream, level, level);
		}
	}
	p->cpu.irq = p->frameIrq | p->sampleIrq;
	bool const samples = p->left || p->sampleFull;
	p->event = p->heard + (samples ? p->sampleTimer : 1 << 20);
	if (!p->quiet && !p->five) {
		p->event = p->event < p->heard + p->frame ? p->event : p->heard + p->frame;
	}
	p->event = p->event < until + RP2A03_CYCLES ? until + RP2A03_CYCLES : p->event;
}

// --- Its registers ---

static void lengthSet(uint8_t* length, bool on, uint8_t data) {
	*length = on ? lengths[data >> 3] : *length;
}

static void envelopeSet(struct Rp2a03Envelope* e, uint8_t data) {
	e->halt = data >> 5 & 1, e->constant = data >> 4 & 1, e->volume = data & 15;
}

static void registerWrite(struct Rp2a03* p, const struct Rp2a03Bus* b, unsigned at, uint8_t data) {
	struct Rp2a03Pulse* const v = &p->pulse[at >> 2 & 1];
	soundTo(p, b, p->clock);
	switch (at) {
	case 0x00: case 0x04:
		envelopeSet(&v->envelope, data);
		v->duty = data >> 6;
		break;
	case 0x01: case 0x05:
		v->sweeps = data >> 7, v->sweepPeriod = data >> 4 & 7, v->sweepDown = data >> 3 & 1, v->sweepShift = data & 7, v->sweepReload = 1;
		break;
	case 0x02: case 0x06: v->period = (uint16_t) ((v->period & 0x700) | data); break;
	case 0x03: case 0x07:
		v->period = (uint16_t) ((v->period & 0xFF) | (data & 7) << 8), v->step = 0;
		lengthSet(&v->envelope.length, v->envelope.enabled, data);
		v->envelope.starts = 1;
		break;
	case 0x08: p->linearHolds = data >> 7, p->linearLoad = data & 0x7F; break;
	case 0x0A: p->trianglePeriod = (uint16_t) ((p->trianglePeriod & 0x700) | data); break;
	case 0x0B:
		p->trianglePeriod = (uint16_t) ((p->trianglePeriod & 0xFF) | (data & 7) << 8), p->linearStarts = 1;
		lengthSet(&p->triangleLength, p->triangleOn, data);
		break;
	case 0x0C: envelopeSet(&p->hiss, data); break;
	case 0x0E: p->hissShort = data >> 7, p->hissRate = data & 15; break;
	case 0x0F:
		lengthSet(&p->hiss.length, p->hiss.enabled, data);
		p->hiss.starts = 1;
		break;
	case 0x10:
		p->sampleAsks = data >> 7, p->sampleLoops = data >> 6 & 1, p->sampleRate = data & 15;
		p->sampleIrq &= p->sampleAsks;
		break;
	case 0x11: p->sampleLevel = data & 0x7F; break;
	case 0x12: p->from = data; break;
	case 0x13: p->length = data; break;
	case STATUS:
		p->pulse[0].envelope.enabled = data & 1, p->pulse[1].envelope.enabled = data >> 1 & 1, p->triangleOn = data >> 2 & 1, p->hiss.enabled = data >> 3 & 1;
		p->pulse[0].envelope.length = data & 1 ? p->pulse[0].envelope.length : 0, p->pulse[1].envelope.length = data & 2 ? p->pulse[1].envelope.length : 0;
		p->triangleLength = data & 4 ? p->triangleLength : 0, p->hiss.length = data & 8 ? p->hiss.length : 0;
		p->sampleIrq = 0;
		if (!(data & 0x10)) {
			p->left = 0;
		} else if (!p->left) {
			sampleStart(p);
			sampleFetch(p, b);
		}
		break;
	case 0x17:
		p->five = data >> 7, p->quiet = data >> 6 & 1;
		p->frameIrq &= !p->quiet;
		p->part = 0, p->frame = 7457 + 3;
		if (p->five) {
			quarter(p);
			half(p);
		}
		break;
	default: break;
	}
	soundTo(p, b, p->clock);
}

static uint8_t statusRead(struct Rp2a03* p, const struct Rp2a03Bus* b) {
	soundTo(p, b, p->clock);
	uint8_t const status = (uint8_t) ((p->pulse[0].envelope.length != 0) | (p->pulse[1].envelope.length != 0) << 1 | (p->triangleLength != 0) << 2 |
		(p->hiss.length != 0) << 3 | (p->left != 0) << 4 | p->frameIrq << 6 | p->sampleIrq << 7);
	p->frameIrq = 0;
	p->cpu.irq = p->sampleIrq;
	return status;
}

// --- The processor ---

struct Lines {
	struct Rp2a03* chip;
	const struct Rp2a03Bus* bus;
};

static uint8_t readAt(struct Lines* l, uint16_t at) {
	const uint8_t* const page = l->bus->read[at >> 8];
	l->chip->clock++;
	return page ? page[at & 0xFF] : at == REGISTERS + STATUS ? statusRead(l->chip, l->bus) : l->bus->readOther(at);
}

static void writeAt(struct Lines* l, uint16_t at, uint8_t data) {
	uint8_t* const page = l->bus->write[at >> 8];
	l->chip->clock++;
	if (page) {
		page[at & 0xFF] = data;
	} else if (at >= REGISTERS && at < REGISTERS_END) {
		registerWrite(l->chip, l->bus, at - REGISTERS, data);
		if (l->bus->echo && l->bus->write[0]) {
			l->bus->write[0][at & 0xFF] = data;
		}
	} else {
		l->bus->writeOther(at, data);
	}
}

#define M6502_NAME(x) rp2a03Cpu##x
#define M6502_BUS struct Lines
#define M6502_RD(m, a) readAt(m, a)
#define M6502_WR(m, a, v) writeAt(m, a, v)
#include "m6502.inc"

void rp2a03Map(struct Rp2a03Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write) {
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		b->read[page] = read ? read + ((page << 8) - start) : NULL;
		b->write[page] = write ? write + ((page << 8) - start) : NULL;
	}
}

static void reset(struct Rp2a03* p, const struct Rp2a03Bus* b) {
	struct Lines lines = { p, b };
	int64_t const now = p->clock;
	rp2a03CpuReset(&lines, &p->cpu);
	p->clock = now;
	p->cpu.nmi = false;
	registerWrite(p, b, STATUS, 0);
	p->frameIrq = 0;
}

void rp2a03Power(struct Rp2a03* p, const struct Rp2a03Bus* b) {
	levelsMake();
	memset(p, 0, sizeof(*p));
	p->shifter = 1, p->sampleSilent = 1, p->frame = 7457, p->sampleTimer = rates[0];
	reset(p, b);
}

void rp2a03Hold(struct Rp2a03* p, const struct Rp2a03Bus* b, bool held) {
	if (p->held && !held) {
		reset(p, b);
	}
	p->held = held;
}

void rp2a03Nmi(struct Rp2a03* p) {
	p->cpu.nmi |= !p->held;
}

void rp2a03Run(struct Rp2a03* p, const struct Rp2a03Bus* b, int64_t until) {
	struct Lines lines = { p, b };
	while (p->clock < until && !p->held) {
		if (p->clock >= p->event) {
			soundTo(p, b, p->clock);
		}
		rp2a03CpuStep(&lines, &p->cpu);
		p->cpu.p &= (uint8_t) ~FLAG_D;             // decimal numbers are cut off in this chip
	}
	p->clock = p->clock < until ? until : p->clock;
	soundTo(p, b, until);
}

void rp2a03Frame(struct Rp2a03* p, int64_t cycles) {
	p->clock -= cycles, p->heard -= cycles, p->event -= cycles;
}

static uint8_t least(uint8_t value, uint8_t most) {
	return value > most ? most : value;
}

static void envelopeLoaded(struct Rp2a03Envelope* e) {
	e->volume &= 15, e->decay &= 15, e->constant &= 1, e->halt &= 1, e->starts &= 1, e->enabled &= 1;
}

void rp2a03Loaded(struct Rp2a03* p) {
	levelsMake();
	rp2a03CpuLoaded(&p->cpu);
	p->clock = p->clock < 0 || p->clock > 100000 ? 0 : p->clock;
	p->heard = p->heard < -RP2A03_CYCLES || p->heard > 100000 ? 0 : p->heard;
	p->held &= 1, p->frameIrq &= 1, p->sampleIrq &= 1, p->five &= 1, p->quiet &= 1, p->part &= 3;
	p->frame = p->frame < 1 || p->frame > 30000 ? 7457 : p->frame;
	for (unsigned n = 0; n < 2; n++) {
		struct Rp2a03Pulse* const v = &p->pulse[n];
		envelopeLoaded(&v->envelope);
		v->period &= 0x7FF, v->duty &= 3, v->step &= 7, v->sweepShift &= 7, v->timer = v->timer < 1 || v->timer > 4096 ? 1 : v->timer;
	}
	envelopeLoaded(&p->hiss);
	p->triangleTimer = p->triangleTimer < 0 || p->triangleTimer > 2048 ? 0 : p->triangleTimer, p->trianglePeriod &= 0x7FF, p->triangleStep &= 31;
	p->hissTimer = p->hissTimer < 1 || p->hissTimer > 4068 ? 1 : p->hissTimer, p->hissRate &= 15, p->shifter &= 0x7FFF;
	p->sampleTimer = p->sampleTimer < 1 || p->sampleTimer > 428 ? 1 : p->sampleTimer, p->sampleRate &= 15, p->sampleCount &= 7;
	p->sampleLevel = least(p->sampleLevel, 127), p->left &= 0xFFF, p->linearHolds &= 1;
}
