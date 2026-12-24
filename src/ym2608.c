/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * Its status and interrupts, drums and samples are after ymfm's model of it (ymfm_opn.cpp and ymfm_adpcm.cpp, BSD-3-Clause). */

#include "ym2608.h"

#include <string.h>

#define OPN_NAME(x) ym2608Opn##x
#define OPN_CHANNELS channels
static unsigned channels = 0x3F;  // the last three only where the program asks for them
#define OPN_DAC 0
#define OPN_OPNB 1
#include "opn.inc"

enum { BUSY = 192 };
enum { KEYS = 0, LEVEL = 1, DRUM = 8 };                                              // of the drums' registers
enum { TIMERS = 0x03, ENDED = 0x04, READY = 0x08, PLAYS = 0x20, FLAGS = 0x1F };      // its status

static int32_t within(int32_t x, int32_t low, int32_t high) {
	return x < low ? low : x > high ? high : x;
}

static unsigned each(const struct Ym2608* y) {
	return YM2608_FM / (y->divider + 1u);
}

void ym2608Power(struct Ym2608* y) {
	memset(y, 0, sizeof(*y));
	ym2608OpnPower(&y->fm);
	ssgPower(&y->psg, &y->ssg);
	deltaTPower(&y->samples);
	y->asks = 0x1F, y->hides = 0x1C;
}

// --- The drums ---

static const uint16_t bounds[7] = { 0x0000, 0x01C0, 0x0440, 0x1B80, 0x1D00, 0x1F80, 0x2000 };  // of the six in its ROM

static void drumStep(struct Ym2608* y, unsigned n, const uint8_t* rom) {
	static const uint16_t steps[49] = {
		16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253,
		279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
	};
	static const int8_t moves[8] = { -1, -1, -1, -1, 2, 5, 7, 9 };
	if (!y->drums[n].playing) {
		y->drums[n].level = 0;
		return;
	}
	if (!y->drums[n].nibble) {
		if (y->drums[n].place >= bounds[n + 1]) {
			y->drums[n].playing = 0, y->drums[n].level = 0;
			return;
		}
		y->drums[n].byte = rom ? rom[y->drums[n].place] : 0;
		y->drums[n].place++;
	}
	unsigned const data = y->drums[n].nibble ? y->drums[n].byte & 15 : y->drums[n].byte >> 4;
	y->drums[n].nibble ^= 1;
	int32_t const change = (int32_t) (2 * (data & 7) + 1) * steps[y->drums[n].step] / 8;
	y->drums[n].level = rom ? (y->drums[n].level + (data & 8 ? -change : change)) & 0xFFF : 0;  // 12 bits, which wrap
	y->drums[n].step = within(y->drums[n].step + moves[data & 7], 0, 48);
}

static void drumAdd(const struct Ym2608* y, unsigned n, int32_t out[2]) {
	uint8_t const own = y->drumRegister[DRUM + n];
	int const down = (~own & 0x1F) + (~y->drumRegister[LEVEL] & 0x3F);
	if (!y->drums[n].level || down >= 63) {
		return;
	}
	int32_t const value = (((int16_t) (y->drums[n].level << 4) * (15 - (down & 7))) >> (5 + (down >> 3))) & ~3;
	out[0] += own & 0x80 ? value : 0;
	out[1] += own & 0x40 ? value : 0;
}

static void drumWrite(struct Ym2608* y, unsigned n, uint8_t data) {
	y->drumRegister[n] = data;
	for (unsigned c = 0; c < 6 && n == KEYS; c++) {
		if (data >> c & 1) {
			memset(&y->drums[c], 0, sizeof(y->drums[c]));
			y->drums[c].playing = !(data & 0x80), y->drums[c].place = bounds[c];
		}
	}
}

// --- All of it ---

void ym2608To(struct Ym2608* y, const struct Ym2608Rom* rom, int64_t clock, struct ArcStream* fm, struct ArcStream* psg) {
	if (y->streamed != y->divider) {
		fm->step = fm->step / (y->streamed + 1u) * (y->divider + 1u);
		y->streamed = y->divider;
	}
	channels = y->asks & 0x80 ? 0x3F : 0x07;
	for (unsigned const sample = each(y); y->fmAt + sample <= clock; y->fmAt += sample) {
		int32_t out[2];
		ym2608OpnClockWide(&y->fm, out);
		if (!y->fm.envelope.divider) {  // with the FM's envelopes, every third sample; and the last two only with every other of them
			for (unsigned n = 0; n < (y->fm.envelope.clock & 1 ? 4u : 6u); n++) {
				drumStep(y, n, rom->drums);
			}
		}
		deltaTStep(&y->samples, &rom->samples);
		for (unsigned n = 0; n < 6; n++) {
			drumAdd(y, n, out);
		}
		int32_t const loud = deltaTLevel(&y->samples) >> 1;
		out[0] += y->samples.registers[1] & 0x80 ? loud : 0, out[1] += y->samples.registers[1] & 0x40 ? loud : 0;
		arcStreamAdd(fm, within(out[0], -32768, 32767), within(out[1], -32768, 32767));
	}
	ssgTo(&y->psg, &y->ssg, clock, 32u >> y->divider, NULL, psg);
}

