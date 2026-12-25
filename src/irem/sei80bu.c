/* Copyright (c) Bryan McPhail, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/sei80bu.cpp (BSD-3-Clause). */

#include "sei80bu.h"

#include <stdbool.h>

static inline unsigned bit(unsigned of, unsigned n) {
	return of >> n & 1;
}

static uint8_t swapped(uint8_t data, unsigned a, unsigned b) {  // with two of its bits exchanged
	unsigned const differ = bit(data, a) ^ bit(data, b);
	return (uint8_t) (data ^ (differ << a | differ << b));
}

static uint8_t decrypted(uint8_t data, unsigned a, bool opcode) {
	data ^= bit(a, 9) & bit(a, 8) ? 0x80 : 0;
	data ^= bit(a, 11) & bit(a, 4) & bit(a, 1) ? 0x40 : 0;
	data ^= bit(a, 11) & bit(~a, 8) & bit(a, 1) ? 0x04 : 0;
	data ^= bit(a, 13) & bit(~a, 6) & bit(a, 4) ? 0x02 : 0;
	data ^= bit(~a, 11) & bit(a, 9) & bit(a, 2) ? 0x01 : 0;
	if (opcode) {
		data ^= bit(~a, 13) & bit(a, 12) ? 0x20 : 0;
		data ^= bit(~a, 6) & bit(a, 1) ? 0x10 : 0;
		data ^= bit(~a, 12) & bit(a, 2) ? 0x08 : 0;
	}
	data = bit(a, 13) & bit(a, 4) ? swapped(data, 0, 1) : data;
	data = bit(a, 8) & bit(a, 4) ? swapped(data, 2, 3) : data;
	if (opcode) {
		data = bit(a, 12) & bit(a, 9) ? swapped(data, 4, 5) : data;
		data = bit(a, 11) & bit(~a, 6) ? swapped(data, 6, 7) : data;
	}
	return data;
}

void sei80buDecrypt(const uint8_t* from, uint32_t size, uint8_t* data, uint8_t* opcodes) {
	for (uint32_t at = 0; at < size; at++) {
		uint8_t const byte = from[at];
		data[at] = decrypted(byte, at, false), opcodes[at] = decrypted(byte, at, true);
	}
}
