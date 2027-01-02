/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/cage.cpp and devices/sound/dmadac.cpp (BSD-3-Clause). */

#include "cage.h"
#include "sets.h"

#include <stdlib.h>
#include <string.h>

enum { DMA_CONTROL = 0x00, DMA_FROM = 0x04, DMA_COUNT = 0x08, TIMER_CONTROL = 0x20, TIMER_PERIOD = 0x28, TIMER_STEP = 0x10 };
enum { SERIAL_CONTROL = 0x40, SERIAL_TIMER_CONTROL = 0x44, SERIAL_PERIOD = 0x46 };
enum { BOOT = 0x1000, LATCH = 0xA00000, INPUTS = 0x88 };

static struct Cage* own;                       // whose memory the processor sees
static struct Cpu320c31Bus bus;
static struct CageWiring wiring;
static uint32_t* boot;                         // what the processor has inside
static struct ArcStream stream[2];             // the channels by twos

// --- Talking to the game ---

static void lines(struct Cage* c) {
	unsigned const why = ((c->control & 3) == 3 && !c->toCageWaits ? CAGE_EMPTY : 0) | (c->control & 2 && c->toGameWaits ? CAGE_READY : 0);
	wiring.asks(why);
	c->cpu.r[C31_IOF] = (c->cpu.r[C31_IOF] & ~(uint32_t) INPUTS) | (c->toCageWaits ? 0x08 : 0) | (c->toGameWaits ? 0x80 : 0);
}
void cageWrite(struct Cage* c, uint16_t data) {
	c->toCage = data, c->toCageWaits = 1;
	lines(c);
	cpu320c31Line(&c->cpu, C31_INT0, true);
}
uint16_t cageRead(struct Cage* c) {
	c->toGameWaits = 0;
	lines(c);
	return c->toGame;
}
uint16_t cageStatus(const struct Cage* c) {
	return (uint16_t) (c->toCageWaits << 1 | c->toGameWaits);
}
static void line(struct Cage* c, bool held) {
	if (c->cpu.held && !held) {
		cpu320c31Reset(&c->cpu, &bus);
	}
	c->cpu.held = held;
}
void cageControl(struct Cage* c, uint16_t data) {
	c->control = data;
	if (!(data & 3)) {
		line(c, true);
		cpu320c31Line(&c->cpu, C31_INT1, true);
		c->isDma = c->timerOn[0] = c->timerOn[1] = 0;
		c->dmaAt = c->timerAt[0] = c->timerAt[1] = 0;
		memset(c->ports, 0, sizeof(c->ports));
		c->toCageWaits = c->toGameWaits = 0;
	} else {
		line(c, false);
		cpu320c31Line(&c->cpu, C31_INT1, false);
	}
	lines(c);
}
void cageHold(struct Cage* c, bool held) {
	if (held) {
		cageControl(c, 0);
	}
	line(c, held);
}

// --- What the processor has inside: timers, DMA and the serial port ---

static void timerSet(struct Cage* c, unsigned n) {
	const uint32_t* const p = &c->ports[n * TIMER_STEP];
	bool const on = (p[TIMER_CONTROL] & 0xC0) == 0xC0;
	if (on && !c->timerOn[n]) {
		int64_t const every = 2 * (int64_t) p[TIMER_PERIOD];
		c->timerAt[n] = c->cpu.clock + (every ? every : 1);
		cpu320c31Stop(&c->cpu);
	} else if (!on) {
		c->timerAt[n] = 0;
	}
	c->timerOn[n] = on;
}

static void dmaSet(struct Cage* c) {
	bool const on = (c->ports[DMA_CONTROL] & 3) == 3 && c->ports[DMA_COUNT];
	if (on && !c->isDma) {                     // all of it at once, and the interrupt when it would have been sent
		uint32_t at = c->ports[DMA_FROM];
		uint32_t const step = c->ports[DMA_CONTROL] >> 4 & 1, count = c->ports[DMA_COUNT] & 0xFFFF;
		for (uint32_t i = 0; i < count; i++, at += step) {
			int16_t const v = (int16_t) cpu320c31Read(&c->cpu, &bus, at);
			if (i / CAGE_CHANNELS < count / CAGE_CHANNELS && c->in - c->out < CAGE_QUEUE) {
				c->queue[c->in % CAGE_QUEUE][i % CAGE_CHANNELS] = v;
				c->in += i % CAGE_CHANNELS == CAGE_CHANNELS - 1;
			}
		}
		if (!c->dmaAt && c->wordTime) {
			c->dmaEvery = c->wordTime * count, c->dmaEnd = at;
			c->dmaAt = c->cpu.clock + c->dmaEvery;
			cpu320c31Stop(&c->cpu);
		}
	} else if (!on && c->isDma) {
		c->dmaAt = 0;
	}
	c->isDma = on;
}

