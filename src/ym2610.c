/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * The ADPCM channels follow ymfm's model of them (Aaron Giles, BSD-3-Clause) as Geolith's C port has it (Rupert Carmichael,
 * BSD-3-Clause), from arqNEO. */

#include "ym2610.h"

#include <string.h>

#define OPN_NAME(x) ym2610Opn##x
#define OPN_CHANNELS channels
static unsigned channels = 0x36;  // channels 2, 3, 5 and 6 of the family's six, or all in a YM2610B; a YM2608's first three, until it is told to use all
#define OPN_DAC 0
#define OPN_OPNB 1
#include "opn.inc"

enum { PSG_STEP = 32, BUSY = 192 };
enum { A_KEYS = 0x00, A_LEVEL = 0x01, A_CHANNEL = 0x08, A_START = 0x10, A_END = 0x20 };           // each start and end is 8 low bytes, then 8 high
enum { B_CONTROL = 0, B_SIDES = 1, B_START = 2, B_END = 4, B_PITCH = 9, B_LEVEL = 11, B_LIMIT = 12 };

static int32_t within(int32_t x, int32_t low, int32_t high) {
	return x < low ? low : x > high ? high : x;
}

static void bPower(struct Ym2610* y) {
	memset(&y->b, 0, sizeof(y->b));
	y->b.step = 127;
}

void ym2610Power(struct Ym2610* y, bool six) {
	channels = six ? 0x3F : 0x36;
	memset(y, 0, sizeof(*y));
	ym2610OpnPower(&y->fm);
	ssgPower(&y->psg, &y->ssg);
	memset(y->aRegister + A_CHANNEL, 0xDF, 6);
	y->bRegister[B_LIMIT] = y->bRegister[B_LIMIT + 1] = 0xFF;
	bPower(y);
	y->endMask = 0xBF;
}

static unsigned drumChannels(const struct Ym2610* y) {
	return y->asks & 0x80 ? 0x3F : 7;
}

void ym2608Power(struct Ym2610* y) {
	enum { FLAGS = 0x1F, OTHERS = 0x1C };       // all may ask, but only the timers' show
	ym2610Power(y, true);
	y->drums = 1, y->asks = FLAGS, y->masked = OTHERS;
	channels = drumChannels(y);
}

// --- The six channels at one pitch ---

static const uint16_t drums[7] = { 0x0000, 0x01C0, 0x0440, 0x1B80, 0x1D00, 0x1F80, 0x2000 };  // where a YM2608's begin

static void aKey(struct Ym2610* y, unsigned c, bool on) {
	memset(&y->a[c], 0, sizeof(y->a[c]));
	y->a[c].playing = on;
	y->a[c].place = y->drums ? drums[c] : (uint32_t) (y->aRegister[A_START + c] | y->aRegister[A_START + 8 + c] << 8) << 8;
}

static void aStep(struct Ym2610* y, unsigned c, const struct Ym2610Rom* rom) {
	static const uint16_t steps[49] = {
		16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253,
		279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
	};
	static const int8_t moves[8] = { -1, -1, -1, -1, 2, 5, 7, 9 };
	if (!y->a[c].playing) {
		y->a[c].level = 0;
		return;
	}
	if (!y->a[c].nibble) {
		// The end is the last 256 bytes that play; only its low 20 bits are compared.
		uint32_t const end = y->drums ? drums[c + 1] : (uint32_t) ((y->aRegister[A_END + c] | y->aRegister[A_END + 8 + c] << 8) + 1) << 8;
		if (!((y->a[c].place ^ end) & 0xFFFFF)) {
			y->a[c].playing = 0, y->a[c].level = 0;
			y->ends |= (uint8_t) (1 << c);
			return;
		}
		y->a[c].byte = y->a[c].place < rom->aSize ? rom->a[y->a[c].place] : 0;
		y->a[c].place = (y->a[c].place + 1) & 0xFFFFFF;
	}
	unsigned const data = y->a[c].nibble ? y->a[c].byte & 15 : y->a[c].byte >> 4;
	y->a[c].nibble ^= 1;
	int32_t const change = (int32_t) (2 * (data & 7) + 1) * steps[y->a[c].step] / 8;
	y->a[c].level = (y->a[c].level + (data & 8 ? -change : change)) & 0xFFF;  // 12 bits, which wrap
	y->a[c].step = within(y->a[c].step + moves[data & 7], 0, 48);
}

