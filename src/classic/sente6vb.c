/* Copyright (c) Aaron Giles, smf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/sente6vb.cpp and devices/machine/6850acia.cpp (BSD-3-Clause). */

#include "sente6vb.h"
#include "../board.h"
#include "../cem3394.h"
#include "../pit8253.h"

#include <string.h>

enum { RESET = 3, BIT_TICKS = 80, HALF = BIT_TICKS / 2, CYCLE = 10, COUNT = 20, VOICES = 6 };
enum { READY = 1, EMPTY = 2, OVERRUN = 0x20, ASKS = 0x80 };                // a 6850's status
enum { HEARD = 1, GATE = 2, NOT_SET = 4, NEXT = 8, NOT_CLEAR = 0x10, NMI = 0x20 };  // the counters' register
#define NEVER INT64_MAX

// --- The serial line ---

static int64_t edgeAfter(int64_t now, int64_t phase) {                      // the first one later than now
	int64_t const at = now - phase;
	return phase + (at >= 0 ? at / BIT_TICKS + 1 : -(-at / BIT_TICKS) + (-at % BIT_TICKS == 0)) * BIT_TICKS;
}

static unsigned divides(const struct SenteSerial* s) {
	static const uint8_t by[4] = { 1, 16, 64, 0 };
	return by[s->control & 3];
}

void senteSerialPower(struct SenteSerial* s) {
	*s = (struct SenteSerial) { .sends = NEVER, .comes = { NEVER, NEVER }, .control = RESET };
}

bool senteSerialAsks(const struct SenteSerial* s) {
	return (s->control & RESET) != RESET && ((s->in && s->control & 0x80) || (s->sends == NEVER && (s->control & 0x60) == 0x20));
}

uint8_t senteSerialRead(struct SenteSerial* s, unsigned port) {
	if (!port) {
		bool const runs = (s->control & RESET) != RESET;
		return (uint8_t) ((s->in ? READY : 0) | (runs && s->sends == NEVER ? EMPTY : 0) | (s->lost ? OVERRUN : 0) | (senteSerialAsks(s) ? ASKS : 0));
	}
	s->lost = s->missed;
	s->in = s->missed ? s->in : 0;
	s->missed = 0;
	return s->got;
}

void senteSerialWrite(struct SenteSerial* s, enum SenteSide side, unsigned port, uint8_t data, int64_t now) {
	if (!port) {
		s->control = data;
		if ((data & RESET) == RESET) {
			s->sends = s->comes[0] = s->comes[1] = NEVER;
			s->in = s->missed = s->lost = 0, s->free = now;
		}
	} else if ((s->control & RESET) != RESET) {
		s->waits = data;
		if (s->sends == NEVER) {
			s->sends = edgeAfter(now > s->free - BIT_TICKS ? now : s->free - BIT_TICKS, side == SENTE_GAME ? HALF : 0);
		}
	}
}

int64_t senteSerialNext(const struct SenteSerial* s) {
	return s->sends < s->comes[0] ? s->sends : s->comes[0];
}

void senteSerialTo(struct SenteSerial* s, enum SenteSide side, struct SenteSerial* other, int64_t now) {
	static const uint8_t bits[8] = { 8, 8, 8, 8, 8, 8, 9, 9 }, stops[8] = { 2, 2, 1, 1, 2, 1, 1, 1 };
	if (s->comes[0] <= now) {
		s->missed = s->in;
		s->got = s->in ? s->got : s->coming[0];
		s->in = 1;
		s->comes[0] = s->comes[1], s->coming[0] = s->coming[1], s->comes[1] = NEVER;
	}
	if (s->sends <= now) {
		unsigned const by = divides(s), word = s->control >> 2 & 7;
		unsigned const slot = other->comes[0] != NEVER;
		if ((other->control & RESET) != RESET) {
			other->comes[slot] = s->sends + (side == SENTE_BOARD ? BIT_TICKS : 0) + (int64_t) ((by > 1 ? by / 2 - 1 : 0) + by * bits[word]) * BIT_TICKS;
			other->coming[slot] = s->waits;
		}
		s->free = s->sends + (int64_t) (by * (bits[word] + 1u + stops[word]) + 1) * BIT_TICKS;
		s->sends = NEVER;
	}
}