static uint32_t rate(const struct Cage* c) {   // of the converters, in whole hertz as MAME has it
	uint32_t const hertz = c->wordTime ? CAGE_HERTZ / c->wordTime / CAGE_CHANNELS : 0;
	return hertz < 100000 ? hertz : 0;
}
static void rateSet(struct Cage* c) {
	uint32_t const hertz = rate(c);
	for (unsigned i = 0; i < 2 && hertz; i++) {
		arcStreamRate(&stream[i], hertz, arcOutput.soundRate);
	}
}
static void soundTo(struct Cage* c) {
	uint32_t const each = c->wordTime * CAGE_CHANNELS;
	while (c->isHeard && each && c->soundAt + each <= c->cpu.clock) {
		static const int16_t none[CAGE_CHANNELS];
		const int16_t* const v = c->out != c->in ? c->queue[c->out++ % CAGE_QUEUE] : none;
		arcStreamAdd(&stream[0], v[0], v[1]);
		arcStreamAdd(&stream[1], v[2], v[3]);
		c->soundAt += each;
	}
	c->soundAt = c->isHeard && each ? c->soundAt : c->cpu.clock;
}
static void serialSet(struct Cage* c) {
	soundTo(c);
	uint32_t const control = c->ports[SERIAL_CONTROL], period = c->ports[SERIAL_PERIOD] & 0xFFFF;
	uint32_t const clock = control & 4 ? 4 : 2, bits = 8 * ((control >> 18 & 3) + 1);
	c->wordTime = (period ? clock * period : control & 4 ? clock : 0) * bits;
	if (rate(c)) {
		c->isHeard = 1;
		rateSet(c);
	}
}

// --- Its memory ---

static uint32_t readOther(uint32_t a) {
	if (a == LATCH) {
		own->toCageWaits = 0;
		lines(own);
		cpu320c31Line(&own->cpu, C31_INT0, false);
		return own->toCage;
	} else if (a >= 0x808000 && a < 0x808000 + CAGE_PORTS) {
		uint32_t const v = own->ports[a - 0x808000] & 0xFFFF;
		return a == 0x808000 + DMA_CONTROL ? (v & ~0xCu) | (own->isDma ? 0xC : 0) : v;
	}
	return 0;
}
static void writeOther(uint32_t a, uint32_t data) {
	if (a == LATCH) {
		own->toGame = (uint16_t) data, own->toGameWaits = 1;
		lines(own);
		return;
	} else if (a < 0x808000 || a >= 0x808000 + CAGE_PORTS) {
		return;
	}
	uint32_t const port = a - 0x808000;
	own->ports[port] = data;
	switch (port) {
	case DMA_CONTROL: case DMA_FROM: case DMA_FROM + 2: case DMA_COUNT: dmaSet(own); break;
	case TIMER_CONTROL: case TIMER_CONTROL + 4: case TIMER_PERIOD: timerSet(own, 0); break;
	case TIMER_CONTROL + TIMER_STEP: case TIMER_CONTROL + 4 + TIMER_STEP: case TIMER_PERIOD + TIMER_STEP: timerSet(own, 1); break;
	case SERIAL_CONTROL: case SERIAL_TIMER_CONTROL: case SERIAL_PERIOD: serialSet(own); break;
	default: break;
	}
}

// --- Running ---

