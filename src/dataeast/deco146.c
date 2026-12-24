/* Copyright (c) David Haywood, Charles MacDonald
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco146.cpp and dataeast/deco104.cpp (BSD-3-Clause). */

#include "deco146.h"

#include <string.h>

#include "deco146.inc"

enum { PORT_A = 0x80, NOWHERE = 16, SETTINGS = 8 };

// The two chips' special places, by their byte addresses
struct Places {
	uint16_t crossed;                      // the address lines that are inverted
	uint8_t swap;                          // reading what was written there brings the other half of the RAM in
	uint8_t turned, masked, sound;         // the registers, which are in the RAM too
};
static const struct Places places[2] = { { 0x44A, 0x78, 0x2C, 0x36, 0x64 }, { 0x2A4, 0x66, 0x42, 0xEE, 0xA8 } };

// Which of the ten lines reaches each of the chip's, from its highest
static const uint8_t wires[][10] = {
	[DECO146_STRAIGHT] = { 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 },
	[DECO146_BACKWARDS] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 },
	[DECO146_WOVEN] = { 4, 5, 3, 6, 2, 7, 1, 8, 0, 9 },
	[DECO146_PKTGALDX] = { 8, 9, 4, 5, 6, 7, 1, 0, 3, 2 },
};

static uint32_t wired(const struct Deco146Look* look, uint32_t address) {
	uint32_t const word = address >> 1;
	uint32_t to = word >> 10;
	for (unsigned i = 0; i < 10; i++) {
		to = to << 1 | (word >> wires[look->wires][i] & 1);
	}
	return to << 1 & 0x7FFF;
}

uint32_t deco146Address(uint32_t address) {
	return (address >> 14 & 15) << 11 | (address & 0x7FF);
}

void deco146Power(struct Deco146* g) {
	memset(g, 0, sizeof(*g));
	memset(g->ram, 0xFF, sizeof(g->ram));
	g->last = 0xFFFF;
}

void deco146Loaded(struct Deco146* g) {
	g->kept = g->kept != 0, g->half &= 1;
}

static uint16_t word(const struct Deco146* g, const struct Deco146Look* look, uint32_t how) {
	unsigned const from = how & 0xFF;
	unsigned const data = from >= PORT_A ? look->port(from - PORT_A) : g->ram[g->half][from];
	unsigned to = 0;
	for (unsigned i = 0; i < 4; i++) {
		unsigned const where = how >> (8 + 5 * i) & 31, turn = where >> 2 & 3, four = data >> (4 * i) & 15;
		to |= where & NOWHERE ? 0 : ((four << turn | four >> (4 - turn)) & 15) << (4 * (where & 3));
	}
	to ^= how >> 28 & 1 ? g->turned : 0;
	to &= how >> 29 & 1 ? (unsigned) ~g->masked : 0xFFFF;
	return (uint16_t) to;
}

uint16_t deco146Read(struct Deco146* g, const struct Deco146Look* look, uint32_t address) {
	uint32_t at = wired(look, address);
	const struct Places* const p = &places[look->is104];
	if (at >> 11 == SETTINGS || at >> 11 != g->selects[0]) {
		return 0;
	}
	at &= 0x7FF;
	if (at == g->last && g->kept) {
		g->kept = 0;
		return g->wrote;
	}
	g->kept = 0;
	uint32_t const how = guardWords[look->is104][(at ^ (look->crossed ? p->crossed : 0)) >> 1];
	uint16_t const data = word(g, look, how);
	g->half ^= (how & 0xFF) == p->swap >> 1;
	return data;
}

bool deco146Write(struct Deco146* g, const struct Deco146Look* look, uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const at = wired(look, address);
	const struct Places* const p = &places[look->is104];
	if (at >> 11 == SETTINGS) {
		unsigned const n = at & 15;
		if (n >= 2 && n <= 12) {
			g->selects[(n - 2) / 2] = data & 15;
		}
		return false;
	}
	if (at >> 11 != g->selects[0]) {
		return false;
	}
	unsigned const byte = at & 0xFF;
	uint16_t* const in = &g->ram[g->half][byte >> 1];
	g->last = at & 0x7FF, g->wrote = data, g->kept = 1;
	if (byte == p->turned) {
		g->turned = (uint16_t) ((g->turned & ~mask) | (data & mask));
	} else if (byte == p->masked) {
		g->masked = (uint16_t) ((g->masked & ~mask) | (data & mask));
	}
	*in = (uint16_t) ((*in & ~mask) | (data & mask));
	return byte == p->sound;
}