static void earlier(int64_t* at, int64_t by) {
	*at -= *at == NEVER ? 0 : by;
}

void senteSerialFrame(struct SenteSerial* s, int64_t ticks) {
	earlier(&s->sends, ticks);
	earlier(&s->comes[0], ticks);
	earlier(&s->comes[1], ticks);
	s->free = s->free > ticks ? s->free - ticks : 0;
}

static void timeLoaded(int64_t* at) {
	*at = *at == NEVER || (*at > -SENTE_HERTZ && *at < SENTE_HERTZ) ? *at : NEVER;
}

void senteSerialLoaded(struct SenteSerial* s) {
	timeLoaded(&s->sends);
	timeLoaded(&s->comes[0]);
	timeLoaded(&s->comes[1]);
	s->free = s->free < 0 || s->free > SENTE_HERTZ ? 0 : s->free;
}

// --- The board ---

struct SenteSerial senteLine;
uint8_t senteRam[0x4000];
static struct {
	struct ArcZ80 cpu;
	struct Cem3394s voices;
	struct Pit8253 pit;
	int64_t counted;          // until when the counters have run, and the voices
	int64_t played;
	int64_t pulse, every;     // of the clock that tunes the voices
	int64_t nmiAt;
	uint16_t value;
	uint8_t pin, chips, control, flip, nmi;
	uint8_t clock, opened;    // the first counter's clock as it is, and its gate since that last rose
	uint8_t unheard;          // the amplifier was switched off: it starts on, whatever the control register has
	uint8_t spare[6];
} sound;
static struct ArcZ80Bus bus;
static struct ArcStream stream;
static struct Cem3394Parts const parts = {
	.rate = (double) SENTE_HERTZ / SENTE_SAMPLE, .pitch = 1.3 / (5.0 * 301e3 * 0.002e-6), .cutoff = 4.3e-5 / 0.033e-6, .couple = 11e3 * 10e-6,
	.noiseRate = 17293, .noiseCouple = 69e3 * 2.2e-6,
};

static int64_t ticksNow(void) {
	return arcZ80Now() * CYCLE;
}

static void playTo(int64_t ticks) {
	for (; sound.played + SENTE_SAMPLE <= ticks; sound.played += SENTE_SAMPLE) {
		int32_t const level = (int32_t) (cem3394Next(&sound.voices) * (sound.unheard ? 0 : 0.5f * 32768));
		arcStreamAdd(&stream, level, level);
	}
}

static void countTo(int64_t ticks) {
	int64_t const clocks = ticks / COUNT - sound.counted / COUNT;
	if (clocks > 0) {
		pit8253Run(&sound.pit, 1, clocks);
		pit8253Run(&sound.pit, 2, clocks);
		sound.counted = ticks;
	}
	sound.cpu.irq = sound.pit.counter[2].out;
}

static void firstCounted(void) {                                            // (its output, turned round, lets the second count)
	pit8253Gate(&sound.pit, 1, !sound.pit.counter[0].out);
}

// The first counter's clock is the flip-flop's other output. It sees its gate where that rises, also one that opened since and was closed only for a while,
// and counts where it falls.
static void flip(bool to) {
	if (!to && !sound.clock) {
		if (sound.opened) {
			pit8253Gate(&sound.pit, 0, false);
		}
		pit8253Gate(&sound.pit, 0, sound.control & GATE || sound.opened);
		pit8253Gate(&sound.pit, 0, sound.control & GATE);
		sound.opened = 0;
		firstCounted();
	} else if (to && sound.clock) {
		pit8253Run(&sound.pit, 0, 1);
		firstCounted();
	}
	sound.flip = to, sound.clock = !to;
}

