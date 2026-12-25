/* Copyright (c) David Haywood, Sergio Galiano
 * Copyright (c) Mirko Buffoni, Nicola Salmoria, Bryan McPhail, R. Belmont, Alex Marshall, Angelo Salese, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/nmk16.cpp and nmk214.cpp (BSD-3-Clause). */

#include "nmkguard.h"

#include <string.h>

enum { CLOCK = 4000000, MORE_RAM = 0xFDC0, SMALL_ROM = 0x2000, LARGE_ROM = 0x4000 };
enum { REQUEST = 1 << 3, REFUSED = 1 << 2, TAKEN = 0x08, RETURNED = 0x0B };  // on its port 6

static struct NmkGuard* guard;
static struct NmkGuardWiring with;
static struct Tlcs90Bus bus;
static bool large;             // it is a TMP91640

// --- The NMK214 ---

// Each of its eight settings takes three lines of its address, and looks up in three tables of eight bits which of eight orders the data's bits get
static const uint8_t lines[8][3] = { { 8, 9, 10 }, { 6, 8, 11 }, { 3, 9, 12 }, { 3, 7, 10 }, { 2, 5, 11 }, { 1, 4, 10 }, { 2, 4, 10 }, { 0, 4, 12 } };
static const uint8_t tables[8][3] = { { 0xAA, 0xCC, 0xF0 }, { 0x55, 0x39, 0x1E }, { 0xC5, 0x69, 0x5C }, { 0x35, 0x5C, 0xC5 }, { 0x78, 0x1D, 0x2E },
	{ 0x55, 0x33, 0x0F }, { 0xA5, 0xB8, 0x36 }, { 0x8B, 0x69, 0x2E } };