static void happen(struct Cage* c) {
	int64_t const now = c->cpu.clock;
	for (unsigned n = 0; n < 2; n++) {
		if (c->timerAt[n] && c->timerAt[n] <= now) {
			cpu320c31Ask(&c->cpu, C31_TIMER0 + n);
			c->timerOn[n] = 0, c->timerAt[n] = 0;
			timerSet(c, n);
		}
	}
	if (c->dmaAt && c->dmaAt <= now) {
		if (!c->isDma) {
			c->dmaAt = 0;
			return;
		}
		c->dmaAt += c->dmaEvery;
		c->ports[DMA_COUNT] = 0, c->ports[DMA_FROM] = c->dmaEnd;
		cpu320c31Ask(&c->cpu, C31_DMA);
		c->isDma = 0;
	}
}
void cageRun(struct Cage* c, int64_t until) {
	while (c->cpu.clock < until) {
		int64_t next = until;
		int64_t const at[3] = { c->timerAt[0], c->timerAt[1], c->dmaAt };
		for (unsigned i = 0; i < 3; i++) {
			next = at[i] && at[i] < next ? at[i] : next;
		}
		if (c->cpu.held) {
			c->cpu.clock = next > c->cpu.clock ? next : c->cpu.clock;
		} else {
			cpu320c31Run(&c->cpu, &bus, next);
		}
		happen(c);
	}
}

// --- Outside ---

const char* const cageChip = "tms320c31";

bool cageLoad(struct Cage* c, const struct CageWiring* w) {
	const struct ArcMemory *const first = arcMemory("cage:boot"), *const rest = arcMemory("cage");
	if (!first || first->size < 0x200000 || !rest || rest->size < 0x1000000) {
		return false;
	}
	cageUnload();
	boot = (uint32_t*) (void*) arcChipFile(cageChip, 0xBDDC2763, BOOT * 4);
	if (!boot) {
		return false;
	}
	own = c, wiring = *w;
	memset(&bus, 0, sizeof(bus));
	bus.read[0] = bus.write[0] = c->memory;
	bus.lost = BOOT, bus.waits = w->waits;     // (the boot program is what is read there, and the memory can't be seen)
	for (unsigned i = 0; i < 8; i++) {
		bus.read[0x40 + i] = (const uint32_t*) (const void*) first->data + i * C31_PAGE;
	}
	for (unsigned i = 0; i < 0x40; i++) {
		bus.read[0xC0 + i] = (const uint32_t*) (const void*) rest->data + i * C31_PAGE;
	}
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcStreamPart(&stream[0]);
	arcStreamPart(&stream[1]);
	return true;
}
void cageUnload(void) {
	free(boot);
	boot = NULL;
}
void cagePower(struct Cage* c) {
	memset(c, 0, sizeof(*c));
	memcpy(c->memory, boot, BOOT * 4);
	cpu320c31Reset(&c->cpu, &bus);
	for (unsigned i = 0; i < 2; i++) {
		arcStreamSet(&stream[i], 44100, arcOutput.soundRate, 0.5);
	}
}
void cageMix(struct Cage* c, const uint8_t sides[CAGE_CHANNELS], int32_t* sums, unsigned n) {
	soundTo(c);
	for (unsigned i = 0; i < 2; i++) {
		struct ArcStream* const s = &stream[i];
		for (unsigned k = 0; k < s->count; k++) {
			int32_t const one = s->left[k], two = s->right[k];
			s->left[k] = (sides[2 * i] & 1 ? one : 0) + (sides[2 * i + 1] & 1 ? two : 0);
			s->right[k] = (sides[2 * i] & 2 ? one : 0) + (sides[2 * i + 1] & 2 ? two : 0);
		}
		arcStreamMix(s, sums, n);
	}
}
void cageFrame(struct Cage* c, int64_t cycles) {
	c->cpu.clock -= cycles, c->soundAt -= cycles;
	for (unsigned n = 0; n < 2; n++) {
		c->timerAt[n] = c->timerAt[n] ? c->timerAt[n] - cycles : 0;
	}
	c->dmaAt = c->dmaAt ? c->dmaAt - cycles : 0;
}
void cageLoaded(struct Cage* c) {
	cpu320c31Loaded(&c->cpu);
	memcpy(c->memory, boot, BOOT * 4);
	c->soundAt = c->soundAt > c->cpu.clock || c->soundAt < c->cpu.clock - CAGE_HERTZ / 10 ? c->cpu.clock : c->soundAt;
	c->in = c->in - c->out > CAGE_QUEUE ? c->out : c->in;
	c->toCageWaits &= 1, c->toGameWaits &= 1, c->isDma &= 1, c->isHeard &= 1, c->timerOn[0] &= 1, c->timerOn[1] &= 1;
	for (unsigned i = 0; i < 2; i++) {
		arcStreamLoaded(&stream[i]);
	}
	rateSet(c);
}