static void pulseSet(int64_t now) {                                         // by the highest voice that can be heard
	double most = 0;
	for (unsigned i = 0; i < VOICES; i++) {
		if (cem3394Volume(i) > 0.1) {
			double const hertz = cem3394Resonance(i) > 3 ? cem3394Cutoff(i) : cem3394Pitch(i);
			most = hertz > most ? hertz : most;
		}
	}
	sound.every = most > 0 ? (int64_t) (SENTE_HERTZ / most) + 1 : SENTE_HERTZ;
	sound.pulse = most > 0 ? now + sound.every : NEVER;
}

static void nmiSet(int64_t now) {                                           // the line follows the 6850's at the serial clock's next turn
	bool const differs = sound.control & NMI && sound.nmi != senteSerialAsks(&senteLine);
	sound.nmiAt = !differs ? NEVER : sound.nmiAt == NEVER ? edgeAfter(now, HALF) : sound.nmiAt;
}

static void controlWrite(uint8_t data) {
	int64_t const now = ticksNow();
	playTo(now);
	countTo(now);
	unsigned const differs = data ^ sound.control;
	sound.opened |= (differs & data & GATE) != 0;
	sound.unheard = differs & HEARD ? !(data & HEARD) : sound.unheard;
	sound.control = data;
	if (!(data & GATE)) {
		sound.pulse = NEVER;
	} else if (differs & GATE && sound.pulse == NEVER) {
		pulseSet(now);
	}
	if (!(data & NOT_CLEAR)) {
		flip(false);
	} else if (!(data & NOT_SET)) {
		flip(true);
	}
	sound.nmi = data & NMI ? sound.nmi : 0;
	nmiSet(now);
	arcZ80Stop();
}

static void chipsWrite(uint8_t data) {
	int64_t const now = ticksNow();
	unsigned const on = data & ~sound.chips;
	playTo(now);
	for (unsigned i = 0; i < VOICES; i++) {
		if (on >> i & 1) {
			cem3394Set(&sound.voices, i, sound.pin, sound.value * (8.0 / 4096) - 4);
		}
	}
	sound.chips = data;
	if (sound.pulse != NEVER) {
		pulseSet(now);
		arcZ80Stop();
	}
}

static uint8_t in(uint16_t address) {
	unsigned const at = address & 0xFF;
	if (at < 4) {
		countTo(ticksNow());
		return pit8253Read(&sound.pit, at);
	}
	return at >= 8 && at < 0x10 ? (uint8_t) ((sound.flip ? 0 : 1) | (sound.pit.counter[0].out ? 2 : 0)) : 0;
}

static void out(uint16_t address, uint8_t data) {
	switch (address & 0xFF) {
	case 0x00: case 0x01: case 0x02: case 0x03:
		countTo(ticksNow());
		pit8253Write(&sound.pit, address & 3, data);
		firstCounted();
		sound.cpu.irq = sound.pit.counter[2].out;
		arcZ80Stop();
		break;
	case 0x08: case 0x09: controlWrite(data); break;
	case 0x0A: case 0x0B:
		sound.value = (uint16_t) (address & 1 ? (sound.value & 0xFC0) | data >> 2 : (sound.value & 0x03F) | (data << 6 & 0xFC0));
		if ((sound.chips & 0x3F) != 0x3F) {                                 // those that are open follow
			uint8_t const open = sound.chips;
			chipsWrite(0x3F);
			chipsWrite(open);
		}
		break;
	case 0x0C: case 0x0D: sound.pin = data & 7; break;
	case 0x0E: case 0x0F: chipsWrite(data); break;
	}
}

static uint8_t readOther(uint16_t at) {
	if (at < 0xE000) {
		return 0;
	}
	uint8_t const data = senteSerialRead(&senteLine, at & 1);
	nmiSet(ticksNow());
	arcZ80Stop();
	return data;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x6000 && at < 0x8000) {
		senteSerialWrite(&senteLine, SENTE_BOARD, at & 1, data, ticksNow());
		nmiSet(ticksNow());
		arcZ80Stop();
	}
}

