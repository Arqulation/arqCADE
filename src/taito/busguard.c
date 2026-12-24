/* Copyright (c) Nicola Salmoria, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taitosjsec.cpp (BSD-3-Clause). */

#include "busguard.h"

#include <stddef.h>

enum { SLICE = 384 };          // ticks: the guard and the Z80 whose bus it takes are never further apart
static struct BusGuard* g;
static struct BusGuardWiring w;
static struct Arc6805Bus own;
static bool works;             // it is the one that uses the Z80's bus

static uint64_t ticksOwn(void) {
	return arcTicks(w.own, g->cpu.clock);
}

uint64_t busGuardNow(void) {
	return works ? ticksOwn() : arcTicks(w.clock, arcZ80Now());
}

static void upTo(uint64_t ticks) {
	arc6805Run(&g->cpu, &own, arcCycles(w.own, ticks));
}

static void meet(void) {       // before the Z80 reads or changes something that it sees
	uint64_t const now = busGuardNow();
	w.cpu->clock = works ? w.cpu->clock : arcZ80Now();  // (which is where the bus is free from, if it asks now)
	upTo(now);
}

static bool granted(void) {    // once the Z80 has finished what it was at
	return w.shares || (g->bus && g->cpu.clock >= arcCycles(w.own, arcTicks(w.clock, w.cpu->clock)));
}

static uint8_t between(void) { // what is on the lines between its port A and the latches
	return (uint8_t) (g->a & (g->b & 2 ? 0xFF : g->asked) & (!(g->b & 0x20) && granted() ? g->seen : 0xFF));
}

static uint8_t in(unsigned port) {
	switch (port) {
	case 0: return between();
	case 2: return (uint8_t) (g->ready | g->taken << 1 | (granted() ? 0 : 4));
	default: return 0xFF;
	}
}

static void out(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		g->a = data;
		g->address = g->b & 0x40 ? g->address : (g->address & 0xFF00) | between();
	} else if (port == 1) {
		uint8_t const lines = between(), was = g->b, up = data & ~was, down = was & ~data;
		if (up & 2) {
			g->ready = 0;
			arc6805Line(&g->cpu, false);
		}
		if (up & 4) {
			g->answer = lines, g->taken = 0;
		}
		if (down & 8) {
			g->bus = 1, w.cpu->held = !w.shares;
		} else if (up & 8) {
			int64_t const from = arcCycles(w.clock, ticksOwn());
			g->bus = 0, w.cpu->held = 0;
			w.cpu->clock = w.cpu->clock > from || w.shares ? w.cpu->clock : from;
		}
		works = true;
		if (down & 0x10) {
			uint8_t* const page = w.bus->write[g->address >> 8];
			if (page) {
				page[g->address & 0xFF] = lines;
			} else {
				w.bus->writeOther(g->address, lines);
			}
		}
		if (down & 0x20) {
			const uint8_t* const page = w.bus->read[g->address >> 8];
			g->seen = page ? page[g->address & 0xFF] : w.bus->readOther(g->address);
		}
		works = false;
		if (!(data & 0x40)) {
			g->address = (g->address & 0xFF00) | lines;
		} else if ((up & 0x10 && data & 0x20) || (up & 0x20 && data & 0x10)) {
			g->address = (g->address & 0xFF00) | ((g->address + 1) & 0xFF);
		}
		if (!(data & 0x80)) {
			g->address = (uint16_t) ((g->address & 0xFF) | lines << 8);
		}
		g->b = data;
	}
}

void busGuardWire(struct BusGuard* guard, const struct BusGuardWiring* how) {
	g = guard, w = *how, works = false;
	own = (struct Arc6805Bus) { how->program, false, in, out };
}

void busGuardPower(void) {
	arc6805Power(&g->cpu, &own);
	g->address = 0xFFFF, g->asked = g->answer = g->seen = 0xFF;
	busGuardReset();
}

void busGuardReset(void) {
	int64_t const clock = g->cpu.clock;
	arc6805Reset(&g->cpu, &own);
	arc6805Line(&g->cpu, false);
	g->cpu.clock = clock;
	g->taken = 1, g->ready = 0, g->bus = 0, g->a = g->b = 0xFF;
	w.cpu->held = 0;
}

void busGuardRun(uint64_t ticks) {
	for (uint64_t at = SLICE; at < ticks + SLICE; at += SLICE) {
		uint64_t const until = at < ticks ? at : ticks;
		if (!w.cpu->held) {
			arcZ80Run(w.cpu, w.bus, arcCycles(w.clock, until));
		}
		upTo(until);
	}
	int64_t const end = arcCycles(w.clock, ticks);
	w.cpu->clock = w.cpu->clock < end ? end : w.cpu->clock;
}

uint8_t busGuardRead(void) {
	meet();
	g->taken = 1;
	return g->answer;
}

void busGuardWrite(uint8_t data) {
	meet();
	g->asked = data, g->ready = 1;
	arc6805Line(&g->cpu, true);
}

void busGuardFlags(bool* waits, bool* had) {
	meet();
	*waits = g->ready, *had = g->taken;
}

void busGuardLoaded(void) {
	arc6805Loaded(&g->cpu);
	g->ready &= 1, g->taken &= 1, g->bus &= 1;
	w.cpu->held = g->bus && !w.shares;
}
