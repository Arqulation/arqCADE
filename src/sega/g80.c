/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segag80_m.cpp and the ports of sega/segag80r.cpp (BSD-3-Clause). */

#include "g80.h"
#include "../board.h"

enum { STORE = 0x32 };  // LD (nn),A

static uint8_t way(unsigned n, unsigned b) {
	switch (n) {
	case 0:
		return (uint8_t) b;
	case 1:
		return (uint8_t) ((b & 0x03) | (b & 0x80) >> 1 | (b & 0x60) >> 3 | (~b & 0x10) | (b & 0x08) << 2 | (b & 0x04) << 5);
	case 2:
		return (uint8_t) ((b & 0x03) | (b & 0x80) >> 4 | (~b & 0x40) >> 1 | (b & 0x20) >> 1 | (b & 0x10) >> 2 | (b & 0x08) << 3 | (b & 0x04) << 5);
	default:
		return (uint8_t) ((b & 0x23) | (b & 0xC0) >> 4 | (b & 0x10) << 2 | (b & 0x08) << 1 | (~b & 0x04) << 5);
	}
}

uint8_t g80Scrambled(unsigned chip, uint16_t at, uint8_t low) {
	// Which two lines of the address choose, and what they choose
	static const struct { uint8_t chip, high, ways[4]; } chips[] = {
		{ 62, 1, { 3, 2, 1, 0 } }, { 63, 3, { 3, 2, 1, 0 } }, { 64, 1, { 0, 1, 2, 3 } },
		{ 70, 3, { 1, 0, 3, 2 } }, { 76, 3, { 0, 1, 2, 3 } }, { 82, 4, { 0, 1, 2, 3 } },
	};
	for (unsigned i = 0; i < sizeof(chips) / sizeof(chips[0]); i++) {
		if (chips[i].chip == chip) {
			return way(chips[i].ways[(at >> chips[i].high & 1) << 1 | (at & 1)], low);
		}
	}
	return low;
}

uint16_t g80Address(unsigned chip, const struct ArcZ80Bus* bus, uint16_t address) {
	if (!chip) {
		return address;
	}
	uint16_t const from = (uint16_t) (arcZ80Pc() - 3);
	const uint8_t* const page = bus->fetch[from >> 8];
	const uint8_t* const next = bus->fetch[(uint16_t) (from + 2) >> 8];
	if (!page || !next || page[from & 0xFF] != STORE) {
		return address;
	}
	uint8_t const low = bus->fetch[(uint16_t) (from + 1) >> 8][(from + 1) & 0xFF];
	return (address & 0xFF) == low && address >> 8 == next[(from + 2) & 0xFF] ? (uint16_t) ((address & 0xFF00) | g80Scrambled(chip, from, low)) : address;
}

uint8_t g80Inputs(const uint8_t rows[4], unsigned port) {
	uint8_t got = 0;
	for (unsigned i = 0; i < 4; i++) {
		unsigned const row = rows[i] >> (port & 3);
		got |= (uint8_t) ((row & 1) << (7 - 2 * i) | (row >> 4 & 1) << (6 - 2 * i));
	}
	return got;
}