static void aAdd(const struct Ym2610* y, unsigned c, int32_t out[2]) {
	uint8_t const own = y->aRegister[A_CHANNEL + c];
	int const down = (~own & 0x1F) + (~y->aRegister[A_LEVEL] & 0x3F);
	if (!y->a[c].level || down >= 63) {
		return;
	}
	int32_t const value = (((int16_t) (y->a[c].level << 4) * (15 - (down & 7))) >> (5 + (down >> 3))) & ~3;
	out[0] += own & 0x80 ? value : 0;
	out[1] += own & 0x40 ? value : 0;
}

// --- The channel of any pitch ---

static uint32_t bPlace(const struct Ym2610* y, unsigned n) {
	return (uint32_t) (y->bRegister[n] | y->bRegister[n + 1] << 8) << (y->drums ? 5 : 8);
}
static uint32_t bLast(const struct Ym2610* y, unsigned n) {  // the last byte there
	return bPlace(y, n) + (y->drums ? 0x1F : 0xFF);
}

static void bStart(struct Ym2610* y) {
	bPower(y);
	y->b.playing = 1;
	y->b.place = bPlace(y, B_START);
}

static void bStep(struct Ym2610* y, const struct Ym2610Rom* rom) {
	if (!(y->bRegister[B_CONTROL] & 0x80) || !y->b.playing) {
		y->b.playing = 0;
		return;
	}
	uint32_t const position = y->b.position + (uint32_t) (y->bRegister[B_PITCH] | y->bRegister[B_PITCH + 1] << 8);
	y->b.position = (uint16_t) position;
	if (position < 0x10000) {
		return;
	}
	if (!y->b.nibble) {
		y->b.byte = y->b.place < rom->bSize ? rom->b[y->b.place] : 0;
	}
	unsigned const data = y->b.nibble ? y->b.byte & 15 : y->b.byte >> 4;
	y->b.nibble ^= 1;
	if (!y->b.nibble) {
		if (y->b.place == bLast(y, B_END)) {
			if (y->bRegister[B_CONTROL] & 0x10) {  // again from the start
				bStart(y);
			} else {
				y->b.level = y->b.before = 0;
				y->b.playing = 0, y->b.ended = 1;
				return;
			}
		} else {
			y->b.place = y->b.place == bLast(y, B_LIMIT) ? 0 : (y->b.place + 1) & 0xFFFFFF;
		}
	}
	static const uint8_t scales[8] = { 57, 57, 57, 57, 77, 102, 128, 153 };
	int32_t const change = (int32_t) (2 * (data & 7) + 1) * y->b.step / 8;
	y->b.before = y->b.level;
	y->b.level = within(y->b.level + (data & 8 ? -change : change), -32768, 32767);
	y->b.step = within(y->b.step * scales[data & 7] / 64, 127, 24576);
}

static void bAdd(const struct Ym2610* y, int32_t out[2]) {
	if (!(y->b.before | y->b.level)) {
		return;
	}
	// Between its last two values, by how far it is to the next
	int32_t const level = (int32_t) (((int64_t) y->b.before * (0x10000 - y->b.position) + (int64_t) y->b.level * y->b.position) >> 16);
	int32_t const value = (level * y->bRegister[B_LEVEL]) >> 9;
	out[0] += y->bRegister[B_SIDES] & 0x80 ? value : 0;
	out[1] += y->bRegister[B_SIDES] & 0x40 ? value : 0;
}

