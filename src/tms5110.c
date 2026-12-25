/* Copyright (c) Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Couriersud, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/tms5110.cpp and devices/machine/tms6100.cpp (BSD-3-Clause). */

#include "tms5110.h"

#include <string.h>

enum { IN, TALK_NEXT, TALK, READ_NEXT, READ };                      // CTL's lines go out for one strobe after some of the orders
enum { RESET, ADDRESS, OUTPUT, SPEAK_SLOWLY, READ_BIT, SPEAK, BRANCH, TEST_TALK };  // the orders: CTL without its lowest line
enum { NOTHING, A_BIT, AN_ADDRESS, A_BRANCH };                      // what the ROM was told

static const struct Tms5110Wiring* wired;                           // while a frame is read

static unsigned bitsOut(unsigned count) {
	unsigned bits = 0;
	while (count--) {
		bits = bits << 1 | (wired->bit() & 1);
	}
	return bits;
}

static void frame(struct TiVoice* v) {
	tiVoiceFrame(v, wired->kind, bitsOut, NULL);
}

void tms5110To(struct Tms5110* t, const struct Tms5110Wiring* w, int64_t sample, struct ArcStream* s) {
	wired = w;
	for (; t->at < sample; t->at++) {
		int32_t const out = tiVoiceSample(&t->voice, w->kind, frame);
		arcStreamAdd(s, out, out);
	}
}

static void lateBit(struct Tms5110* t, const struct Tms5110Wiring* w) {
	if (t->late) {
		w->bit(), t->late = 0;
	}
}

static void order(struct Tms5110* t, const struct Tms5110Wiring* w) {
	switch (t->lines >> 1) {
	case RESET:
		lateBit(t, w);
		tiVoicePower(&t->voice);
		t->lines = t->strobe = t->way = t->addressed = t->late = t->read = 0;
		break;
	case ADDRESS: t->addressed = 1; break;
	case OUTPUT: t->way = READ_NEXT; break;
	case TEST_TALK: t->way = TALK_NEXT; break;
	case SPEAK: case SPEAK_SLOWLY:
		lateBit(t, w);
		tiVoiceSpeak(&t->voice, t->lines >> 1 == SPEAK_SLOWLY);
		break;
	case READ_BIT:
		if (t->late) {
			lateBit(t, w);
		} else {
			t->read = (uint8_t) (t->read >> 1 | (w->bit() & 1) << 3);
		}
		break;
	case BRANCH:
		if (w->branch) {
			w->branch();
		}
		t->late = 0;
		break;
	}
}

void tms5110Write(struct Tms5110* t, const struct Tms5110Wiring* w, uint8_t lines, uint8_t strobe) {
	bool const fell = t->strobe && !(strobe & 1);
	t->lines = lines & 15, t->strobe = strobe & 1;
	if (!fell) {
		return;
	}
	if (t->way != IN) {
		t->way = t->way == TALK_NEXT ? TALK : t->way == READ_NEXT ? READ : IN;
	} else if (t->addressed) {
		t->addressed = 0, t->late = 1;
		if (w->address) {
			w->address(t->lines);
		}
	} else {
		order(t, w);
	}
}

bool tms5110Busy(const struct Tms5110* t) {
	return tiVoiceBusy(&t->voice);
}

uint8_t tms5110Read(const struct Tms5110* t) {
	return t->way == TALK ? tms5110Busy(t) : t->way == READ ? t->read : t->lines;
}

void tms5110Power(struct Tms5110* t) {
	memset(t, 0, sizeof(*t));
	tiVoicePower(&t->voice);
}

void tms5110Frame(struct Tms5110* t, int64_t samples) {
	t->at -= samples;
}

void tms5110Loaded(struct Tms5110* t, const struct Tms5110Wiring* w) {
	tiVoiceLoaded(&t->voice, w->kind);
	t->at = 0;
	t->lines &= 15, t->strobe &= 1, t->way = t->way > READ ? IN : t->way, t->read &= 15;
}

// --- The ROM made for it ---

unsigned tms6100Bit(struct Tms6100* r, const uint8_t* rom, uint32_t size, bool turned) {
	uint8_t const before = r->last;
	r->last = A_BIT;
	if (before == AN_ADDRESS) {  // it only gets ready
		r->count = 0;
	} else {
		if (r->count == 0) {
			r->bits = rom[r->address & (size - 1)];
		}
		r->count++;
	}
	unsigned const place = (r->count - 1u) & 7, bit = before == AN_ADDRESS ? 0 : r->bits >> (turned ? 7 - place : place) & 1;
	if (r->count == 8) {
		r->count = 0, r->address++;
	}
	return bit;
}

void tms6100Address(struct Tms6100* r, uint8_t data) {
	if (r->last == A_BIT) {
		r->address = (r->address & ~UINT32_C(15)) | data, r->count = 0;
	} else if (r->last == AN_ADDRESS) {
		if (r->count < 4) {
			unsigned const place = 4 * (r->count + 1u);
			r->address = (r->address & ~(UINT32_C(15) << place)) | (uint32_t) data << place;
		}
		r->count = (r->count + 1) & 7;
	}
	r->last = AN_ADDRESS;
}

void tms6100Branch(struct Tms6100* r, const uint8_t* rom, uint32_t size) {
	if (r->last == AN_ADDRESS || (r->last == A_BIT && r->count == 0)) {
		uint32_t const to = rom[r->address & (size - 1)] | (uint32_t) rom[(r->address + 1) & (size - 1)] << 8;
		r->count = 0, r->address = ((r->address + 1) & ~UINT32_C(0x3FFF)) | (to & 0x3FFF);
	}
	r->last = A_BRANCH;
}

// --- An ordinary ROM, and a PROM that gives the orders ---

static uint16_t at(const struct TmsProm* p, const struct TmsPromWiring* w) {
	return w->prom[p->count & 31] | 0x200;
}

static void half(struct TmsProm* p, const struct TmsPromWiring* w) {
	p->count = p->runs && at(p, w) >> w->stop & 1 ? p->count | 16 : p->count & 15;
}

void tmsPromTo(struct TmsProm* p, const struct TmsPromWiring* w, int64_t clock, void (*order)(int64_t clock, uint8_t lines, uint8_t strobe)) {
	for (; p->at < clock; p->at++) {
		half(p, w);
		uint16_t const now = at(p, w);
		p->count = (uint8_t) (((p->count + 1) & 15) | (p->count & 16));
		if (now >> w->back & 1) {
			p->address = 0;
		}
		unsigned lines = 0;
		for (unsigned i = 0; i < 4; i++) {
			lines |= (now >> w->lines[i] & 1u) << i;
		}
		order(p->at, (uint8_t) lines, now >> w->strobe & 1);
	}
}

unsigned tmsPromBit(struct TmsProm* p, const struct TmsPromWiring* w) {
	p->address = (p->address + 1) & (w->size - 1);
	return w->rom[p->base + p->address] >> p->bit & 1;
}

void tmsPromStart(struct TmsProm* p, const struct TmsPromWiring* w, uint32_t base, uint8_t bit) {
	p->base = base, p->bit = bit & 7;
	p->runs = 0;
	half(p, w);
	p->runs = 1;
	half(p, w);
	p->count &= 16;
}

void tmsPromFrame(struct TmsProm* p, int64_t clocks) {
	p->at -= clocks;
}

void tmsPromLoaded(struct TmsProm* p, const struct TmsPromWiring* w) {
	p->at = 0;
	p->address &= w->size - 1, p->bit &= 7, p->count &= 31, p->runs &= 1;
}
