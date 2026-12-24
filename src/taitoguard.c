/* Copyright (c) David Haywood, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/taito68705.cpp (BSD-3-Clause). */

#include "taitoguard.h"

#include <string.h>

static struct TaitoGuard* g;
static const struct TaitoGuardWiring* wiring;
static struct Arc6805Bus bus;

static uint8_t in(unsigned port) {
	switch (port) {
	case 0: return g->reads ? g->toIt : 0xFF;
	case 1: return wiring->in ? wiring->in() : 0xFF;
	default: return (uint8_t) (0xFC | (((g->toFull ? 1 : 0) | (g->fromFull ? 0 : 2)) ^ (wiring->inverted ? 3 : 0)));
	}
}

static void out(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		g->a = data;
	} else if (port == (wiring->onC ? 2 : 1)) {
		uint8_t const reads = wiring->onC ? 4 : 2, gives = wiring->onC ? 8 : 4, was = g->control;
		uint8_t const a = g->a & (g->reads ? g->toIt : 0xFF);  // (as it was: the latch follows a little later)
		g->reads = !(data & reads);
		if (data & ~was & reads) {
			g->toFull = 0;
			arc6805Line(&g->cpu, false);
		}
		if (!(data & gives)) {
			g->fromFull |= !g->held;
			g->fromIt = was & gives ? a : g->fromIt;
		}
		g->control = data;
		if (wiring->out) {
			wiring->out(data, was, a);
		}
	}
}

void taitoGuardWire(struct TaitoGuard* guard, const struct TaitoGuardWiring* how) {
	g = guard, wiring = how;
	bus = (struct Arc6805Bus) { how->program, false, in, out };
}

void taitoGuardPower(void) {
	memset(g, 0, sizeof(*g));
	g->toIt = g->fromIt = g->a = g->control = 0xFF;
	arc6805Power(&g->cpu, &bus);
}

void taitoGuardRun(int64_t until) {
	arc6805Run(&g->cpu, &bus, until);
}

uint8_t taitoGuardRead(void) {
	g->fromFull = 0;
	return g->fromIt;
}

void taitoGuardWrite(uint8_t data) {
	g->toIt = data, g->toFull |= !g->held;
	arc6805Line(&g->cpu, g->toFull);
}

void taitoGuardHold(bool held) {
	if (held) {
		g->toFull = g->fromFull = 0;
		arc6805Line(&g->cpu, false);
	} else if (g->held) {
		arc6805Reset(&g->cpu, &bus);
	}
	g->held = held, g->cpu.held = held;
}

void taitoGuardLoaded(void) {
	if (!wiring->program) {
		return;
	}
	arc6805Loaded(&g->cpu);
	g->held = g->held != 0, g->cpu.held = g->held;
}
