/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/sound/qs1000.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

#include "qs1000.h"

#include <string.h>

enum {
	PLAYS = 1, PACKED = 2,                   // a voice's kind: it is heard, its samples are ADPCM
	PLACES = 0xFFFFFF, WHOLE = 1 << 18,      // of a sample's way to the next
	PITCHES = QS1000_CLOCKS / 32,            // how often a voice moves on by its pitch in one of our samples
	STEPS = 49,
	WAVE = 0x200, KEY = 0x00, CHANNEL = 0x0E, SELECT = 0x11, WAVE_REGS = 0x12,
	SOME = 256,
};

static struct Qs1000* chip;                  // the one that runs
static const struct Qs1000Wiring* with;
static struct ArcStream* to;

static inline uint8_t sampleByte(uint32_t at) {
	at &= PLACES;
	return at < with->samplesSize ? with->samples[at] : 0;
}

// --- The voices ---

// OKI's ADPCM: a nibble moves the level by a step, and makes the next step larger or smaller
static void unpack(struct Qs1000Voice* v, unsigned nibble) {
	static const int16_t sizes[STEPS] = {    // 16 * 1.1^n
		16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
		230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552
	};
	int const size = sizes[v->step];
	int const by = size / 8 + (nibble & 1 ? size / 4 : 0) + (nibble & 2 ? size / 2 : 0) + (nibble & 4 ? size : 0);
	int const signal = nibble & 8 ? v->signal - by : v->signal + by, step = v->step + (nibble & 4 ? 2 * (int) (nibble & 3) + 2 : -1);
	v->signal = (int16_t) (signal > 2047 ? 2047 : signal < -2048 ? -2048 : signal);
	v->step = (uint8_t) (step < 0 ? 0 : step >= STEPS ? STEPS - 1 : step);
}

// The voice comes to a sample
static bool arrive(struct Qs1000Voice* v) {
	if (v->at >= v->end) {
		v->kind = 0;
		return false;
	}
	if (v->kind & PACKED) {
		uint32_t const n = v->at - v->start;
		uint8_t const two = sampleByte(v->start + (n >> 1));
		unpack(v, n & 1 ? two & 15 : two >> 4);
		v->level = (int16_t) ((v->signal >> 4) * 4);
	} else {
		v->level = (int16_t) (sampleByte(v->at) - 128);
	}
	return true;
}

// Each of our samples is the mean of what the voice gives in its time
static void voiceRun(struct Qs1000Voice* v, int32_t* sums, unsigned count) {
	uint32_t const each = (uint32_t) v->pitch * PITCHES;
	int64_t const share = (INT64_C(1) << 36) / each;
	int32_t const left = v->reg[6] * v->reg[8], right = v->reg[7] * v->reg[8];
	for (unsigned i = 0; i < count && v->kind; i++) {
		int32_t mean = v->level * 256;
		if (v->part + each < WHOLE) {
			v->part += each;
		} else {
			uint32_t rest = each;
			int32_t area = 0;
			while (v->part + rest >= WHOLE) {
				area += v->level * (int32_t) (WHOLE - v->part);
				rest -= WHOLE - v->part, v->part = 0;
				v->at = (v->at + 1) & PLACES;
				if (!arrive(v)) {
					v->level = 0;
				}
			}
			area += v->level * (int32_t) rest;
			v->part += rest;
			mean = (int32_t) (area * share >> 28);
		}
		sums[2 * i] += (int32_t) ((int64_t) mean * left >> 12);
		sums[2 * i + 1] += (int32_t) ((int64_t) mean * right >> 12);
	}
}

static void soundTo(int64_t clock) {
	while (chip->made + QS1000_CLOCKS <= clock) {
		static int32_t sums[2 * SOME];
		int64_t const due = (clock - chip->made) / QS1000_CLOCKS;
		unsigned const n = due < SOME ? (unsigned) due : SOME;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		for (unsigned i = 0; i < QS1000_VOICES; i++) {
			if (chip->voice[i].kind) {
				voiceRun(&chip->voice[i], sums, n);
			}
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(to, sums[2 * i], sums[2 * i + 1]);
		}
		chip->made += (int64_t) n * QS1000_CLOCKS;
	}
}

