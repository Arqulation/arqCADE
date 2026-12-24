/* Copyright (c) Alex Marshall, nimitz, austere
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/ics2115.cpp (BSD-3-Clause). */

#include "ics2115.h"

#include <math.h>
#include <string.h>

enum { FRACTION = 12, ADDRESS = 0xFFFFF, BANK = 20, VOLUMES = 4096, VOLUME = 14 };
enum { ULAW = 1, STOP = 2, BYTES = 4, LOOP = 8, BACK = 16, ASKS = 32, TURNED = 64, PENDING = 128 };  // a voice's config
enum { RAMP_DONE = 1 };  // its ramp's other bits are as config's, but for BYTES

static uint16_t volumes[VOLUMES];
static int16_t ulaws[256];
static uint16_t pans[256];
static uint16_t steps[32];

static void tables(void) {
	// A volume's upper four bits are the power of two that its lower eight, with a one before them, are taken times. (Measured on the chip.)
	for (unsigned i = 0; i < VOLUMES; i++) {
		unsigned const power = i >> 8, rest = i & 0xFF;
		volumes[i] = (uint16_t) (power ? (((0x100 | rest) << (power - 1)) + 0xFF) >> 8 : rest >> 7);
	}
	for (unsigned i = 0; i < 256; i++) {
		unsigned const power = ~i >> 4 & 7, rest = ~i & 15;
		int const level = (int) ((132u << power) - 132 + (rest << (power + 3)));
		ulaws[i] = (int16_t) (i & 0x80 ? -level : level);
		unsigned bits = 0;
		for (unsigned left = i; left; left >>= 1) {
			bits++;
		}
		pans[i] = (uint16_t) (i ? 17 - bits : 0xFFF);  // (what is taken from the volume, in the same measure: nothing left when it's all the way to the other side)
	}
	for (unsigned i = 0; i < 32; i++) {
		steps[i] = (uint16_t) (1024 * pow(2, i / 32.0) + 0.5);
	}
}

void ics2115Reset(struct Ics2115* s) {
	int64_t const at = s->at;
	memset(s, 0, sizeof(*s));
	s->at = at;
	s->last = ICS2115_VOICES - 1;
	s->timer[0] = s->timer[1] = INT64_MAX;
	for (unsigned n = 0; n < ICS2115_VOICES; n++) {
		s->voice[n].config = STOP, s->voice[n].ramp = RAMP_DONE, s->voice[n].pan = 0x7F;
	}
}

void ics2115Power(struct Ics2115* s) {
	tables();
	s->at = 0;
	ics2115Reset(s);
}

// --- Its voices ---

static bool plays(const struct Ics2115Voice* v) {
	return v->on && !(v->config & STOP);
}

// How far a voice's volume goes in a sample
static uint32_t rampStep(const struct Ics2115Voice* v) {
	unsigned const step = v->step + (v->mode & 1 ? 256u : 0);
	return (v->mode & 3) == 2 ? (uint32_t) v->step << 10 : ((uint32_t) steps[step & 31] << (step >> 5)) >> 10;
}

// The two below move on by a sample. True when that asks for an interrupt.
static bool ramp(struct Ics2115Voice* v, uint32_t step) {
	if (v->ramp & (RAMP_DONE | STOP)) {
		return false;
	}
	uint32_t const low = (uint32_t) v->low, high = (uint32_t) v->high, more = v->step;  // (it may go round)
	uint32_t at = (uint32_t) v->volume + (v->ramp & TURNED ? 0 - step : step);
	v->volume = (int32_t) at;
	if ((int32_t) (v->ramp & TURNED ? at - low : high - at) > 0) {
		return false;
	}
	bool const asks = v->ramp & ASKS;
	v->ramp |= asks ? PENDING : 0;
	if (v->config & BYTES) {
		return asks;  // (as MAME has it, whose authors say that they aren't sure of the ramps)
	}
	if (!(v->ramp & LOOP)) {
		v->ramp |= RAMP_DONE;
	} else if (v->ramp & BACK) {
		at = v->ramp & TURNED ? 2 * low - (at - more) : 2 * high - (at + more);
	} else {
		at = v->ramp & TURNED ? high + (at - more - low) : low - (high - (at + more));
	}
	v->volume = (int32_t) at;
	return asks;
}