void senteTo(int64_t ticks, struct SenteSerial* game) {
	while (sound.cpu.clock * CYCLE < ticks) {
		int64_t const now = sound.cpu.clock * CYCLE;
		countTo(now);
		if (senteSerialNext(&senteLine) <= now) {
			senteSerialTo(&senteLine, SENTE_BOARD, game, now);
			nmiSet(now);
		}
		if (sound.nmiAt <= now) {
			sound.nmi = senteSerialAsks(&senteLine);
			sound.cpu.nmi |= sound.nmi;
			sound.nmiAt = NEVER;
		}
		if (sound.pulse <= now) {
			flip(sound.control & NEXT);
			sound.pulse += sound.every;
		}
		int64_t until = ticks;
		int64_t const line = senteSerialNext(&senteLine);
		uint32_t const count = pit8253Next(&sound.pit, 2);
		until = line < until ? line : until;
		until = sound.nmiAt < until ? sound.nmiAt : until;
		until = sound.pulse < until ? sound.pulse : until;
		if (count != UINT32_MAX) {
			int64_t const at = (sound.counted / COUNT + count) * COUNT;
			until = at < until ? at : until;
		}
		until = (until + CYCLE - 1) / CYCLE;
		arcZ80Run(&sound.cpu, &bus, until > sound.cpu.clock ? until : sound.cpu.clock + 1);
	}
}

void senteFrame(int64_t ticks, int32_t* sums, unsigned samples) {
	playTo(ticks);
	countTo(ticks);
	arcStreamMix(&stream, sums, samples);
	sound.played -= ticks, sound.counted -= ticks;
	earlier(&sound.pulse, ticks);
	earlier(&sound.nmiAt, ticks);
	arcZ80Frame(&sound.cpu, ticks / CYCLE);
	senteSerialFrame(&senteLine, ticks);
}

static void loaded(void) {
	arcZ80Loaded(&sound.cpu);
	arcStreamLoaded(&stream);
	pit8253Loaded(&sound.pit);
	cem3394Loaded(&sound.voices, &parts);
	senteSerialLoaded(&senteLine);
	timeLoaded(&sound.pulse);
	timeLoaded(&sound.nmiAt);
	sound.pin &= 7, sound.nmi &= 1, sound.flip &= 1, sound.clock &= 1, sound.opened &= 1, sound.unheard &= 1, sound.value &= 0xFFF;
	sound.every = sound.every > 0 && sound.every < SENTE_HERTZ ? sound.every : SENTE_HERTZ;
	sound.counted = sound.counted < 0 || sound.counted > SENTE_UNIT ? 0 : sound.counted;
	sound.played = sound.played < 0 || sound.played > SENTE_UNIT ? 0 : sound.played;
}

void senteLoad(const uint8_t* program) {
	memset(&bus, 0, sizeof(bus));
	bus.in = in, bus.out = out, bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, 0x1FFF, program, NULL);
	arcZ80Map(&bus, 0x2000, 0x5FFF, senteRam, senteRam);
	arcStatePart(&sound, sizeof(sound), loaded);
	arcStatePart(&senteLine, sizeof(senteLine), NULL);
	arcStatePart(senteRam, sizeof(senteRam), NULL);
	arcStreamPart(&stream);
}

void sentePower(double mixRate) {
	memset(&sound, 0, sizeof(sound));
	memset(senteRam, 0, sizeof(senteRam));
	arcZ80Power(&sound.cpu);
	sound.cpu.vector = 0xFF;
	cem3394Power(&sound.voices, &parts);
	pit8253Power(&sound.pit);
	senteSerialPower(&senteLine);
	arcStreamSet(&stream, parts.rate, mixRate, 1.0);
	sound.chips = 0x3F, sound.pulse = sound.nmiAt = NEVER;
	sound.every = SENTE_HERTZ;
}