static uint8_t flags(const struct Ym2608* y) {
	unsigned const s = y->samples.status, timers = ym2608OpnReadStatus(&y->fm) & TIMERS;
	unsigned const all = timers | (s & DELTAT_ENDED ? ENDED : 0) | (s & DELTAT_READY ? READY : 0) | (s & DELTAT_PLAYS ? PLAYS : 0);
	return (uint8_t) (all & ~(y->hides & (unsigned) FLAGS));
}

void ym2608Write(struct Ym2608* y, const struct Ym2608Rom* rom, unsigned port, uint8_t data, int64_t now) {
	if (!(port & 1)) {
		y->address = (uint16_t) ((port & 2) << 7 | data);
		if (y->address == 0x2D || y->address == 0x2F || (y->address == 0x2E && !y->divider)) {
			y->divider = (uint8_t) (data - 0x2D);
		}
		return;
	}
	if ((port & 2) << 7 != (y->address & 0x100)) {
		return;  // the address was given to the other pair
	}
	unsigned const n = y->address;
	if (n < 0x10) {
		ssgWrite(&y->psg, (uint8_t) n, data);
	} else if (n < 0x20) {
		drumWrite(y, n & 15, data);
	} else if (n == 0x29) {
		y->asks = data;
	} else if (n >= 0x100 && n < 0x110) {
		deltaTWrite(&y->samples, &rom->samples, n & 15, data);
	} else if (n == 0x110 && data & 0x80) {
		y->fm.timerA.line = 0, y->fm.timerB.line = 0;
		y->samples.status &= (uint8_t) ~(DELTAT_ENDED | DELTAT_PLAYS);
	} else if (n == 0x110) {
		y->hides = data;
	} else {
		ym2608OpnWriteAddress(&y->fm, (uint16_t) n);
		ym2608OpnWriteData(&y->fm, data);
	}
	y->busy = now + BUSY / (y->divider + 1);
}

uint8_t ym2608Read(struct Ym2608* y, const struct Ym2608Rom* rom, unsigned port, int64_t now) {
	uint8_t const busy = now < y->busy ? 0x80 : 0;
	switch (port & 3) {
	case 0: return (uint8_t) ((ym2608OpnReadStatus(&y->fm) & TIMERS) | busy);
	case 1: return y->address < 0x10 ? ssgRead(&y->psg, (uint8_t) y->address) : y->address == 0xFF;
	case 2: return flags(y) | busy;
	default: return (y->address & 0xFF) < 0x10 ? deltaTRead(&y->samples, &rom->samples, y->address & 15) : 0;
	}
}

bool ym2608Irq(const struct Ym2608* y) {
	return flags(y) & y->asks & FLAGS;
}

int64_t ym2608Next(const struct Ym2608* y) {
	int64_t samples = INT64_MAX;
	if (y->fm.timerA.enable && y->fm.timerA.irq && !y->fm.timerA.line) {
		samples = y->fm.timerA.enable == y->fm.timerA.enableLatch ? 0x400 - (y->fm.timerA.counter & 0x3FF) : 1;
	}
	if (y->fm.timerB.enable && y->fm.timerB.irq && !y->fm.timerB.line) {
		int64_t const b = y->fm.timerB.enable == y->fm.timerB.enableLatch ? (0x100 - y->fm.timerB.counter) * 16 - (y->fm.timerB.divider & 15) : 1;
		samples = b < samples ? b : samples;
	}
	if (y->samples.registers[0] & 0x80 && y->asks & ~y->hides & (ENDED | READY)) {
		samples = 1;                     // (its samples can end at any time)
	}
	return samples == INT64_MAX ? INT64_MAX : y->fmAt + samples * each(y);
}

void ym2608Frame(struct Ym2608* y, int64_t cycles) {
	y->fmAt -= cycles, y->ssg.at -= cycles;
	y->busy = y->busy > cycles ? y->busy - cycles : 0;
}

void ym2608Loaded(struct Ym2608* y) {
	ym2608OpnLoaded(&y->fm);
	ssgLoaded(&y->psg, &y->ssg);
	deltaTLoaded(&y->samples);
	y->fmAt = y->fmAt < -200000 || y->fmAt > 200000 ? 0 : y->fmAt;
	for (unsigned n = 0; n < 6; n++) {
		y->drums[n].nibble &= 1, y->drums[n].level &= 0xFFF, y->drums[n].step = within(y->drums[n].step, 0, 48);
		y->drums[n].place = y->drums[n].place < YM2608_DRUMS ? y->drums[n].place : YM2608_DRUMS;
	}
	y->divider = y->divider < 3 ? y->divider : 0, y->streamed = y->streamed < 3 ? y->streamed : 0;
	y->address &= 0x1FF;
}
