/* Copyright (c) Mike Harris, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namco06.cpp, namco50.cpp, namco51.cpp, namco52.cpp, namco53.cpp and namco54.cpp (BSD-3-Clause). */

#include "namcocustom.h"
#include "../sets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { READS = 0x10 };                 // in a 06XX's control
enum { LATE_CONTROL, LATE_WRITE, LATE_OUT };

static struct NamcoWiring w;
static struct Namco* n;
static uint8_t* programs[NAMCO_CHIPS];
static struct Mb88Bus wires[NAMCO_CHIPS];
static struct NamcoChip* self;         // the one that runs
static unsigned number;

static const struct { const char* zip; uint32_t crc, size; } files[] = {
	[NAMCO_50XX] = { "namco50", 0xA0ACBAF7, 0x800 }, [NAMCO_51XX] = { "namco51", 0xC2F57EF8, 0x400 }, [NAMCO_52XX] = { "namco52", 0x3257D11E, 0x400 },
	[NAMCO_53XX] = { "namco53", 0xB326FECB, 0x400 }, [NAMCO_54XX] = { "namco54", 0xEE7357E0, 0x400 },
};

// --- The chips' wires ---

static void later(unsigned what, unsigned which, uint8_t data, int64_t at) {
	laterAdd(w.later, at, NAMCO_LATER | what << 4 | which, data);
}

static uint8_t kOf(void) {
	switch (w.kinds[number]) {
	case NAMCO_51XX: return (uint8_t) (self->reads << 3 | (self->out & 7));
	case NAMCO_52XX: return self->command & 15;
	case NAMCO_53XX: return w.in(number, NAMCO_K);
	default: return self->command >> 4;
	}
}

static uint8_t inOf(unsigned port) {
	switch (w.kinds[number]) {
	case NAMCO_50XX: return port == 0 ? self->command & 15 : port == 2 ? self->reads : 0;
	case NAMCO_52XX: return port > 1 ? 0 : (uint8_t) (w.speech(self->address) >> (4 * port)) & 15;
	case NAMCO_54XX: return port ? 0 : self->command & 15;
	default: return w.in(number, port) & 15;
	}
}

static void outOf(unsigned port, uint8_t data) {
	if (w.kinds[number] == NAMCO_52XX && port > 1) {
		self->address = (uint16_t) (port == 2 ? (self->address & 0xFFF0) | data : (self->address & 0xFF0F) | data << 4);
	} else if (w.kinds[number] == NAMCO_54XX && port == 1) {
		w.out(number, 2, data);
	}
}

static void allOf(uint8_t data, bool upper) {
	switch (w.kinds[number]) {
	case NAMCO_52XX: self->address = (uint16_t) (data << 8 | (self->address & 0xFF)); break;
	case NAMCO_53XX: self->out = data; break;
	case NAMCO_54XX: w.out(number, upper, upper ? data >> 4 : data & 15); break;
	default:
		later(LATE_OUT, number, data, self->cpu.clock * NAMCO_CYCLE);
		mb88Stop();
		break;
	}
}

static void fourOf(uint8_t data) {
	if (w.kinds[number] == NAMCO_51XX || w.kinds[number] == NAMCO_52XX) {
		w.out(number, 0, data & 15);
	}
}

static bool serialOf(void) {
	return w.pulled;
}

// --- The chips ---

void namcoFree(void) {
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		free(programs[i]);
		programs[i] = NULL;
	}
}

bool namcoLoad(const struct NamcoWiring* wiring, struct Namco* state, char* problem, size_t size) {
	namcoFree();
	w = *wiring, n = state;
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		if (!w.kinds[i]) {
			continue;
		}
		programs[i] = arcChipFile(files[w.kinds[i]].zip, files[w.kinds[i]].crc, files[w.kinds[i]].size);
		if (!programs[i]) {
			snprintf(problem, size, "the program of the chip %s is missing: %s.zip belongs beside the game's zip", files[w.kinds[i]].zip, files[w.kinds[i]].zip);
			namcoFree();
			return false;
		}
		wires[i] = (struct Mb88Bus) { .program = programs[i], .mask = (uint16_t) (files[w.kinds[i]].size - 1), .k = kOf, .in = inOf, .out = outOf, .o = allOf,
			.p = fourOf, .serial = w.kinds[i] == NAMCO_52XX ? serialOf : NULL };
	}
	return true;
}

void namcoRun(unsigned chip, int64_t until) {
	self = &n->chips[chip], number = chip;
	mb88Run(&self->cpu, &wires[chip], until);
}

void namcoReset(unsigned chip, bool held) {
	if (n->chips[chip].cpu.held && !held) {
		mb88Reset(&n->chips[chip].cpu);
	}
	n->chips[chip].cpu.held = held;
}

void namcoBlank(bool on) {
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		if (w.kinds[i] == NAMCO_51XX) {
			mb88Count(&n->chips[i].cpu, !on);
		}
	}
}

void namcoTick(void) {
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		if (w.kinds[i] == NAMCO_52XX) {
			mb88Count(&n->chips[i].cpu, true);
			mb88Count(&n->chips[i].cpu, false);
		}
	}
}

// --- The 06XX ---

static struct NamcoChip* on(unsigned bus, unsigned line, uint8_t* kind) {
	unsigned const chip = w.lines[bus][line];
	*kind = chip ? w.kinds[chip - 1] : NAMCO_NONE;
	return chip ? &n->chips[chip - 1] : NULL;
}

