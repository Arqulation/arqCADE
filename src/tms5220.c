/* Copyright (c) Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Couriersud, Raphael Nabet, Michael Zapf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/tms5220.cpp (BSD-3-Clause). */

#include "tms5220.h"

#include <string.h>

enum { NO_COMMAND = 0xFF, SERVICE = 16, HALF = TMS5220_BYTES / 2, NEITHER = TMS5220_WS | TMS5220_RS };
#define NEVER (INT64_MAX / 2)

static struct Tms5220* self;
static const struct Tms5220Wiring* wiring;

static bool talks(const struct Tms5220* t) {
	return t->voice.asked || t->voice.sounds;
}

static uint8_t status(struct Tms5220* t, bool taken) {
	if (t->hasByte) {
		t->hasByte = 0;
		return t->byte;
	}
	t->irq = taken ? 0 : t->irq;
	return (uint8_t) (talks(t) << 7 | t->low << 6 | t->empty << 5);
}

static void order(struct Tms5220* t, uint8_t data);

static void look(struct Tms5220* t) {            // how much there is to say, whether it still speaks, and what comes of that
	bool const low = t->count <= HALF, empty = t->count == 0;
	t->irq |= (low && !t->low) || (empty && !t->empty);
	t->low = low, t->empty = empty;
	if (empty && t->outside) {
		t->voice.talks = t->voice.asked = 0;
	}
	if (t->talked && !talks(t)) {
		t->irq = 1, t->outside = 0, t->talked = 0;
		if (t->command != NO_COMMAND) {
			order(t, t->command);
			if (t->latched) {
				t->serves = t->at + SERVICE;
			} else {
				t->ready = 1;
			}
		}
	}
	t->talked = talks(t);
	if (t->strobes == TMS5220_WS && !t->hasByte) {
		t->status = status(t, false);
	}
}

static unsigned bits(unsigned count) {
	unsigned value = 0;
	while (count--) {
		if (!self->outside) {
			value = value << 1 | (wiring->bit ? wiring->bit() & 1 : 1);
			continue;
		}
		value = value << 1 | (self->bytes[self->first] >> self->taken & 1);
		if (++self->taken == 8) {
			self->taken = 0, self->bytes[self->first] = 0;
			self->first = (self->first + 1) % TMS5220_BYTES;
			self->count -= self->count > 0;
			look(self);
		}
	}
	return value;
}

static bool dry(void) {                          // the rest of a frame stays as it was
	return self->outside && self->empty;
}

static void next(struct TiVoice* v) {
	v->turn = (self->rate & 3) * 2;
	if (self->rate & 4) {
		v->turn = (uint8_t) (bits(2) * 2);
	}
	if (dry()) {
		v->clear = v->clearLast = 0;
		return;
	}
	tiVoiceFrame(v, wiring->kind, bits, dry);
}

static void speak(struct Tms5220* t, bool outside) {
	t->outside = outside;
	if (outside) {
		memset(t->bytes, 0, sizeof(t->bytes));
		t->first = t->count = t->taken = 0, t->hasByte = 0;
	} else {
		tiVoiceSpeak(&t->voice, false);
	}
}

static void order(struct Tms5220* t, uint8_t data) {
	t->command = data;
	switch (data >> 4 & 7) {
	case 1:                                      // a byte out of the ROM
		if (talks(t)) {
			break;                               // (it waits)
		}
		self = t;
		t->byte = (uint8_t) bits(8), t->hasByte = 1;
		t->command = NO_COMMAND;
		break;
	case 3: case 4:                              // where in the ROM
		if (talks(t)) {
			break;
		}
		if (wiring->address && data >> 4 & 4) {
			wiring->address(data & 15);
		}
		t->hasByte &= data >> 4 & 4 ? 1 : 0;
		t->command = NO_COMMAND;
		break;
	case 5: case 6:
		speak(t, data >> 5 & 1);
		t->command = NO_COMMAND;
		break;
	case 7: {
		int64_t const at = t->at, serves = t->serves;
		uint8_t const part = t->part, strobes = t->strobes, strobed = t->strobed, written = t->written, ready = t->ready;
		tms5220Power(t);
		t->at = at, t->serves = serves, t->part = part, t->strobes = strobes, t->strobed = strobed, t->written = written, t->ready = ready;
		break;
	}
	default:
		t->rate = wiring->isC ? data & 15 : 0;
		t->command = NO_COMMAND;
		break;
	}
	look(t);
}