static const uint8_t wordOrders[8][16] = {  // where each bit comes from, the lowest first
	{ 2, 3, 7, 8, 12, 4, 11, 9, 1, 15, 10, 5, 14, 6, 13, 0 }, { 0, 3, 8, 7, 10, 12, 4, 1, 15, 9, 6, 13, 14, 11, 5, 2 },
	{ 9, 8, 2, 3, 6, 5, 13, 15, 7, 0, 12, 11, 10, 4, 14, 1 }, { 0, 3, 9, 15, 13, 12, 11, 1, 2, 7, 14, 6, 4, 10, 5, 8 },
	{ 1, 3, 15, 7, 13, 10, 14, 9, 0, 8, 12, 4, 6, 5, 11, 2 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
	{ 0, 15, 3, 2, 14, 4, 6, 7, 8, 9, 5, 13, 12, 11, 10, 1 }, { 15, 2, 3, 1, 11, 14, 13, 8, 7, 0, 4, 12, 6, 10, 5, 9 } };
static const uint8_t byteOrders[8][8] = { { 4, 1, 3, 5, 6, 0, 7, 2 }, { 6, 4, 1, 5, 2, 7, 0, 3 }, { 2, 3, 4, 1, 0, 5, 6, 7 }, { 1, 5, 0, 2, 6, 7, 4, 3 },
	{ 7, 3, 0, 4, 5, 6, 2, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 6, 7, 5, 3, 4, 1, 0, 2 }, { 1, 2, 6, 4, 0, 7, 3, 5 } };
// Which line of its ROM's address (in words for the first) each of its own 13 is on
static const uint8_t wired[2][13] = { { 0, 1, 2, 3, 10, 12, 13, 14, 15, 16, 17, 18, 19 }, { 0, 1, 2, 3, 11, 13, 14, 15, 16, 17, 18, 19, 20 } };

static unsigned ordered(unsigned data, const uint8_t* order, unsigned bits) {
	unsigned out = 0;
	for (unsigned i = 0; i < bits; i++) {
		out |= (data >> order[i] & 1) << i;
	}
	return out;
}

void nmkUnscramble(uint8_t* to, const uint8_t* from, uint32_t size, unsigned chip, unsigned setting) {
	uint8_t orders[8];
	for (unsigned at = 0; at < 8; at++) {
		orders[at] = (uint8_t) ((tables[setting][0] >> at & 1) | (tables[setting][1] >> at & 1) << 1 | (tables[setting][2] >> at & 1) << 2);
	}
	unsigned const step = chip ? 1 : 2;
	for (uint32_t at = 0; at + step <= size; at += step) {
		uint32_t const place = at / step;
		unsigned which = 0;
		for (unsigned i = 0; i < 3; i++) {
			which |= (place >> wired[chip][lines[setting][i]] & 1) << i;
		}
		if (chip) {
			to[at] = (uint8_t) ordered(from[at], byteOrders[orders[which]], 8);
		} else {
			unsigned const word = ordered((unsigned) (from[at] << 8 | from[at + 1]), wordOrders[orders[which]], 16);
			to[at] = (uint8_t) (word >> 8), to[at + 1] = (uint8_t) word;
		}
	}
}

// --- The controller ---

uint64_t nmkGuardNow(const struct NmkGuard* g) {
	return arcTicks(&g->clock, tlcs90Now());
}

static uint8_t readOther(uint32_t address) {
	if (large && address >= MORE_RAM && address < TLCS90_RAM) {
		return guard->ram[address - MORE_RAM];
	}
	return with.read(address);
}

static void writeOther(uint32_t address, uint8_t data) {
	if (large && address >= MORE_RAM && address < TLCS90_RAM) {
		guard->ram[address - MORE_RAM] = data;
	} else {
		with.write(address, data);
	}
}

static uint8_t in(unsigned port) {
	switch (port) {
	case 5: return (uint8_t) (with.line(nmkGuardNow(guard)) >> 2);
	case 6: guard->granted ^= arcMameLike ? REFUSED : 0; return guard->granted;  // (MAME turns it over at every look)
	case 7: return with.game;
	default: return 0xFF;
	}
}

static void out(unsigned port, uint8_t data) {
	if (port == 6) {
		guard->holds = data == TAKEN || (data != RETURNED && guard->holds);
		if (!arcMameLike) {
			guard->granted = data & REQUEST ? REFUSED : 0;
		}
	} else if (port == 7) {
		guard->setting = data;
	} else if (port == 3) {
		uint8_t const strobe = data >> 2 & 1;
		if (strobe && !guard->strobe) {
			guard->settings[guard->setting >> 3 & 1] = 0x80 | (guard->setting & 7);
		}
		guard->strobe = strobe;
	}
}

void nmkGuardTo(struct NmkGuard* g, uint64_t ticks) {
	guard = g;
	tlcs90Run(&g->cpu, &bus, arcCycles(&g->clock, ticks));
}

void nmkGuardFrame(struct NmkGuard* g, uint32_t ticks) {
	tlcs90Frame(&g->cpu, arcClockFrame(&g->clock, ticks));
}

void nmkGuardPower(struct NmkGuard* g) {
	memset(g, 0, sizeof(*g));
	tlcs90Power(&g->cpu);
	g->clock.hertz = CLOCK, g->clock.base = with.ticks;
	g->granted = REFUSED;
}

void nmkGuardLoaded(struct NmkGuard* g) {
	g->clock.hertz = CLOCK, g->clock.base = with.ticks, g->clock.rest %= with.ticks;
	g->holds &= 1, g->strobe &= 1, g->granted &= REFUSED, g->setting &= 15;
	g->settings[0] &= 0x87, g->settings[1] &= 0x87;
	tlcs90Loaded(&g->cpu);
}

bool nmkGuardLoad(const struct NmkGuardWiring* w) {
	const struct ArcMemory* const rom = arcMemory("protcpu");
	with = *w;
	if (!rom || rom->size < SMALL_ROM) {
		return false;
	}
	large = rom->size >= LARGE_ROM;
	memset(&bus, 0, sizeof(bus));
	tlcs90Map(&bus, 0, (uint16_t) ((large ? LARGE_ROM : SMALL_ROM) - 1), rom->data, NULL);
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	return true;
}