static bool move(struct Ics2115Voice* v) {
	uint32_t const step = (uint32_t) v->pitch << 2;
	v->at += v->config & TURNED ? 0 - step : step;
	v->rest = (int32_t) (v->config & TURNED ? v->at - v->start : v->end - v->at);
	if (v->rest > 0) {
		return false;
	}
	bool const asks = v->config & ASKS;
	v->config |= asks ? PENDING : 0;
	if (!(v->config & LOOP)) {
		v->on = 0, v->config |= STOP;
		v->at = v->config & TURNED ? v->start : v->end;
		return asks;
	}
	v->config ^= v->config & BACK ? TURNED : 0;
	if (v->config & TURNED) {
		v->at = v->end + (uint32_t) v->rest;
		v->rest = (int32_t) (v->at - v->start);
	} else {
		v->at = v->start - (uint32_t) v->rest;
		v->rest = (int32_t) (v->end - v->at);
	}
	return asks;
}

struct Samples {  // what of the ROM a voice sees
	const uint8_t* data;
	uint32_t size, base;
};

static inline int byteAt(const struct Samples* m, uint32_t at) {
	at = m->base | (at & ADDRESS);
	return at < m->size ? m->data[at] : 0;
}

static inline int32_t sampleAt(const struct Ics2115Voice* v, const struct Samples* m) {
	uint32_t const at = v->at >> FRACTION;
	int32_t now, next;
	if (v->config & ULAW) {
		now = ulaws[byteAt(m, at)], next = ulaws[byteAt(m, at + 1)];
	} else if (v->config & BYTES) {
		now = (int8_t) byteAt(m, at) * 256, next = (int8_t) byteAt(m, at + 1) * 256;
	} else {
		// (After the loop's last sample its first is the next.)
		uint32_t const after = (v->config & (LOOP | BACK)) == LOOP && v->rest < v->pitch << 2 ? v->start >> FRACTION : at + 2;
		now = (int16_t) (byteAt(m, at + 1) << 8 | byteAt(m, at)), next = (int16_t) (byteAt(m, after + 1) << 8 | byteAt(m, after));
	}
	int32_t const part = v->at >> 3 & 0x1FF;
	return (now * 512 + (next - now) * part) >> 9;
}

static int32_t side(const struct Ics2115Voice* v, unsigned pan) {
	int32_t const at = (int32_t) ((uint32_t) v->volume >> VOLUME & (VOLUMES - 1)) - pans[pan];
	return at > 0 ? volumes[at] : 0;
}

static bool voiceRun(struct Ics2115Voice* v, const struct Ics2115Rom* rom, int32_t* sums, unsigned count) {
	struct Samples const from = { rom->data, rom->size, (uint32_t) (v->bank & 15) << BANK };
	uint32_t const step = rampStep(v);
	int32_t left = side(v, 255u - v->pan), right = side(v, v->pan);
	bool asks = false;
	for (unsigned i = 0; i < count && plays(v); i++) {
		int32_t const sample = sampleAt(v, &from);
		sums[2 * i] += (sample * left) >> 15;
		sums[2 * i + 1] += (sample * right) >> 15;
		asks |= move(v);
		if (!(v->ramp & (RAMP_DONE | STOP))) {
			asks |= ramp(v, step);
			left = side(v, 255u - v->pan), right = side(v, v->pan);
		}
	}
	return asks;
}

// --- Its interrupt ---

static bool waits(uint8_t bits) {
	return (bits & (ASKS | PENDING)) == (ASKS | PENDING);
}

static void askAgain(struct Ics2115* s) {
	s->asks = (s->pending & s->enabled) != 0;
	for (unsigned n = 0; n < ICS2115_VOICES && !s->asks; n++) {
		s->asks = waits(s->voice[n].config) || waits(s->voice[n].ramp);
	}
}

bool ics2115Irq(const struct Ics2115* s) {
	return s->asks;
}

int64_t ics2115Next(const struct Ics2115* s) {
	int64_t next = INT64_MAX;
	for (unsigned i = 0; i < 2; i++) {
		if (s->enabled >> i & 1 && !(s->pending >> i & 1) && s->timer[i] < next) {
			next = s->timer[i];
		}
	}
	for (unsigned n = 0; n <= s->last; n++) {
		const struct Ics2115Voice* const v = &s->voice[n];
		if (!plays(v)) {
			continue;
		}
		int64_t samples = INT64_MAX;
		if ((v->config & (ASKS | PENDING)) == ASKS) {
			int64_t const way = (int32_t) (v->config & TURNED ? v->at - v->start : v->end - v->at), step = v->pitch << 2;
			samples = way <= step ? 1 : step ? (way + step - 1) / step : samples;
		}
		if ((v->ramp & (ASKS | PENDING | RAMP_DONE | STOP)) == ASKS) {
			int64_t const step = rampStep(v), way = (int32_t) (v->ramp & TURNED ? (uint32_t) v->volume - (uint32_t) v->low : (uint32_t) v->high - (uint32_t) v->volume);
			int64_t const count = way <= step ? 1 : step ? (way + step - 1) / step : INT64_MAX;
			samples = count < samples ? count : samples;
		}
		if (samples != INT64_MAX && s->at + samples * ics2115Each(s) < next) {
			next = s->at + samples * ics2115Each(s);
		}
	}
	return next;
}

