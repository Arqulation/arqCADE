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