static void nmi(unsigned bus, bool high) {
	if (n->buses[bus].nmi != high) {
		n->buses[bus].nmi = high;
		w.nmi(bus, high);
	}
}

static void choose(unsigned bus, uint8_t lines) {
	for (unsigned i = 0; i < NAMCO_LINES; i++) {
		uint8_t kind;
		struct NamcoChip* const chip = on(bus, i, &kind);
		if (chip) {
			mb88Irq(&chip->cpu, lines >> i & 1);
		}
	}
}

void namcoBeat(int64_t now) {
	for (unsigned k = 0; k < NAMCO_BUSES; k++) {
		struct NamcoBus* const b = &n->buses[k];
		if (b->at > now) {
			continue;
		}
		b->at += b->half;
		b->high = !b->high;
		for (unsigned i = 0; i < NAMCO_LINES && b->high; i++) {
			uint8_t kind;
			struct NamcoChip* const chip = on(k, i, &kind);
			if (kind == NAMCO_50XX || kind == NAMCO_51XX) {
				chip->reads = b->control >> 4 & 1;
			}
		}
		nmi(k, b->high && !b->waits);
		b->waits = 0;
		choose(k, b->high ? b->control & 15 : 0);
	}
}

uint8_t namcoRead(unsigned bus) {
	uint8_t all = 0xFF;
	if (!(n->buses[bus].control & READS)) {
		return 0;
	}
	for (unsigned i = 0; i < NAMCO_LINES; i++) {
		uint8_t kind;
		const struct NamcoChip* const chip = on(bus, i, &kind);
		if (n->buses[bus].control >> i & 1 && (kind == NAMCO_50XX || kind == NAMCO_51XX || kind == NAMCO_53XX)) {
			all &= chip->out;
		}
	}
	return all;
}

void namcoWrite(unsigned bus, uint8_t data, int64_t at) {
	later(LATE_WRITE, bus, data, at);
}

uint8_t namcoControlRead(unsigned bus) {
	return n->buses[bus].control;
}

void namcoControl(unsigned bus, uint8_t data, int64_t at) {
	later(LATE_CONTROL, bus, data, at);
}

void namcoLate(const struct LaterOne* one) {
	unsigned const which = one->what & 15;
	struct NamcoBus* const b = &n->buses[which % NAMCO_BUSES];
	switch (one->what >> 4 & 15) {
	case LATE_OUT: n->chips[which % NAMCO_CHIPS].out = one->data; break;
	case LATE_WRITE:
		for (unsigned i = 0; i < NAMCO_LINES && !(b->control & READS); i++) {
			uint8_t kind;
			struct NamcoChip* const chip = on(which % NAMCO_BUSES, i, &kind);
			if (!(b->control >> i & 1)) {
				continue;
			}
			if (kind == NAMCO_51XX) {          // (it is told by the lines it answers on)
				chip->out = one->data;
			} else if (kind != NAMCO_NONE && kind != NAMCO_53XX) {
				chip->command = one->data;
			}
		}
		break;
	default:
		b->control = one->data;
		if (!(b->control & 0xE0)) {
			b->at = INT64_MAX, b->high = 0;
			nmi(which % NAMCO_BUSES, false);
			choose(which % NAMCO_BUSES, 0);
			break;
		}
		if (b->control & READS) {
			nmi(which % NAMCO_BUSES, false);
		}
		b->waits = (b->control & READS) != 0;
		int32_t const clock = w.clocks[which % NAMCO_BUSES];
		b->half = clock << (b->control >> 5) >> 1;
		b->at = ((one->at - w.hair) / clock + 1) * clock;
		break;
	}
}

int64_t namcoNext(void) {
	return n->buses[0].at < n->buses[1].at ? n->buses[0].at : n->buses[1].at;
}

void namcoQuiet(void) {
	for (unsigned i = 0; i < NAMCO_BUSES; i++) {
		n->buses[i].at = INT64_MAX;
		n->buses[i].control = n->buses[i].high = n->buses[i].nmi = n->buses[i].waits = 0;
	}
}

void namcoPower(void) {
	memset(n, 0, sizeof(*n));
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		mb88Power(&n->chips[i].cpu);
	}
	namcoQuiet();
}

void namcoFrame(int64_t units, int64_t cycles) {
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		n->chips[i].cpu.clock -= w.kinds[i] ? cycles : 0;
	}
	for (unsigned i = 0; i < NAMCO_BUSES; i++) {
		n->buses[i].at -= n->buses[i].at == INT64_MAX ? 0 : units;
	}
}

void namcoLoaded(void) {
	for (unsigned i = 0; i < NAMCO_CHIPS; i++) {
		struct NamcoChip* const c = &n->chips[i];
		mb88Loaded(&c->cpu);
		c->reads &= 1;
		memset(c->spare, 0, sizeof(c->spare));
	}
	for (unsigned i = 0; i < NAMCO_BUSES; i++) {
		struct NamcoBus* const b = &n->buses[i];
		b->high &= 1, b->waits &= 1, b->nmi &= 1;
		b->half = b->half < 64 && b->at != INT64_MAX ? 64 : b->half;  // (one that never beat has none)
		b->at = b->at < 0 ? 0 : b->at;
	}
}