// The registers name an entry of six bytes: the pitch, two that nobody knows, and the place of a sample's description of 16 bytes or more, of which
// eight are its start, where it repeats from and its end; then bit 3 is ADPCM's. The others will be its envelope and filter
static void start(struct Qs1000Voice* v) {
	uint32_t const entry = (uint32_t) (v->reg[1] << 16 | v->reg[2] << 8 | v->reg[3]);
	uint16_t const pitch = (uint16_t) (sampleByte(entry) << 8 | sampleByte(entry + 1));
	uint32_t const about = (uint32_t) (sampleByte(entry + 4) << 8 | sampleByte(entry + 5));
	if (!pitch) {
		return;                              // (as when a program asks for silence)
	}
	uint8_t is[9];
	for (unsigned i = 0; i < sizeof(is); i++) {
		is[i] = sampleByte(about + i);
	}
	uint32_t const most = (uint32_t) (is[0] & 0xF0) << 16;
	v->start = (uint32_t) (is[0] << 16 | is[1] << 8 | is[2]);
	v->loop = most | (uint32_t) (is[3] << 12 | is[4] << 4 | is[5] >> 4);
	v->end = most | (uint32_t) ((is[5] & 15) << 16 | is[6] << 8 | is[7]);
	v->pitch = pitch, v->part = 0, v->at = v->start;
	v->signal = 0, v->step = 0;
	v->kind = is[8] & 8 ? PLAYS | PACKED : PLAYS;
	arrive(v);
}

static void waveWrite(unsigned reg, uint8_t data) {
	struct Qs1000Voice* const v = &chip->voice[chip->reg[CHANNEL] % QS1000_VOICES];
	soundTo(chip->cpu.clock * ARC_8051_DIVIDER + chip->odd);
	if (reg == KEY && !data) {
		memcpy(v->reg, chip->reg, sizeof(v->reg));
		start(v);
	} else if (reg == KEY) {
		// (2 lets the key go)
	} else if (reg < CHANNEL && chip->reg[SELECT] == 3) {
		v->reg[reg] = data;
	} else {
		chip->reg[reg] = data;
	}
}

// --- What the 8052 sees ---

static uint8_t outsideRead(uint16_t address) {
	if (address < sizeof(chip->ram)) {
		return chip->ram[address];
	}
	uint32_t const at = chip->bank * with->bank + address;
	return with->bank && at < with->programSize ? with->program[at] : 0;
}

static void outsideWrite(uint16_t address, uint8_t data) {
	if (address < sizeof(chip->ram)) {
		chip->ram[address] = data;
	} else if (address - WAVE < WAVE_REGS && address >= WAVE) {
		waveWrite(address - WAVE, data);
	}
}

static uint8_t in(unsigned port) {
	return port == 1 ? with->command() : 0xFF;
}

static void out(unsigned port, uint8_t data) {
	if (port == 3) {
		chip->bank = data & 7;
		if (!(data & 0x20) && with->taken) {
			with->taken();
		}
	}
}

// --- For the board ---

void qs1000Power(struct Qs1000* q) {
	memset(q, 0, sizeof(*q));
	arc8051Reset(&q->cpu);
}

void qs1000Run(struct Qs1000* q, const struct Qs1000Wiring* w, int64_t clocks, struct ArcStream* out8) {
	struct Arc8051Bus const bus = { .rom = w->program, .mask = 0x7FFF, .read = outsideRead, .write = outsideWrite, .in = in, .out = out, .more = true, .steady = true };
	chip = q, with = w, to = out8;
	arc8051Run(&q->cpu, &bus, (clocks - q->odd) / ARC_8051_DIVIDER);
	soundTo(clocks);
}

void qs1000Ask(struct Qs1000* q, bool on) {
	q->cpu.int1 = on;
}

void qs1000Receive(struct Qs1000* q, uint8_t data) {
	arc8051Receive(&q->cpu, data);
}

void qs1000Frame(struct Qs1000* q, int64_t clocks) {
	int64_t const cycles = (clocks - q->odd + ARC_8051_DIVIDER - 1) / ARC_8051_DIVIDER;
	q->odd = (uint8_t) (q->odd + cycles * ARC_8051_DIVIDER - clocks);
	q->cpu.clock -= cycles;
	q->made -= clocks;
}

void qs1000Loaded(struct Qs1000* q) {
	arc8051Loaded(&q->cpu);
	q->bank &= 7, q->odd %= ARC_8051_DIVIDER;
	q->made = q->made < -QS1000_CLOCKS || q->made > QS1000_CLOCKS ? 0 : q->made;
	for (unsigned i = 0; i < QS1000_VOICES; i++) {
		struct Qs1000Voice* const v = &q->voice[i];
		v->kind &= v->pitch && v->at < v->end ? PLAYS | PACKED : 0;
		v->part %= WHOLE;
		v->step = v->step < STEPS ? v->step : STEPS - 1;
		v->at &= PLACES, v->start = v->start < v->at ? v->start : v->at;
	}
}