// --- All of it ---

void ym2610To(struct Ym2610* y, const struct Ym2610Rom* rom, int64_t clock, struct ArcStream* fm, struct ArcStream* psg) {
	for (; y->fmAt + YM2610_FM <= clock; y->fmAt += YM2610_FM) {
		int32_t out[2];
		ym2610OpnClockWide(&y->fm, out);
		if (!y->fm.envelope.divider) {  // with the FM's envelopes, every third sample
			for (unsigned c = 0; c < 6; c++) {
				aStep(y, c, rom);
			}
		}
		bStep(y, rom);
		// Bit 6 is whether the last channel is at its end, which doesn't show; bit 7 that it changed.
		uint8_t const ended = y->b.ended ? 0x40 : 0;
		if ((ended ^ y->ends) & 0x40) {
			y->ends = (uint8_t) ((y->ends & 0x3F) | ended | ended << 1);
		}
		for (unsigned c = 0; c < 6; c++) {
			aAdd(y, c, out);
		}
		bAdd(y, out);
		arcStreamAdd(fm, within(out[0], -32768, 32767), within(out[1], -32768, 32767));  // (its DAC, a YM3016, takes 16 bits)
	}
	ssgTo(&y->psg, &y->ssg, clock, PSG_STEP, NULL, psg);
}

static void bWrite(struct Ym2610* y, unsigned n, uint8_t data) {
	y->bRegister[n] = data;
	if (n == B_CONTROL) {
		if (data & 0x80) {
			bStart(y);
		} else {
			y->b.ended = 0;
		}
		if (data & 1) {
			bPower(y);
		}
	}
}

static void aWrite(struct Ym2610* y, unsigned n, uint8_t data) {
	y->aRegister[n] = data;
	for (unsigned c = 0; c < 6 && n == A_KEYS; c++) {
		if (data >> c & 1) {
			aKey(y, c, !(data & 0x80));
		}
	}
}

static bool addressed(struct Ym2610* y, unsigned port, uint8_t data) {  // whether this byte is for a register
	if (!(port & 1)) {
		y->address = (uint16_t) ((port & 2) << 7 | data);
	}
	return port & 1 && (port & 2) << 7 == (y->address & 0x100);  // (else the address was given to the other pair)
}

void ym2608Write(struct Ym2610* y, unsigned port, uint8_t data, int64_t now) {
	enum { ASKS = 0x29, FLAGS = 0x110 };
	if (!addressed(y, port, data)) {
		return;
	}
	unsigned const n = y->address;
	if (n < 0x0E) {
		ssgWrite(&y->psg, (uint8_t) n, data);
	} else if (n >= 0x10 && n < 0x20) {
		aWrite(y, n & 15, data);
	} else if (n == ASKS) {
		y->asks = data;
		channels = drumChannels(y);
	} else if (n >= 0x100 && n < 0x110) {
		bWrite(y, n & 15, data);
	} else if (n == FLAGS) {
		if (data & 0x80) {
			y->fm.timerA.line = y->fm.timerB.line = 0;
		} else {
			y->masked = data;
		}
	} else if (n >= 0x20) {
		ym2610OpnWriteAddress(&y->fm, (uint16_t) n);
		ym2610OpnWriteData(&y->fm, data);
	}
	y->busy = now + BUSY;
}

uint8_t ym2608Read(struct Ym2610* y, unsigned port, int64_t now) {
	enum { ENDED = 4, PLAYING = 0x20, NUMBER = 1 };
	uint8_t const busy = now < y->busy ? 0x80 : 0, timers = ym2610OpnReadStatus(&y->fm) & 3;
	switch (port & 3) {
	case 0: return timers | busy;
	case 1: return y->address < 0x0E ? ssgRead(&y->psg, (uint8_t) y->address) : y->address < 0x10 ? 0xFF : y->address == 0xFF ? NUMBER : 0;
	case 2: return (uint8_t) (((timers | (y->b.ended ? ENDED : 0) | (y->b.playing ? PLAYING : 0)) & ~(y->masked & 0x1F)) | busy);
	default: return 0;
	}
}