void ics2115To(struct Ics2115* s, const struct Ics2115Rom* rom, int64_t clock, struct ArcStream* out) {
	enum { MOST = 256 };
	bool asks = false;
	for (int64_t const each = ics2115Each(s); clock - s->at >= each;) {
		int64_t const due = (clock - s->at) / each;
		unsigned const count = due < MOST ? (unsigned) due : MOST;
		int32_t sums[2 * MOST];
		memset(sums, 0, 2 * count * sizeof(sums[0]));
		for (unsigned n = 0; n <= s->last; n++) {
			asks |= voiceRun(&s->voice[n], rom, sums, count);
		}
		for (unsigned i = 0; i < count; i++) {
			arcStreamAdd(out, sums[2 * i], sums[2 * i + 1]);
		}
		s->at += (int64_t) count * each;
	}
	for (unsigned i = 0; i < 2; i++) {
		if (s->timer[i] <= clock) {
			s->timer[i] += ((clock - s->timer[i]) / s->period[i] + 1) * s->period[i];
			s->pending |= (uint8_t) (1 << i);
			asks = true;
		}
	}
	if (asks) {
		askAgain(s);
	}
}

// --- The bus ---

static void timerSet(struct Ics2115* s, unsigned n, int64_t now) {
	uint32_t const period = ((s->scale[n] & 31u) + 1) * (s->preset[n] + 1u) << (4 + (s->scale[n] >> 5));
	if (s->period[n] != period) {
		s->period[n] = period, s->timer[n] = now + period;
	}
}

static uint32_t with(uint32_t word, unsigned shift, uint32_t mask, uint8_t data) {
	return (word & ~(0xFFu << shift)) | (data & mask) << shift;
}

// Half of one of the chosen voice's registers
static void voiceWrite(struct Ics2115* s, bool high, uint8_t data) {
	struct Ics2115Voice* const v = &s->voice[s->chosen];
	unsigned const upper = high ? 24 : 16, half = high ? 8 : 0;
	switch (s->reg) {
	case 0x01:
		v->pitch = (uint16_t) with(v->pitch, half, high ? 0xFF : 0xFE, data);
		return;
	case 0x02:
		v->start = with(v->start, upper, 0xFF, data);
		return;
	case 0x04:
		v->end = with(v->end, upper, 0xFF, data);
		return;
	case 0x09:
		v->written = (uint16_t) with(v->written, half, 0xFF, data);
		v->volume = v->written << 10;
		return;
	case 0x0A:
		v->at = with(v->at, upper, 0xFF, data);
		return;
	case 0x0B:
		v->at = with(v->at, half, high ? 0xFF : 0xF8, data);
		return;
	case 0x07: case 0x08:
		if (!high) {
			*(s->reg == 7 ? &v->low : &v->high) = data << 18;
		}
		return;
	default:
		break;
	}
	if (!high) {
		return;  // (the others are bytes, on the upper half)
	}
	switch (s->reg) {
	case 0x00:
		v->config = (uint8_t) ((v->config & PENDING) | (data & ~PENDING));
		askAgain(s);
		break;
	case 0x03:
		v->start = with(v->start, 8, 0xFF, data);
		break;
	case 0x05:
		v->end = with(v->end, 8, 0xFF, data);
		break;
	case 0x06:
		v->step = data;
		break;
	case 0x0C:
		v->pan = data;
		break;
	case 0x0D:
		v->ramp = (uint8_t) ((v->ramp & PENDING) | (data & ~PENDING));
		askAgain(s);
		break;
	case 0x0E:
		s->last = data & (ICS2115_VOICES - 1);
		break;
	case 0x10:
		v->control = data;
		v->on = !data;
		if (data == 0x0F) {  // (a guess of MAME's)
			v->config |= STOP, v->ramp |= STOP;
		}
		break;
	case 0x11:
		v->bank = data;
		break;
	case 0x12:
		v->mode = data;
		break;
	default:
		break;
	}
}

void ics2115Write(struct Ics2115* s, unsigned port, uint8_t data, int64_t now) {
	if ((port & 3) == 1) {
		s->reg = data;
	} else if (port & 2 && s->reg < 0x40) {
		voiceWrite(s, port & 1, data);
	} else if ((port & 3) == 2) {
		switch (s->reg) {
		case 0x40: case 0x41:
			s->preset[s->reg & 1] = data;
			timerSet(s, s->reg & 1, now);
			break;
		case 0x42: case 0x43:
			s->scale[s->reg & 1] = data;
			timerSet(s, s->reg & 1, now);
			break;
		case 0x4A:
			s->enabled = data;
			askAgain(s);
			break;
		case 0x4F:
			s->chosen = data % (s->last + 1);
			break;
		default:
			break;
		}
	}
}