static void take(struct Tms5220* t, uint8_t data) {
	if (!t->outside) {
		order(t, data);
	} else if (t->count < TMS5220_BYTES) {
		bool const low = t->low;
		t->bytes[(t->first + t->count++) % TMS5220_BYTES] = data;
		look(t);
		if (!t->voice.asked && low && !t->low) {
			tiVoiceSpeak(&t->voice, false);
		}
		t->latched = 0;
	}
	t->ready |= !t->latched;
}

static void serve(struct Tms5220* t) {           // what a strobe asked for
	t->serves = NEVER;
	if (t->strobes != TMS5220_RS) {
		t->status = t->strobes == TMS5220_WS ? status(t, true) : t->status;
		t->ready = 1;
	} else if (t->outside && t->count == TMS5220_BYTES) {
		t->serves = t->at + SERVICE;             // there is no room yet
	} else if (t->command == NO_COMMAND) {
		t->latched = 0;
		take(t, t->written);
	}
}

void tms5220To(struct Tms5220* t, const struct Tms5220Wiring* w, int64_t clock, struct ArcStream* s) {
	self = t, wiring = w;
	while (t->at < clock) {
		int64_t const until = t->serves < clock ? (t->serves > t->at ? t->serves : t->at) : clock;
		while (t->at + (TMS5220_CLOCKS - t->part) <= until) {
			t->at += TMS5220_CLOCKS - t->part, t->part = 0;
			bool const before = t->voice.sounds, stopped = t->voice.asked;
			int16_t const sample = tiVoiceSample(&t->voice, w->kind, next);
			if (before != t->voice.sounds || stopped != t->voice.asked) {
				look(t);
			}
			arcStreamAdd(s, sample, sample);
		}
		t->part = (uint8_t) (t->part + (until - t->at)), t->at = until;
		if (t->serves <= t->at) {
			serve(t);
		}
	}
}

void tms5220Strobes(struct Tms5220* t, uint8_t strobes) {
	strobes &= NEITHER;
	uint8_t const before = t->strobes, falls = before & ~strobes;
	t->strobed = 1;
	if (strobes == before) {
		return;
	}
	t->strobes = strobes;
	if (strobes == 0) {                          // both at once reset the C
		if (wiring && wiring->isC) {
			int64_t const at = t->at;
			uint8_t const part = t->part, written = t->written, ready = t->ready;
			tms5220Power(t);
			t->at = at, t->part = part, t->written = written, t->ready = ready, t->strobes = 0, t->strobed = 1;
		}
	} else if (strobes == NEITHER) {
		t->status = 0xFF;
	} else if (falls & (strobes == TMS5220_RS ? TMS5220_WS : TMS5220_RS)) {
		t->ready = 0, t->serves = t->at + SERVICE;
	}
}

void tms5220Write(struct Tms5220* t, const struct Tms5220Wiring* w, uint8_t data) {
	self = t, wiring = w;
	t->written = data, t->latched = 1;
	if (!t->strobed) {
		take(t, data);
	}
}

uint8_t tms5220Read(struct Tms5220* t) {
	return !t->strobed ? status(t, true) : t->strobes == TMS5220_WS ? t->status : 0xFF;
}

bool tms5220Ready(const struct Tms5220* t) {
	return t->ready && (t->strobed || t->count < TMS5220_BYTES || !t->outside);
}

int64_t tms5220Next(const struct Tms5220* t) {
	int64_t const sample = t->at + TMS5220_CLOCKS - t->part;
	return t->serves < sample || !talks(t) ? t->serves : sample;
}

void tms5220Power(struct Tms5220* t) {
	memset(t, 0, sizeof(*t));
	tiVoicePower(&t->voice);
	t->serves = NEVER;
	t->low = t->empty = 1, t->ready = 1, t->strobes = NEITHER, t->status = 0xFF, t->command = NO_COMMAND;
}

void tms5220Frame(struct Tms5220* t, int64_t clocks) {
	t->at -= clocks;
	t->serves -= t->serves < NEVER ? clocks : 0;
}

void tms5220Loaded(struct Tms5220* t, const struct Tms5220Wiring* w) {
	tiVoiceLoaded(&t->voice, w->kind);
	t->at = 0;
	t->first %= TMS5220_BYTES, t->count = t->count > TMS5220_BYTES ? 0 : t->count, t->taken &= 7, t->part %= TMS5220_CLOCKS;
	t->strobes &= NEITHER, t->low &= 1, t->empty &= 1, t->rate &= 15;
}