void ym2610Write(struct Ym2610* y, unsigned port, uint8_t data, int64_t now) {
	if (!addressed(y, port, data)) {
		return;
	}
	unsigned const n = y->address;
	if (n < 0x10) {
		if (n < 0x0E) {  // (it hasn't the two ports)
			ssgWrite(&y->psg, (uint8_t) n, data);
		}
	} else if (n < 0x1C) {
		bWrite(y, n & 15, data);
	} else if (n == 0x1C) {
		y->endMask = (uint8_t) (~data & 0xBF);
		y->ends &= (uint8_t) ~(data & 0xBF);
		y->b.ended = data & 0x80 ? 0 : y->b.ended;
	} else if (n >= 0x100 && n < 0x130) {
		aWrite(y, n & 0x3F, data);
	} else if (n >= 0x20) {
		ym2610OpnWriteAddress(&y->fm, (uint16_t) n);
		ym2610OpnWriteData(&y->fm, data);
	}
	y->busy = now + BUSY;
}

uint8_t ym2610Read(struct Ym2610* y, unsigned port, int64_t now) {
	switch (port & 3) {
	case 0:
		return (uint8_t) ((ym2610OpnReadStatus(&y->fm) & 3) | (now < y->busy ? 0x80 : 0));
	case 1:
		return y->address < 0x0E ? ssgRead(&y->psg, (uint8_t) y->address) : y->address < 0x10 ? 0xFF : y->address == 0xFF;
	case 2:
		return y->ends & y->endMask;
	default:
		return 0;
	}
}

bool ym2610Irq(const struct Ym2610* y) {
	return ym2610OpnReadStatus(&y->fm) & 3 & (y->drums ? y->asks & ~y->masked : 3);
}

int64_t ym2610Next(const struct Ym2610* y) {
	int64_t samples = INT64_MAX;
	if (y->fm.timerA.enable && y->fm.timerA.irq && !y->fm.timerA.line) {
		samples = y->fm.timerA.enable == y->fm.timerA.enableLatch ? 0x400 - (y->fm.timerA.counter & 0x3FF) : 1;
	}
	if (y->fm.timerB.enable && y->fm.timerB.irq && !y->fm.timerB.line) {
		int64_t const b = y->fm.timerB.enable == y->fm.timerB.enableLatch ? (0x100 - y->fm.timerB.counter) * 16 - (y->fm.timerB.divider & 15) : 1;
		samples = b < samples ? b : samples;
	}
	return samples == INT64_MAX ? INT64_MAX : y->fmAt + samples * YM2610_FM;
}

void ym2610Frame(struct Ym2610* y, int64_t cycles) {
	y->fmAt -= cycles, y->ssg.at -= cycles;
	y->busy = y->busy > cycles ? y->busy - cycles : 0;
}

void ym2610Loaded(struct Ym2610* y) {
	ym2610OpnLoaded(&y->fm);
	ssgLoaded(&y->psg, &y->ssg);
	y->fmAt = y->fmAt < -200000 || y->fmAt > 200000 ? 0 : y->fmAt;
	for (unsigned c = 0; c < 6; c++) {
		y->a[c].nibble &= 1, y->a[c].level &= 0xFFF, y->a[c].place &= 0xFFFFFF;
		y->a[c].step = within(y->a[c].step, 0, 48);
	}
	y->b.nibble &= 1, y->b.place &= 0xFFFFFF;
	y->b.level = within(y->b.level, -32768, 32767), y->b.before = within(y->b.before, -32768, 32767);
	y->b.step = within(y->b.step, 127, 24576);
	y->address &= 0x1FF;
	channels = y->drums ? drumChannels(y) : channels;
}