// Which voice asks, and lets go of what it asks for
static uint8_t askedBy(struct Ics2115* s) {
	for (unsigned n = 0; n <= s->last; n++) {
		struct Ics2115Voice* const v = &s->voice[n];
		if ((v->config | v->ramp) & PENDING) {
			uint8_t const by = (uint8_t) (0xE0 | n), what = (uint8_t) ((v->config & PENDING ? 0x80 : 0) | (v->ramp & PENDING ? 0x40 : 0));
			v->config &= (uint8_t) ~PENDING, v->ramp &= (uint8_t) ~PENDING;
			askAgain(s);
			return by & (uint8_t) ~what;
		}
	}
	return 0xFF;
}

static uint16_t registerRead(struct Ics2115* s) {
	const struct Ics2115Voice* const v = &s->voice[s->chosen];
	switch (s->reg) {
	case 0x00: return (uint16_t) (((v->config & ~LOOP) | (v->on ? LOOP : 0)) << 8);
	case 0x01: return v->pitch;
	case 0x02: return (uint16_t) (v->start >> 16);
	case 0x03: return v->start & 0xFF00;
	case 0x04: return (uint16_t) (v->end >> 16);
	case 0x05: return v->end & 0xFF00;
	case 0x06: return v->step;
	case 0x07: return (uint16_t) (v->low >> 18);
	case 0x08: return (uint16_t) (v->high >> 18);
	case 0x09: return (uint16_t) (v->volume >> 10);
	case 0x0A: return (uint16_t) (v->at >> 16);
	case 0x0B: return v->at & 0xFFF8;
	case 0x0C: return (uint16_t) (v->pan << 8);
	case 0x0D: return v->ramp & ASKS ? 0x8100 : 0x0100;  // (what the programs wait for: as MAME has it)
	case 0x0E: return s->last;
	case 0x0F: return (uint16_t) (askedBy(s) << 8);
	case 0x10: return (uint16_t) (v->control << 8);
	case 0x11: return (uint16_t) (v->bank << 8);
	case 0x40: case 0x41:
		s->pending &= (uint8_t) ~(1 << (s->reg & 1));
		askAgain(s);
		return s->preset[s->reg & 1];
	case 0x43: return s->pending & 3;
	case 0x4A: return s->pending;
	case 0x4B: return 0x80;
	case 0x4C: return 1;  // its revision
	default: return 0;
	}
}

uint8_t ics2115Read(struct Ics2115* s, unsigned port) {
	switch (port & 3) {
	case 0: {
		uint8_t state = s->asks ? 0x80 : 0;
		state |= s->asks && s->enabled && s->pending & 3 ? 1 : 0;
		for (unsigned n = 0; n <= s->last && s->asks; n++) {
			state |= s->voice[n].config & PENDING ? 2 : 0;
		}
		return state;
	}
	case 1: return s->reg;
	case 2: return (uint8_t) registerRead(s);
	default: return (uint8_t) (registerRead(s) >> 8);
	}
}

uint16_t ics2115ReadWord(struct Ics2115* s) {
	return registerRead(s);
}

void ics2115Frame(struct Ics2115* s, int64_t cycles) {
	s->at -= cycles;
	for (unsigned i = 0; i < 2; i++) {
		s->timer[i] -= s->timer[i] == INT64_MAX ? 0 : cycles;
	}
}

void ics2115Loaded(struct Ics2115* s) {
	enum { LATE = ICS2115_VOICES * ICS2115_CLOCKS };
	s->last &= ICS2115_VOICES - 1, s->chosen %= s->last + 1u;
	s->at = s->at < -LATE || s->at > LATE ? 0 : s->at;
	for (unsigned i = 0; i < 2; i++) {
		uint32_t const period = ((s->scale[i] & 31u) + 1) * (s->preset[i] + 1u) << (4 + (s->scale[i] >> 5));
		if (s->timer[i] != INT64_MAX) {
			s->period[i] = period;
			s->timer[i] = s->timer[i] < -LATE || s->timer[i] > (int64_t) period + LATE ? period : s->timer[i];
		}
	}
	for (unsigned n = 0; n < ICS2115_VOICES; n++) {
		struct Ics2115Voice* const v = &s->voice[n];
		v->on = v->on != 0;
		v->low &= 0x3FC0000, v->high &= 0x3FC0000;
	}
}
