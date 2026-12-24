/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// How the Kabuki turns a byte into what the Z80 gets, after Nicola Salmoria's description of it in MAME's
// capcom/kabuki.cpp (BSD-3-Clause; LICENSES/BSD-3-Clause-MAME.txt), which also found the games' keys. No
// document of Capcom's covers it.
//
// Four rounds. In each, every pair of neighboring bits may be swapped, as one bit of a number made from the
// address says; between the rounds the byte turns left by one, and before the second turn it is flipped by the
// key. The first two rounds use the number's lower byte and the last two its upper one.

#include "kabuki.h"

#include <stdlib.h>
#include <string.h>

const struct KabukiKey* kabukiKey(const char* init) {
	static const struct {
		const char* init;
		struct KabukiKey key;
	} keys[] = {
		{ "wof", { { 0x01234567, 0x54163072 }, 0x5151, 0x51 } },
		{ "dino", { { 0x76543210, 0x24601357 }, 0x4343, 0x43 } },
		{ "punisher", { { 0x67452103, 0x75316024 }, 0x2222, 0x22 } },
		{ "slammast", { { 0x54321076, 0x65432107 }, 0x3131, 0x19 } },
		{ "mgakuen2", { { 0x76543210, 0x01234567 }, 0xAA55, 0xA5 } },
		{ "pkladies", { { 0x76543210, 0x01234567 }, 0xAA55, 0xA5 } },
		{ "dokaben", { { 0x76543210, 0x01234567 }, 0xAA55, 0xA5 } },
		{ "pang", { { 0x01234567, 0x76543210 }, 0x6548, 0x24 } },
		{ "cbasebal", { { 0x01234567, 0x76543210 }, 0x6548, 0x24 } },
		{ "cworld", { { 0x04152637, 0x40516273 }, 0x5751, 0x43 } },
		{ "hatena", { { 0x45670123, 0x45670123 }, 0x5751, 0x43 } },
		{ "spang", { { 0x45670123, 0x45670123 }, 0x5852, 0x43 } },
		{ "spangj", { { 0x45123670, 0x67012345 }, 0x55AA, 0x5A } },
		{ "sbbros", { { 0x45670123, 0x45670123 }, 0x2130, 0x12 } },
		{ "marukin", { { 0x54321076, 0x54321076 }, 0x4854, 0x4F } },
		{ "qtono1", { { 0x12345670, 0x12345670 }, 0x1111, 0x11 } },
		{ "qsangoku", { { 0x23456701, 0x23456701 }, 0x1828, 0x18 } },
		{ "block", { { 0x02461357, 0x64207531 }, 0x0002, 0x01 } },
	};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (!strcmp(init, keys[i].init)) {
			return &keys[i].key;
		}
	}
	return NULL;
}

// A round: pair n (bits 2n and 2n + 1) swaps if the select bit that the round's n-th digit names is 1.
static uint8_t swapPairs(uint8_t value, const uint8_t digits[4], unsigned select) {
	uint8_t moving = 0;
	for (unsigned n = 0; n < 4; n++) {
		moving |= (uint8_t) ((select >> digits[n] & 1) * (3u << (2 * n)));
	}
	uint8_t const swapped = (uint8_t) ((value & 0x55) << 1 | (value >> 1 & 0x55));
	return (uint8_t) ((value & ~moving) | (swapped & moving));
}

static uint8_t turn(uint8_t v) {
	return (uint8_t) (v << 1 | v >> 7);
}

static uint8_t decode(uint8_t v, const uint8_t rounds[4][4], uint8_t flip, uint16_t number) {
	unsigned const low = number & 0xFF, high = number >> 8;
	v = turn(swapPairs(v, rounds[0], low));
	v = turn(swapPairs(v, rounds[1], low) ^ flip);
	v = turn(swapPairs(v, rounds[2], high));
	return swapPairs(v, rounds[3], high);
}

void kabukiDecode(const struct KabukiKey* key, const uint8_t* from, uint8_t* opcodes, uint8_t* data, uint16_t start, size_t length) {
	// The rounds' digits: the outer two take a half key from its low end, the inner two from its high end.
	uint8_t rounds[4][4];
	for (unsigned n = 0; n < 4; n++) {
		rounds[0][n] = key->swaps[0] >> (4 * n) & 7;
		rounds[1][n] = key->swaps[0] >> (28 - 4 * n) & 7;
		rounds[2][n] = key->swaps[1] >> (12 - 4 * n) & 7;
		rounds[3][n] = key->swaps[1] >> (16 + 4 * n) & 7;
	}
	for (size_t i = 0; i < length; i++) {
		uint16_t const address = (uint16_t) (start + i);
		uint8_t const v = from[i];
		opcodes[i] = decode(v, rounds, key->flip, (uint16_t) (address + key->address));
		data[i] = decode(v, rounds, key->flip, (uint16_t) ((address ^ 0x1FC0) + key->address + 1));
	}
}

uint8_t* kabukiProgram(const struct KabukiKey* key, uint8_t* program, unsigned banks) {
	enum { BANK = 0x4000, BANKED = 0x10000 };
	uint8_t* const opcodes = calloc(1, BANKED + (size_t) banks * BANK);
	if (opcodes) {
		kabukiDecode(key, program, opcodes, program, 0, BANKED / 2);
		for (size_t at = BANKED; at < BANKED + (size_t) banks * BANK; at += BANK) {
			kabukiDecode(key, program + at, opcodes + at, program + at, 0x8000, BANK);
		}
	}
	return opcodes;
}
